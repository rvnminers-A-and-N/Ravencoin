// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "coreassetdetailsbackend.h"

#include "assetamount.h"
#include "assetworker.h"
#include "clientmodel.h"
#include "coreassetupdatebackend.h"
#include "optionsmodel.h"
#include "tokenwarnings.h"
#include "transactiontablemodel.h"
#include "walletmodel.h"

#include "assets/assetdb.h"
#include "assets/assets.h"
#include "assets/mineable.h"
#include "assets/restricteddb.h"
#include "base58.h"
#include "sync.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QDateTime>
#include <QTimer>

static const int REPORT_DELAY = 500; // milliseconds
static const size_t MAX_SHOWN_HOLDERS = 20000;

namespace {

AssetDetails::Kind KindFromCore(AssetType type)
{
    switch (type) {
    case AssetType::ROOT: return AssetDetails::Root;
    case AssetType::SUB: return AssetDetails::Sub;
    case AssetType::UNIQUE: return AssetDetails::Unique;
    case AssetType::MSGCHANNEL: return AssetDetails::Channel;
    case AssetType::QUALIFIER: return AssetDetails::Qualifier;
    case AssetType::SUB_QUALIFIER: return AssetDetails::SubQualifier;
    case AssetType::RESTRICTED: return AssetDetails::Restricted;
    case AssetType::MINEABLE: return AssetDetails::Mineable;
    case AssetType::OWNER: return AssetDetails::Owner;
    default: return AssetDetails::Other;
    }
}

/** The token that controls an asset, empty if there is none */
std::string GetControllingToken(const std::string& name, AssetType type)
{
    switch (type) {
    case AssetType::ROOT:
    case AssetType::SUB:
        return name + OWNER_TAG;
    case AssetType::UNIQUE:
    case AssetType::MSGCHANNEL:
        return GetParentName(name) + OWNER_TAG;
    case AssetType::MINEABLE:
        return MineableFundToken(name);
    case AssetType::RESTRICTED:
        return RestrictedNameToOwnerName(name);
    case AssetType::SUB_QUALIFIER:
        return GetParentName(name);
    default:
        return std::string();
    }
}

/** The unspent outputs of one asset. Locks must be held. */
std::vector<AssetCoin> GetCoins(CWallet* wallet, const std::string& name)
{
    std::vector<AssetCoin> vCoins;
    for (const auto& item : wallet->mapWallet) {
        const CWalletTx& wtx = item.second;
        const int nDepth = wtx.GetDepthInMainChain();
        if (nDepth < 0 || (nDepth == 0 && !wtx.InMempool()))
            continue;
        for (unsigned int i = 0; i < wtx.tx->vout.size(); i++) {
            const CTxOut& out = wtx.tx->vout[i];
            if (!out.scriptPubKey.IsAnyAssetScript() || wallet->IsSpent(item.first, i) || !(wallet->IsMine(out) & ISMINE_SPENDABLE))
                continue;
            CAssetOutputEntry data;
            if (!GetAssetData(out.scriptPubKey, data, true) || data.assetName != name)
                continue;
            AssetCoin coin;
            coin.txid = QString::fromStdString(item.first.GetHex());
            coin.n = i;
            const std::string address = EncodeDestination(data.destination);
            coin.address = QString::fromStdString(address);
            coin.amount = data.nAmount;
            coin.confirmations = nDepth;
            coin.fLocked = wallet->IsLockedCoin(item.first, i);
            coin.fFrozen = IsAssetNameAnRestricted(name) && passets && passets->CheckForAddressRestriction(name, address, true);
            vCoins.push_back(coin);
        }
    }
    return vCoins;
}

} // namespace

CoreAssetDetailsBackend::CoreAssetDetailsBackend(QObject* parent) :
    AssetDetailsBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    fChainChanged(false),
    fWalletChanged(false),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading..."))
{
    reportTimer = new QTimer(this);
    reportTimer->setSingleShot(true);
    connect(reportTimer, SIGNAL(timeout()), this, SLOT(report()));
}

CoreAssetDetailsBackend::~CoreAssetDetailsBackend()
{
    delete worker; // before what it uses
}

void CoreAssetDetailsBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(blocksChanged()));
    blocksChanged();
}

void CoreAssetDetailsBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    if (walletModel)
        connect(walletModel, SIGNAL(balanceChanged(CAmount,CAmount,CAmount,CAmount,CAmount,CAmount)), this, SLOT(balanceChanged()));
    balanceChanged();
}

AssetFeatureStatus CoreAssetDetailsBackend::status() const
{
    if (!passets || !passetsdb)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The asset database is not available. A restart might help."));

    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;

    if (!AreAssetsDeployed())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate assets have not been downloaded yet.") : tr("Assets are not active on this chain yet."));
    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. What is shown may be out of date."));
    return cachedStatus = AssetFeatureStatus();
}

bool CoreAssetDetailsBackend::isIndexed() const
{
    return fAssetIndex;
}

QStringList CoreAssetDetailsBackend::assets() const
{
    QStringList list;
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    if (!wallet)
        return list;

    LOCK2(cs_main, wallet->cs_wallet);
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    wallet->AvailableAssets(mapAssetCoins, false);
    for (const auto& item : mapAssetCoins)
        list.append(QString::fromStdString(item.first));
    return list;
}

bool CoreAssetDetailsBackend::details(const QString& _name, AssetDetails& details, QString& error) const
{
    const std::string name = _name.toStdString();
    details = AssetDetails();
    details.name = _name;

    AssetType type;
    std::string strError;
    if (!IsAssetNameValid(name, type, strError)) {
        error = tr("This is not the name of an asset.");
        return false;
    }
    details.kind = KindFromCore(type);

    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    LOCK2(cs_main, wallet ? &wallet->cs_wallet : nullptr);
    if (!passets) {
        error = tr("The asset database is not available. A restart might help.");
        return false;
    }

    if (type == AssetType::OWNER) {
        // Owner tokens have no data of their own
        const std::string asset = name.substr(0, name.size() - 1);
        if (!passets->CheckIfAssetExists(asset)) {
            error = tr("There is no asset with this name.");
            return false;
        }
        details.amount = OWNER_ASSET_AMOUNT;
        details.units = OWNER_UNITS;
    } else {
        CNewAsset asset;
        int nHeight = 0;
        uint256 hashBlock;
        if (!passets->GetAssetMetaDataIfExists(name, asset, nHeight, hashBlock)) {
            error = tr("There is no asset with this name.");
            return false;
        }
        details.amount = asset.nAmount;
        details.units = asset.units;
        details.fReissuable = asset.nReissuable != 0;
        if (asset.nHasIPFS)
            details.hash = QString::fromStdString(EncodeAssetData(asset.strIPFSHash));
        details.height = nHeight;
    }

    const std::string token = GetControllingToken(name, type);
    details.ownerToken = QString::fromStdString(token);

    if (type == AssetType::RESTRICTED) {
        CNullAssetTxVerifierString verifier;
        if (passets->GetAssetVerifierStringIfExists(name, verifier))
            details.verifier = QString::fromStdString(verifier.verifier_string);
        details.fFrozen = passets->CheckForGlobalRestriction(name, true);
    }

    // With the next asset rules
    if (AreAssetsV2Deployed()) {
        CNewAsset record;
        if (passets->GetAssetMetaDataIfExists(name, record) && (type == AssetType::ROOT || type == AssetType::SUB || type == AssetType::RESTRICTED || type == AssetType::UNIQUE)) {
            details.fRecord = true;
            CoreAssetUpdateBackend::fillRecord(record, details.record);
            details.record.fExpired = record.IsExpiredAt(chainActive.Height() + 1);
            details.record.locked = CoreAssetUpdateBackend::LockedAssetAmount(wallet, record.strName);
            if (!record.strPermanentIPFSHash.empty() || record.nRecordVersion == 2)
                details.hash = details.record.hash; // also the forms of hashes that only these records have
        }
        for (const TokenControl& control : FindTokenControls(walletModel, QStringList(_name))) {
            for (const TokenControl::Vault& vault : control.vaults)
                details.vaults << tr("%1, opened by %2 of %3 tokens: %4").arg(vault.name).arg(vault.required).arg(vault.tokens).arg(vault.contents.join(", "));
            if (!control.mineable.isEmpty())
                details.mineable = tr("The owner's share of %1: %2 of every payout. Backlog: %3 payouts").arg(control.mineable, control.mineableShare).arg(control.mineableBacklog);
        }
        CMineableSchedule schedule;
        if (type == AssetType::MINEABLE && mineableRegistry.Get(name, schedule)) {
            const int units = schedule.asset.nUnits;
            details.mineable = tr("%1 every %2 blocks, %3 in all. Payouts: %4, claimed: %5, backlog: %6")
                .arg(AssetAmount::format(schedule.asset.nPerBlock, units, true)).arg(schedule.asset.nInterval).arg(AssetAmount::format(schedule.asset.nTotal, units, true))
                .arg(schedule.asset.Payouts()).arg(schedule.nClaimed).arg(schedule.Backlog(chainActive.Height() + 1));
        }
    }

    if (wallet) {
        if (details.fRecord) {
            const std::string recordToken = details.record.ownerToken.toStdString();
            for (const AssetCoin& coin : GetCoins(wallet, name))
                details.record.balance += coin.fLocked || coin.fFrozen ? 0 : coin.amount;
            details.record.fOwner = !recordToken.empty() && !GetCoins(wallet, recordToken).empty();
        }
        details.fOwner = !token.empty() && !GetCoins(wallet, token).empty();
        for (const AssetCoin& coin : GetCoins(wallet, name)) {
            if (coin.fLocked || coin.fFrozen || details.fFrozen)
                details.locked += coin.amount;
            else
                details.balance += coin.amount;
        }
    }
    return true;
}

QList<AssetHistoryEntry> CoreAssetDetailsBackend::history(const QString& name) const
{
    QList<AssetHistoryEntry> list;
    const TransactionTableModel* model = walletModel ? walletModel->getTransactionTableModel() : nullptr;
    if (!model)
        return list;

    for (int row = 0; row < model->rowCount(QModelIndex()); row++) {
        const QModelIndex index = model->index(row, 0);
        if (model->data(index, TransactionTableModel::AssetNameRole).toString() != name)
            continue;
        AssetHistoryEntry entry;
        entry.txid = model->data(index, TransactionTableModel::TxHashRole).toString();
        entry.n = row;
        entry.time = model->data(index, TransactionTableModel::DateRole).toDateTime().toMSecsSinceEpoch() / 1000;
        entry.type = model->data(model->index(row, TransactionTableModel::Type), Qt::DisplayRole).toString();
        entry.address = model->data(index, TransactionTableModel::AddressRole).toString();
        entry.amount = model->data(index, TransactionTableModel::AmountRole).toLongLong();
        entry.fConfirmed = model->data(index, TransactionTableModel::ConfirmedRole).toBool();
        list.append(entry);
    }
    return list;
}

QList<AssetCoin> CoreAssetDetailsBackend::coins(const QString& name) const
{
    QList<AssetCoin> list;
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    if (wallet) {
        LOCK2(cs_main, wallet->cs_wallet);
        for (const AssetCoin& coin : GetCoins(wallet, name.toStdString()))
            list.append(coin);
    }
    return list;
}

void CoreAssetDetailsBackend::setLocked(const AssetCoin& coin, bool fLocked)
{
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    if (!wallet)
        return;
    const COutPoint out(uint256S(coin.txid.toStdString()), coin.n);
    {
        LOCK2(cs_main, wallet->cs_wallet);
        if (fLocked)
            wallet->LockCoin(out);
        else
            wallet->UnlockCoin(out);
    }
    balanceChanged();
}

bool CoreAssetDetailsBackend::startHolders(const QString& name)
{
    return worker->start([this, name]() -> AssetWorker::Result {
        std::vector<std::pair<std::string, CAmount> > vHolders;
        size_t nHolders = 0;
        CAmount nTotal = 0;
        QString error;
        if (!fAssetIndex || !passetsdb)
            error = tr("The asset index is off.");
        else if (!passetsdb->GetHolders(name.toStdString(), MAX_SHOWN_HOLDERS, vHolders, nHolders, nTotal))
            error = tr("The database couldn't be read.");
        QList<HolderEntry> holders;
        for (const auto& holder : vHolders) {
            HolderEntry entry;
            entry.address = QString::fromStdString(holder.first);
            entry.amount = holder.second;
            holders.append(entry);
        }
        return [this, name, holders, nHolders, nTotal, error]() { Q_EMIT holdersReady(name, holders, nHolders, nTotal, error); };
    });
}

bool CoreAssetDetailsBackend::startTagged(const QString& name)
{
    return worker->start([this, name]() -> AssetWorker::Result {
        std::string qualifier = name.toStdString();
        std::vector<std::string> vAddresses;
        QString error;
        if (!prestricteddb || !prestricteddb->GetQualifierAddresses(qualifier, vAddresses))
            error = tr("The database couldn't be read.");
        QList<HolderEntry> holders;
        for (size_t i = 0; i < vAddresses.size() && i < MAX_SHOWN_HOLDERS; i++) {
            HolderEntry entry;
            entry.address = QString::fromStdString(vAddresses[i]);
            holders.append(entry);
        }
        const int count = vAddresses.size();
        return [this, name, holders, count, error]() { Q_EMIT taggedReady(name, holders, count, error); };
    });
}

bool CoreAssetDetailsBackend::isWorking() const
{
    return worker->isWorking();
}

QString CoreAssetDetailsBackend::gatewayUrl() const
{
    return walletModel && walletModel->getOptionsModel() ? walletModel->getOptionsModel()->getIpfsUrl() : QString();
}

void CoreAssetDetailsBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY);
}

void CoreAssetDetailsBackend::blocksChanged()
{
    fChainChanged = true;
    startReport();
}

void CoreAssetDetailsBackend::balanceChanged()
{
    fWalletChanged = true;
    startReport();
}

void CoreAssetDetailsBackend::report()
{
    const bool fChain = fChainChanged;
    const bool fWallet = fWalletChanged;
    fChainChanged = fWalletChanged = false;

    const AssetFeatureStatus before = cachedStatus;
    if (status() != before)
        Q_EMIT statusChanged();
    if (fChain)
        Q_EMIT chainChanged();
    if (fWallet)
        Q_EMIT walletChanged();
}
