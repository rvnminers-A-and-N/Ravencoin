// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "coreassetupdatebackend.h"

#include "assetworker.h"
#include "clientmodel.h"
#include "corecall.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "assets/assetsv2.h"
#include "assets/assetsv3.h"
#include "assets/assettypes.h"
#include "assets/tolls.h"
#include "base58.h"
#include "chainparams.h"
#include "consensus/validation.h"
#include "net.h"
#include "rpc/server.h"
#include "script/standard.h"
#include "sync.h"
#include "txmempool.h"
#include "util.h"
#include "validation.h"
#include "wallet/coincontrol.h"
#include "wallet/wallet.h"

#include <univalue.h>

#include <QDateTime>
#include <QTimer>

#include <set>

static const int REPORT_DELAY = 250; // milliseconds

/** A change that was prepared; its key goes back to the wallet if it isn't sent */
struct CoreAssetUpdateBackend::Pending
{
    AssetChange change;
    CWalletTx transaction;
    std::unique_ptr<CReserveKey> reservekey;
};

namespace {

/** Amounts of the assets in this wallet. Locks must be held. */
std::map<std::string, CAmount> Balances(CWallet* pwallet)
{
    std::map<std::string, CAmount> mapBalances;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
    for (const auto& item : mapAssetCoins) {
        for (const COutput& out : item.second) {
            CAssetOutputEntry data;
            if (out.fSpendable && GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
                mapBalances[item.first] += data.nAmount;
        }
    }
    return mapBalances;
}

/** The vault of this wallet that holds a token. Locks must be held. */
std::string VaultOfToken(CWallet* pwallet, const std::string& token)
{
    for (const auto& entry : pwallet->mapWallet) {
        for (unsigned int i = 0; i < entry.second.tx->vout.size(); i++) {
            const CTxOut& out = entry.second.tx->vout[i];
            std::string name;
            CAmount nAmount = 0;
            CTxDestination dest;
            if (out.scriptPubKey.IsAssetAuthScript() && out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(out.scriptPubKey, name, nAmount) && name == token &&
                pwallet->IsAssetAuthOutput(entry.second, i) && !pwallet->IsSpent(entry.first, i) && ExtractDestination(out.scriptPubKey, dest))
                return EncodeDestination(dest);
        }
    }
    return "";
}

bool IsBurnable(const std::string& name)
{
    AssetType type = AssetType::INVALID;
    return IsAssetNameValid(name, type) && (type == AssetType::ROOT || type == AssetType::SUB || type == AssetType::RESTRICTED);
}

} // namespace

CoreAssetUpdateBackend::CoreAssetUpdateBackend(QObject* parent) :
    AssetUpdateBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading..."))
{
    reportTimer = new QTimer(this);
    reportTimer->setSingleShot(true);
    connect(reportTimer, SIGNAL(timeout()), this, SLOT(report()));
}

CoreAssetUpdateBackend::~CoreAssetUpdateBackend()
{
    delete worker; // before what it uses
}

CWallet* CoreAssetUpdateBackend::wallet() const
{
    return walletModel ? walletModel->getWallet() : nullptr;
}

void CoreAssetUpdateBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(somethingChanged()));
    somethingChanged();
}

void CoreAssetUpdateBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    pending.reset();
    if (walletModel) {
        connect(walletModel, SIGNAL(transactionsChanged()), this, SLOT(somethingChanged()));
        connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SIGNAL(statusChanged()));
    }
    somethingChanged();
}

AssetFeatureStatus CoreAssetUpdateBackend::status() const
{
    if (!walletModel || !passets)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The wallet or the asset database is not available."));

    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;

    if (!AreAssetsV2Deployed())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate this have not been downloaded yet.") : tr("Changing metadata, burning and reminting are not active on this network yet."));
    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. What is shown may be out of date."));
    return cachedStatus = AssetFeatureStatus();
}

QStringList CoreAssetUpdateBackend::assets() const
{
    CWallet* pwallet = wallet();
    QStringList list;
    if (!pwallet)
        return list;

    LOCK2(cs_main, pwallet->cs_wallet);
    std::set<std::string> setNames;
    const std::map<std::string, CAmount> mapBalances = Balances(pwallet);
    for (const auto& item : mapBalances) {
        if (IsAssetNameAnOwner(item.first)) {
            const std::string name = item.first.substr(0, item.first.size() - 1);
            setNames.insert(name);
            CNewAsset asset;
            if (passets && passets->GetAssetMetaDataIfExists("$" + name, asset))
                setNames.insert("$" + name);
        } else if (IsBurnable(item.first) || item.first.find('#') != std::string::npos) {
            if (item.first[0] != '#')
                setNames.insert(item.first);
        }
    }
    for (const std::string& name : setNames)
        list.append(QString::fromStdString(name));
    return list;
}

qint64 CoreAssetUpdateBackend::LockedAssetAmount(CWallet* pwallet, const std::string& name)
{
    // NB-4: outputs of this wallet with a "not before" height above the next block, as listlockedassets lists them
    AssertLockHeld(cs_main);
    const int nAssetsV3Height = GetAssetsV3Height(chainActive.Tip());
    if (!pwallet || nAssetsV3Height < 0)
        return 0;
    const int nNext = chainActive.Height() + 1;
    qint64 total = 0;
    for (const auto& entry : pwallet->mapWallet) {
        const CWalletTx& wtx = entry.second;
        const int nDepth = wtx.GetDepthInMainChain();
        if (nDepth < 0 || (nDepth == 0 && !wtx.InMempool()))
            continue;
        const int64_t nCoinHeight = nDepth > 0 ? chainActive.Height() - nDepth + 1 : MEMPOOL_HEIGHT;
        if (!IsAssetsV3Coin(nCoinHeight, nAssetsV3Height))
            continue;
        for (unsigned int i = 0; i < wtx.tx->vout.size(); i++) {
            const CTxOut& out = wtx.tx->vout[i];
            if (GetTransferNotBefore(out.scriptPubKey) <= nNext || pwallet->IsSpent(entry.first, i) || pwallet->IsMine(out) == ISMINE_NO)
                continue;
            CAssetOutputEntry data;
            if (GetAssetData(out.scriptPubKey, data, true) && data.assetName == name)
                total += data.nAmount;
        }
    }
    return total;
}

void CoreAssetUpdateBackend::fillRecord(const CNewAsset& asset, AssetRecord& record)
{
    AssetType type = AssetType::INVALID;
    IsAssetNameValid(asset.strName, type);
    record.name = QString::fromStdString(asset.strName);
    record.fKnown = true;
    record.fIssuedV2 = asset.nIssueVersion == 2;
    record.fRecordV2 = asset.nRecordVersion == 2;
    record.fReissuable = asset.IsReissuable();
    record.fMetadataMutable = asset.IsMetadataMutable();
    record.fRemintable = asset.IsRemintable() && IsBurnable(asset.strName);
    record.fUnique = type == AssetType::UNIQUE;
    record.fBurnable = IsBurnable(asset.strName);
    record.hash = QString::fromStdString(EncodeAssetHashText(asset.GetMetadataHash()));
    record.permanentHash = QString::fromStdString(EncodeAssetHashText(asset.strPermanentIPFSHash));
    record.total = asset.nAmount;
    record.units = asset.units;
    record.burnedTotal = asset.nBurnedTotal;
    record.currentlyBurned = asset.nCurrentlyBurned;
    record.fTollData = asset.HasTollData();
    record.tollAmount = asset.nTollAmount;
    record.tollAddress = asset.HasTollData() ? QString::fromStdString(TollHolderToString(asset.strTollHolder)) : QString();
    record.fTollAmountMutable = asset.nTollAmountMutable != 0;
    record.fTollAddressMutable = asset.nTollHolderMutable != 0;
    record.tollBps = asset.nTollBps;
    record.fTollBpsMutable = asset.nTollBpsMutable != 0;
    record.tollMin = asset.nTollMin;
    record.fConsumable = asset.nConsumable != 0;
    record.consumedTotal = asset.nConsumedTotal;
    record.expiryHeight = asset.nExpiryHeight;
    record.graceEndHeight = asset.nExpiryHeight > 0 ? asset.nExpiryHeight + GetUniqueGraceBlocks() : 0;
    record.fExpired = false;
    record.ownerToken.clear();
    if (record.fUnique || record.fBurnable)
        record.ownerToken = QString::fromStdString(AssetUpdateOwnerToken(asset.strName));
}

bool CoreAssetUpdateBackend::record(const QString& name, AssetRecord& record, QString& error) const
{
    record = AssetRecord();
    record.name = name;
    CWallet* pwallet = wallet();
    LOCK2(cs_main, pwallet ? &pwallet->cs_wallet : nullptr);
    CNewAsset asset;
    AssetType type = AssetType::INVALID;
    std::string strError;
    if (!IsAssetNameValid(name.toStdString(), type, strError)) {
        error = tr("This is not the name of an asset.");
        return false;
    }
    if (type == AssetType::OWNER || !passets || !passets->GetAssetMetaDataIfExists(name.toStdString(), asset)) {
        error = tr("There is no asset with this name.");
        return false;
    }
    fillRecord(asset, record);
    record.fExpired = asset.IsExpiredAt(chainActive.Height() + 1);
    record.fRenewable = asset.nExpiryHeight > 0 && !asset.IsPastGraceAt(chainActive.Height() + 1, GetUniqueGraceBlocks());
    if (pwallet) {
        std::map<std::string, CAmount> mapBalances = Balances(pwallet);
        record.balance = mapBalances[asset.strName];
        record.locked = LockedAssetAmount(pwallet, asset.strName);
        record.fOwner = !record.ownerToken.isEmpty() && mapBalances.count(record.ownerToken.toStdString());
        if (!record.fOwner && !record.ownerToken.isEmpty())
            record.ownerVault = QString::fromStdString(VaultOfToken(pwallet, record.ownerToken.toStdString()));
    }
    return true;
}

std::string CoreAssetUpdateBackend::hashFromText(const QString& text)
{
    return DecodeAssetHashText(text.toStdString());
}

bool CoreAssetUpdateBackend::checkHash(const QString& hash) const
{
    return !hashFromText(hash).empty();
}

bool CoreAssetUpdateBackend::isValidAddress(const QString& address) const
{
    return IsValidDestinationString(address.toStdString());
}

qint64 CoreAssetUpdateBackend::cost(AssetChange::Operation operation) const
{
    switch (operation) {
    case AssetChange::Metadata:
    case AssetChange::Toll: return AssetUpdateBurnAmount((int8_t)AssetUpdateOperation::METADATA);
    case AssetChange::Remint: return AssetUpdateBurnAmount((int8_t)AssetUpdateOperation::REMINT);
    default: return 0;
    }
}

qint64 CoreAssetUpdateBackend::renewCost(int blocks) const
{
    return blocks > 0 ? UniqueIssueBurnAmount(blocks) : 0;
}

QList<AssetLock> CoreAssetUpdateBackend::locks(const QString& name) const
{
    QList<AssetLock> out;
    CWallet* pwallet = wallet();
    UniValue list;
    QString error;
    if (!pwallet || !CoreCall(pwallet, "listlockedassets", UniValue(UniValue::VARR), list, error))
        return out;
    for (unsigned int i = 0; i < list.size(); i++) {
        const UniValue& entry = list[i];
        if (find_value(entry, "asset").getValStr() != name.toStdString())
            continue;
        AssetLock lock;
        lock.txid = QString::fromStdString(find_value(entry, "txid").getValStr());
        lock.vout = find_value(entry, "vout").isNum() ? find_value(entry, "vout").get_int() : 0;
        try {
            lock.amount = AmountFromValue(find_value(entry, "amount"));
        } catch (...) {
            continue;
        }
        lock.address = QString::fromStdString(find_value(entry, "address").getValStr());
        lock.notBefore = find_value(entry, "not_before").isNum() ? find_value(entry, "not_before").get_int() : 0;
        lock.blocksLeft = find_value(entry, "blocks_left").isNum() ? find_value(entry, "blocks_left").get_int() : 0;
        out << lock;
    }
    return out;
}

bool CoreAssetUpdateBackend::consumptions(const QString& name, QList<AssetConsumption>& out, QString& error) const
{
    out.clear();
    UniValue params(UniValue::VARR), list;
    params.push_back(name.toStdString());
    if (!CoreCall(nullptr, "listassetconsumptions", params, list, error))
        return false;
    for (unsigned int i = 0; i < list.size(); i++) {
        const UniValue& entry = list[i];
        AssetConsumption c;
        c.txid = QString::fromStdString(find_value(entry, "txid").getValStr());
        c.height = find_value(entry, "height").isNum() ? find_value(entry, "height").get_int() : 0;
        try {
            c.amount = AmountFromValue(find_value(entry, "amount"));
        } catch (...) {
            continue;
        }
        const UniValue& memo = find_value(entry, "memo");
        const UniValue& reason = find_value(entry, "reason");
        c.memo = QString::fromStdString(memo.isStr() ? memo.get_str() : reason.isStr() ? reason.get_str() : std::string());
        out << c;
    }
    return true;
}

bool CoreAssetUpdateBackend::tollsActive() const
{
    return AreTollsDeployed();
}

bool CoreAssetUpdateBackend::assetsV3Active() const
{
    return AreAssetsV3Deployed();
}

QString CoreAssetUpdateBackend::consumeAddress() const
{
    return QString::fromStdString(GetParams().ConsumeAddress());
}

QString CoreAssetUpdateBackend::burnAddress() const
{
    return QString::fromStdString(GetParams().BurnMintAddress());
}

CReissueAsset CoreAssetUpdateBackend::updateFromChange(const CNewAsset& asset, const AssetChange& change)
{
    CReissueAsset update;
    update.strName = asset.strName;
    update.nVersion = 2;
    update.nOperation = (int8_t)(change.operation == AssetChange::Remint ? AssetUpdateOperation::REMINT : AssetUpdateOperation::METADATA);
    update.nUnits = -1;
    update.nReissuable = asset.IsReissuable() ? 1 : 0;
    update.nMetadataMutable = asset.IsMetadataMutable() && !change.fFixMetadata ? 1 : 0;
    update.nRemintable = asset.IsRemintable() && !change.fFixRemint ? 1 : 0;
    // CS-2: an update that doesn't carry the flag ends consumption for good
    update.nConsumable = asset.nConsumable;
    if (change.operation == AssetChange::Toll) {
        // The new terms; what the change doesn't give stays
        update.fToll = true;
        update.nTollAmount = change.tollAmount >= 0 ? change.tollAmount : asset.nTollAmount;
        update.strTollHolder = change.tollAddress.isEmpty() ? asset.strTollHolder : TollHolderFromString(change.tollAddress.toStdString());
        update.nTollAmountMutable = asset.nTollAmountMutable && !change.fFixTollAmount ? 1 : 0;
        update.nTollHolderMutable = asset.nTollHolderMutable && !change.fFixTollAddress ? 1 : 0;
        // PT-3: the percentage stays unless it is lowered; a toll that ends has none
        update.nTollBps = (uint16_t)(change.tollBps >= 0 ? change.tollBps : asset.nTollBps);
        update.nTollBpsMutable = asset.nTollBpsMutable && !change.fFixTollBps ? 1 : 0;
        update.nTollMin = asset.nTollMin; // PT-11: the minimum stays
        if (update.nTollAmount == 0 || update.nTollBps == 0) {
            update.nTollBps = 0;
            update.nTollBpsMutable = 0;
            update.nTollMin = 0;
        }
    } else if (change.operation == AssetChange::Remint) {
        update.nAmount = change.amount;
    } else {
        update.strIPFSHash = hashFromText(change.hash);
        update.strPermanentIPFSHash = hashFromText(change.permanentHash);
    }
    return update;
}

bool CoreAssetUpdateBackend::check(const AssetChange& change, AssetRecord& after, QString& error) const
{
    if (!record(change.name, after, error))
        return false;
    CNewAsset asset, result;
    LOCK(cs_main);
    if (!passets || !passets->GetAssetMetaDataIfExists(change.name.toStdString(), asset))
        return false;
    if (change.operation == AssetChange::Burn) {
        // As it will be when it is in a block
        ApplyAssetBurn(asset, change.amount);
        fillRecord(asset, after);
        after.balance -= change.amount;
        return true;
    }
    if (change.operation == AssetChange::Renew) {
        // RN-2: as it will be when it is in a block
        const int nNext = chainActive.Height() + 1;
        if (asset.nExpiryHeight <= 0) {
            error = tr("Only unique assets that expire can be renewed.");
            return false;
        }
        if (asset.IsPastGraceAt(nNext, GetUniqueGraceBlocks())) {
            error = tr("The grace period after the expiry is over: it can't be renewed.");
            return false;
        }
        const int64_t nExpiry = (int64_t)std::max((int)asset.nExpiryHeight, nNext) + change.renewBlocks;
        if (change.renewBlocks < 1 || nExpiry > 0x7fffffff) {
            error = tr("This many blocks is not possible.");
            return false;
        }
        asset.nExpiryHeight = (int)nExpiry;
        fillRecord(asset, after);
        after.fExpired = false;
        after.fRenewable = true;
        return true;
    }
    if (change.operation == AssetChange::Consume) {
        // CS-4, CS-6: as it will be when it is in a block
        if (!asset.nConsumable) {
            error = reasonText("bad-asset-v3-not-consumable");
            return false;
        }
        if (!change.memo.isEmpty() && hashFromText(change.memo).empty()) {
            error = tr("The memo must be an IPFS hash (CIDv0 or CIDv1) or a transaction ID.");
            return false;
        }
        asset.nConsumedTotal += change.amount;
        fillRecord(asset, after);
        after.fExpired = asset.IsExpiredAt(chainActive.Height() + 1);
        after.balance -= change.amount;
        return true;
    }
    const CReissueAsset update = updateFromChange(asset, change);
    CReissueAsset decoded;
    std::string strReject;
    if (!DecodeUpdateV2(EncodeUpdateV2(update), decoded, strReject) || !ApplyAssetUpdate(asset, update, result, strReject)) {
        error = reasonText(QString::fromStdString(strReject));
        return false;
    }
    fillRecord(result, after);
    return true;
}

QString CoreAssetUpdateBackend::reasonText(const QString& reason)
{
    if (reason == "bad-asset-v2-metadata-immutable")
        return tr("The metadata of this asset can't be changed.");
    if (reason == "bad-asset-v2-permanent")
        return tr("The permanent file is set for good, or may only be set to the hash that the asset has now.");
    if (reason == "bad-asset-v2-no-change")
        return tr("This would change nothing.");
    if (reason == "bad-asset-v2-not-reissuable")
        return tr("This asset can't be reissued.");
    if (reason == "bad-asset-v2-not-remintable")
        return tr("This asset can't be reminted.");
    if (reason == "bad-asset-v2-remint-amount")
        return tr("Not more can be reminted than is burned now.");
    if (reason == "bad-asset-v2-flag")
        return tr("A right that was given up can't be had back.");
    if (reason == "bad-asset-v2-amount")
        return tr("The amount doesn't fit the decimals or the largest total.");
    if (reason == "bad-asset-v2-not-found")
        return tr("There is no asset with this name.");
    if (reason == "bad-asset-v2-unique")
        return tr("A unique asset can only have its metadata changed.");
    if (reason == "bad-asset-v2-operation")
        return tr("This can't be changed in this way.");
    if (reason == "bad-asset-toll-raise")
        return tr("A toll can only be lowered.");
    if (reason == "bad-asset-toll-none")
        return tr("This asset has no toll, and one can't be added.");
    if (reason == "bad-asset-toll-amount-immutable")
        return tr("The toll amount of this asset is fixed.");
    if (reason == "bad-asset-toll-holder-immutable")
        return tr("The toll address of this asset is fixed.");
    if (reason == "bad-asset-toll-holder")
        return tr("The toll address must be a normal, script or token-controlled address.");
    if (reason == "bad-asset-toll-amount")
        return tr("This toll amount is not possible.");
    if (reason == "bad-asset-v3-not-consumable")
        return tr("This asset can't be consumed.");
    if (reason == "bad-txns-asset-expired")
        return tr("This unique asset has expired: it can only be burned or consumed.");
    if (reason == "bad-txns-asset-expired-key")
        return tr("An expired unique asset gives no authority.");
    if (reason == "bad-txns-asset-locked")
        return tr("Some of these units can't be spent before their height.");
    if (reason == "bad-asset-toll-bps")
        return tr("A percentage toll is 1 to 1000 basis points (0.01% to 10%).");
    if (reason == "bad-asset-toll-bps-immutable")
        return tr("The percentage of this toll is fixed.");
    if (reason == "assets-v3-not-active")
        return tr("Consumable assets, expiry, locks and percentage tolls are not active yet.");
    if (reason == "tolls-not-active")
        return tr("Tolls are not active yet.");
    if (reason == "asset-update-already-in-mempool")
        return tr("Another change of this asset is waiting for a block.");
    if (reason == "bad-reissue-v1-on-v2-asset")
        return tr("The asset can only be changed in the new form.");
    return reason;
}

bool CoreAssetUpdateBackend::startPrepare(const AssetChange& change)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    pending.reset();
    return worker->start([this, change, pwallet]() -> AssetWorker::Result {
        std::shared_ptr<Pending> next = std::make_shared<Pending>();
        next->change = change;
        next->reservekey.reset(new CReserveKey(pwallet));
        CAmount nFee = 0;
        QString error;
        {
            LOCK2(cs_main, pwallet->cs_wallet);
            std::pair<int, std::string> coreError;
            CCoinControl coinControl;
            CNewAsset asset;
            if (!AreAssetsV2Deployed()) {
                error = tr("Changing metadata, burning and reminting are not active on this network yet.");
            } else if (!passets || !passets->GetAssetMetaDataIfExists(change.name.toStdString(), asset)) {
                error = tr("There is no asset with this name.");
            } else if (change.operation == AssetChange::Consume) {
                const std::string memo = hashFromText(change.memo);
                if (!AreAssetsV3Deployed()) {
                    error = reasonText("assets-v3-not-active");
                } else {
                    const std::vector<std::pair<CAssetTransfer, std::string> > vTransfers{std::make_pair(CAssetTransfer(asset.strName, change.amount, memo, 0), GetParams().ConsumeAddress())};
                    if (!CreateTransferAssetTransaction(pwallet, coinControl, vTransfers, "", coreError, next->transaction, *next->reservekey, nFee))
                        error = reasonText(QString::fromStdString(coreError.second));
                }
            } else if (change.operation == AssetChange::Renew) {
                // As renewunique: the unique goes on with RN blocks, the burn in one output to the unique burn address (RN-3)
                std::string address = change.to.toStdString();
                CPubKey newKey;
                if (!AreAssetsV3Deployed()) {
                    error = reasonText("assets-v3-not-active");
                } else if (address.empty() && !pwallet->GetKeyFromPool(newKey)) {
                    error = tr("There is no new address left. Unlock the wallet and try again.");
                } else {
                    if (address.empty()) {
                        pwallet->SetAddressBook(newKey.GetID(), "", "receive");
                        address = EncodeDestination(newKey.GetID());
                    }
                    CAssetTransfer transfer(asset.strName, UNIQUE_ASSET_AMOUNT, "", 0);
                    transfer.nRenewBlocks = change.renewBlocks;
                    const std::vector<std::pair<CAssetTransfer, std::string> > vTransfers{std::make_pair(transfer, address)};
                    if (!CreateTransferAssetTransaction(pwallet, coinControl, vTransfers, "", coreError, next->transaction, *next->reservekey, nFee))
                        error = reasonText(QString::fromStdString(coreError.second));
                }
            } else if (change.operation == AssetChange::Burn) {
                const std::vector<std::pair<CAssetTransfer, std::string> > vTransfers{std::make_pair(CAssetTransfer(asset.strName, change.amount), GetParams().BurnMintAddress())};
                if (!CreateTransferAssetTransaction(pwallet, coinControl, vTransfers, "", coreError, next->transaction, *next->reservekey, nFee))
                    error = reasonText(QString::fromStdString(coreError.second));
            } else {
                const CReissueAsset update = updateFromChange(asset, change);
                std::string address = change.to.toStdString();
                CPubKey newKey;
                std::string strError;
                if (!pwallet->GetKeyFromPool(newKey)) {
                    error = tr("There is no new address left. Unlock the wallet and try again.");
                } else {
                    // The change and the owner token go to a new address of this wallet
                    pwallet->SetAddressBook(newKey.GetID(), "", "receive");
                    coinControl.destChange = newKey.GetID();
                    if (address.empty())
                        address = EncodeDestination(newKey.GetID());
                    if (!CreateReissueAssetTransaction(pwallet, coinControl, update, address, coreError, next->transaction, *next->reservekey, nFee))
                        error = reasonText(QString::fromStdString(coreError.second));
                    else if (!ContextualCheckAssetUpdate(passets, update, *next->transaction.tx, strError))
                        error = reasonText(QString::fromStdString(strError));
                }
            }
        }
        return [this, next, change, nFee, error]() {
            if (error.isEmpty())
                pending = next;
            Q_EMIT prepared(change, nFee, error);
        };
    });
}

bool CoreAssetUpdateBackend::startSend()
{
    CWallet* pwallet = wallet();
    if (!pwallet || !pending)
        return false;

    std::shared_ptr<Pending> current = pending;
    pending.reset();
    return worker->start([this, current, pwallet]() -> AssetWorker::Result {
        QString error, txid;
        CValidationState state;
        if (pwallet->CommitTransaction(current->transaction, *current->reservekey, g_connman.get(), state))
            txid = QString::fromStdString(current->transaction.GetHash().GetHex());
        else
            error = reasonText(QString::fromStdString(state.GetRejectReason()));
        const AssetChange change = current->change;
        return [this, change, txid, error]() {
            somethingChanged();
            Q_EMIT sent(change, txid, error);
        };
    });
}

bool CoreAssetUpdateBackend::isWorking() const
{
    return worker->isWorking();
}

bool CoreAssetUpdateBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreAssetUpdateBackend::unlockWallet()
{
    return UnlockWalletModel(walletModel);
}

QString CoreAssetUpdateBackend::formatCoins(qint64 amount) const
{
    return FormatCoins(walletModel, amount);
}

void CoreAssetUpdateBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY);
}

void CoreAssetUpdateBackend::somethingChanged()
{
    startReport();
}

void CoreAssetUpdateBackend::report()
{
    const AssetFeatureStatus before = cachedStatus;
    if (status() != before)
        Q_EMIT statusChanged();
    Q_EMIT changed();
}
