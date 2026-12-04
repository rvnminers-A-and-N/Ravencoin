// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corevaultsbackend.h"

#include "assetamount.h"
#include "assetworker.h"
#include "clientmodel.h"
#include "corecall.h"
#include "walletmodel.h"

#include "assets/assetdb.h"
#include "assets/assets.h"
#include "assets/assettypes.h"
#include "base58.h"
#include "coins.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "init.h"
#include "net.h"
#include "policy/policy.h"
#include "psbt.h"
#include "rpc/server.h"
#include "script/interpreter.h"
#include "script/standard.h"
#include "streams.h"
#include "sync.h"
#include "txdb.h"
#include "txmempool.h"
#include "util.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/coincontrol.h"
#include "wallet/wallet.h"

#include <QDateTime>
#include <QTimer>

#include <set>

static const int REPORT_DELAY = 250;         // milliseconds
static const size_t MAX_SHOWN_HOLDERS = 2;   // a token has one

/** What goes with the hex, so that another wallet knows what it has been given */
static const char* const PROPOSAL_TYPE = "assetauth-spend";
static const int PROPOSAL_VERSION = 1;

/** A deposit that was prepared; its key goes back to the wallet if it isn't sent */
struct CoreVaultsBackend::PendingDeposit
{
    VaultDeposit deposit;
    CWalletTx transaction;
    std::unique_ptr<CReserveKey> reservekey;
};

namespace {

int UnitsOf(const std::string& name)
{
    CNewAsset asset;
    if (name.empty())
        return AssetAmount::MAX_DECIMALS;
    if (IsAssetNameAnOwner(name))
        return OWNER_UNITS;
    if (passets && passets->GetAssetMetaDataIfExists(name, asset))
        return asset.units;
    return MAX_UNIT;
}

QString OutpointText(const COutPoint& outpoint)
{
    return QString::fromStdString(outpoint.hash.GetHex()) + ":" + QString::number(outpoint.n);
}

bool ParseOutpoint(const QString& text, COutPoint& outpoint)
{
    const QStringList parts = text.trimmed().split(":");
    bool ok = false;
    if (parts.size() != 2 || parts[0].size() != 64 || !IsHex(parts[0].toStdString()))
        return false;
    outpoint = COutPoint(uint256S(parts[0].toStdString()), parts[1].toUInt(&ok));
    return ok;
}

/** The coin or the asset of an output */
void ReadOutput(const CTxOut& out, QString& address, QString& asset, qint64& amount, int& units)
{
    CTxDestination dest;
    if (ExtractDestination(out.scriptPubKey, dest))
        address = QString::fromStdString(EncodeDestination(dest));
    std::string name;
    CAmount nAmount = 0;
    if (out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(out.scriptPubKey, name, nAmount)) {
        asset = QString::fromStdString(name);
        amount = nAmount;
        units = UnitsOf(name);
    } else {
        asset.clear();
        amount = out.nValue;
        units = AssetAmount::MAX_DECIMALS;
    }
}

/** Tokens that keys (or scripts) of this wallet hold. Locks must be held. */
std::map<std::string, std::pair<COutPoint, CTxOut> > HeldTokens(CWallet* pwallet)
{
    std::map<std::string, std::pair<COutPoint, CTxOut> > mapHeld;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
    for (const auto& item : mapAssetCoins) {
        if (!IsAssetAuthName(item.first))
            continue;
        for (const COutput& out : item.second) {
            const CTxOut& txout = out.tx->tx->vout[out.i];
            if (out.fSpendable && !txout.scriptPubKey.IsAssetAuthScript())
                mapHeld[item.first] = std::make_pair(COutPoint(out.tx->GetHash(), out.i), txout);
        }
    }
    return mapHeld;
}

struct Lists
{
    QList<VaultEntry> vaults;
    QList<VaultKey> keys;
    QList<VaultSource> sources;
};

Lists ReadLists(CWallet* pwallet)
{
    Lists lists;
    LOCK2(cs_main, pwallet->cs_wallet);
    if (!AreAssetsV2Deployed())
        return lists;
    pwallet->WatchAssetAuthOfHeldTokens();

    const std::map<std::string, std::pair<COutPoint, CTxOut> > mapHeld = HeldTokens(pwallet);
    for (const auto& item : mapHeld) {
        VaultKey key;
        key.name = QString::fromStdString(item.first);
        key.fUnique = !IsAssetNameAnOwner(item.first);
        key.outpoint = OutpointText(item.second.first);
        lists.keys.append(key);
    }

    // What is in the vaults, and which tokens are
    std::map<uint160, std::map<std::string, VaultContent> > mapContents;
    std::map<std::string, uint160> mapTokenVault;
    for (const auto& entry : pwallet->mapWallet) {
        const CWalletTx& wtx = entry.second;
        for (unsigned int i = 0; i < wtx.tx->vout.size(); i++) {
            const CTxOut& out = wtx.tx->vout[i];
            uint160 hash;
            if (!out.scriptPubKey.IsAssetAuthScript() || !AssetAuthHashFromScript(out.scriptPubKey, hash) || !pwallet->IsAssetAuthOutput(wtx, i) || pwallet->IsSpent(entry.first, i))
                continue;
            QString address, asset;
            qint64 amount = 0;
            int units = 0;
            ReadOutput(out, address, asset, amount, units);
            VaultContent& content = mapContents[hash][asset.toStdString()];
            content.asset = asset;
            content.amount += amount;
            content.units = units;
            content.outputs++;
            if (!asset.isEmpty())
                mapTokenVault[asset.toStdString()] = hash;
        }
    }

    CAssetsCache* cache = GetCurrentAssetCache();
    std::set<uint160> setOpen;
    std::map<uint160, CAssetAuthPreimage> mapPreimages;
    for (const auto& item : pwallet->GetAssetAuthPreimages()) {
        CAssetAuthPreimage preimage;
        std::string strError;
        if (!AssetAuthPreimageStrictFromRaw(item.second, preimage, strError))
            continue;
        mapPreimages[item.first] = preimage;

        VaultEntry vault;
        const CTxDestination dest = CAssetAuthID(item.first);
        vault.address = QString::fromStdString(EncodeDestination(dest));
        vault.preimage = QString::fromStdString(HexStr(item.second));
        vault.required = preimage.nRequired;
        const auto book = pwallet->mapAddressBook.find(dest);
        if (book != pwallet->mapAddressBook.end())
            vault.label = QString::fromStdString(book->second.name);
        for (const std::string& name : preimage.vOwnerAssetNames) {
            VaultToken token;
            token.name = QString::fromStdString(name);
            const auto held = mapHeld.find(name);
            const auto inVault = mapTokenVault.find(name);
            CTxDestination holder;
            if (held != mapHeld.end()) {
                token.place = VaultToken::Here;
                if (ExtractDestination(held->second.second.scriptPubKey, holder))
                    token.address = QString::fromStdString(EncodeDestination(holder));
            } else if (inVault != mapTokenVault.end()) {
                token.place = VaultToken::InVault;
                token.address = QString::fromStdString(EncodeDestination(CAssetAuthID(inVault->second)));
            } else if (cache && !cache->CheckIfAssetExists(IsAssetNameAnOwner(name) ? name.substr(0, name.size() - 1) : name)) {
                token.place = VaultToken::NotIssued;
            } else if (fAssetIndex && passetsdb) {
                std::vector<std::pair<std::string, CAmount> > vHolders;
                size_t nHolders = 0;
                CAmount nTotal = 0;
                if (passetsdb->GetHolders(name, MAX_SHOWN_HOLDERS, vHolders, nHolders, nTotal) && !vHolders.empty())
                    token.address = QString::fromStdString(vHolders[0].first);
            }
            vault.tokens.append(token);
        }
        for (const auto& content : mapContents[item.first])
            vault.contents.append(content.second);
        lists.vaults.append(vault);
    }

    // Which ones can this wallet open? A token in a vault that it can open counts.
    for (bool fProgress = true; fProgress;) {
        fProgress = false;
        for (const auto& item : mapPreimages) {
            if (setOpen.count(item.first))
                continue;
            unsigned int nFound = 0;
            for (const std::string& name : item.second.vOwnerAssetNames) {
                const auto inVault = mapTokenVault.find(name);
                if (mapHeld.count(name) || (inVault != mapTokenVault.end() && setOpen.count(inVault->second)))
                    nFound++;
            }
            if (nFound >= item.second.nRequired) {
                setOpen.insert(item.first);
                fProgress = true;
            }
        }
    }
    for (VaultEntry& vault : lists.vaults) {
        const CTxDestination dest = DecodeDestination(vault.address.toStdString());
        const CAssetAuthID* id = boost::get<CAssetAuthID>(&dest);
        vault.fOpens = id && setOpen.count(*id);
    }

    VaultSource coin;
    coin.available = pwallet->GetBalance();
    lists.sources.append(coin);
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
    for (const auto& item : mapAssetCoins) {
        VaultSource source;
        source.asset = QString::fromStdString(item.first);
        source.units = UnitsOf(item.first);
        for (const COutput& out : item.second) {
            CAssetOutputEntry data;
            if (out.fSpendable && GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
                source.available += data.nAmount;
        }
        if (source.available > 0)
            lists.sources.append(source);
    }
    return lists;
}

/** A transaction that was given to this wallet, with what was said about its inputs */
struct Proposal
{
    CMutableTransaction mtx;
    UniValue prevtxs{UniValue::VARR};
    std::map<COutPoint, std::vector<unsigned char> > mapPreimages;
    std::string psbt;   //!< base64, if it is a partially signed transaction
};

bool IsPsbtText(const std::string& text)
{
    return text.compare(0, 6, "cHNidP") == 0;
}

bool ReadProposal(const QString& text, Proposal& proposal, QString& error)
{
    std::string hex = text.trimmed().toStdString();
    UniValue value;
    if (IsPsbtText(hex)) {
        PartiallySignedTransaction psbt;
        std::string strError;
        if (!DecodeBase64PSBT(psbt, hex, strError) || !psbt.tx || psbt.tx->vin.empty()) {
            error = QObject::tr("The partially signed transaction can't be read: %1").arg(QString::fromStdString(strError));
            return false;
        }
        proposal.psbt = hex;
        proposal.mtx = *psbt.tx;
        // What is complete is shown complete; the rest without signatures
        PartiallySignedTransaction final(psbt);
        CMutableTransaction extracted;
        if (FinalizeAndExtractPSBT(final, extracted))
            proposal.mtx = extracted;
        for (size_t i = 0; i < psbt.inputs.size() && i < psbt.tx->vin.size(); i++) {
            for (const auto& preimage : psbt.inputs[i].hash160_preimages)
                proposal.mapPreimages[psbt.tx->vin[i].prevout] = std::vector<unsigned char>(preimage.second.begin(), preimage.second.end());
        }
        return true;
    }
    if (!IsHex(hex)) {
        if (!value.read(hex) || !value.isObject() || !find_value(value, "hex").isStr()) {
            error = QObject::tr("This is neither a transaction nor a proposal of a token-controlled address.");
            return false;
        }
        const UniValue& type = find_value(value, "type");
        const UniValue& version = find_value(value, "version");
        if (type.isStr() && (type.get_str() != PROPOSAL_TYPE || !version.isNum() || version.get_int() != PROPOSAL_VERSION)) {
            error = QObject::tr("This was made by another version of the wallet.");
            return false;
        }
        hex = find_value(value, "hex").get_str();
        const UniValue& prevtxs = find_value(value, "prevtxs");
        if (prevtxs.isArray())
            proposal.prevtxs = prevtxs;
    }
    if (!DecodeHexTx(proposal.mtx, hex, true) || proposal.mtx.vin.empty()) {
        error = QObject::tr("The transaction can't be read.");
        return false;
    }
    for (size_t i = 0; i < proposal.prevtxs.size(); i++) {
        const UniValue& prev = proposal.prevtxs[i];
        const UniValue& txid = find_value(prev, "txid");
        const UniValue& vout = find_value(prev, "vout");
        const UniValue& preimage = find_value(prev, "assetAuthPreimage");
        if (prev.isObject() && txid.isStr() && vout.isNum() && preimage.isStr() && IsHex(preimage.get_str()))
            proposal.mapPreimages[COutPoint(uint256S(txid.get_str()), vout.get_int())] = ParseHex(preimage.get_str());
    }
    return true;
}

/** Everything a signer has to see. Only what this node knows itself counts, not what the text says about the inputs. */
VaultTransaction Describe(CWallet* pwallet, const Proposal& proposal)
{
    VaultTransaction result;
    LOCK2(cs_main, pwallet->cs_wallet);

    CCoinsView viewDummy;
    CCoinsViewCache view(&viewDummy);
    {
        LOCK(mempool.cs);
        CCoinsViewMemPool viewMempool(pcoinsTip, mempool);
        view.SetBackend(viewMempool);
        for (const CTxIn& in : proposal.mtx.vin)
            view.AccessCoin(in.prevout);
        view.SetBackend(viewDummy);
    }
    const int nHeight = std::max(GetAssetsV2Height(chainActive.Tip()), 0);

    // The preimages are not part of an unsigned transaction: put them in for the check
    CMutableTransaction mtx(proposal.mtx);
    for (CTxIn& in : mtx.vin) {
        const Coin& coin = view.AccessCoin(in.prevout);
        uint160 hash;
        if (coin.IsSpent() || !IsAssetAuthInput(coin, nHeight) || !AssetAuthHashFromScript(coin.out.scriptPubKey, hash) || !in.scriptSig.empty())
            continue;
        std::vector<unsigned char> vchPreimage;
        const auto given = proposal.mapPreimages.find(in.prevout);
        if (given != proposal.mapPreimages.end() && Hash160(given->second) == hash)
            vchPreimage = given->second;
        else if (!pwallet->GetAssetAuthPreimage(hash, vchPreimage))
            continue;
        in.scriptSig = CScript() << vchPreimage;
    }
    const CTransaction tx(mtx);

    CAmount nIn = 0;
    bool fKnown = true;
    for (const CTxIn& in : tx.vin) {
        VaultTransaction::Input input;
        input.outpoint = OutpointText(in.prevout);
        const Coin& coin = view.AccessCoin(in.prevout);
        input.fKnown = !coin.IsSpent();
        if (input.fKnown) {
            ReadOutput(coin.out, input.address, input.asset, input.amount, input.units);
            input.fMine = pwallet->IsMine(coin.out) & ISMINE_SPENDABLE;
            input.fVault = IsAssetAuthInput(coin, nHeight);
            nIn += coin.out.nValue;
        }
        fKnown = fKnown && input.fKnown;
        result.inputs.append(input);
    }

    if (fKnown) {
        std::string strError;
        std::vector<CAssetAuthInputInfo> vInfo;
        if (!CheckTxAssetAuthInputs(tx, view, nHeight, strError, &vInfo))
            result.problem = QString::fromStdString(strError);
        QStringList keys;
        for (const CAssetAuthInputInfo& info : vInfo) {
            VaultTransaction::Input& input = result.inputs[info.nIndex];
            input.required = info.preimage.nRequired;
            for (const std::string& name : info.preimage.vOwnerAssetNames)
                input.names << QString::fromStdString(name);
            for (const std::string& name : info.vAuthorizingAssets)
                input.moved << QString::fromStdString(name);
            input.fAuthorised = info.fAuthorized;
            keys << input.names;
        }
        for (VaultTransaction::Input& input : result.inputs)
            input.fKey = !input.asset.isEmpty() && keys.contains(input.asset);
        result.fee = nIn - tx.GetValueOut();

        // Signed completely? Scripts are only checked here
        bool fComplete = true;
        const CTransaction txGiven(proposal.mtx);
        PrecomputedTransactionData data(txGiven);
        for (unsigned int i = 0; i < txGiven.vin.size() && fComplete; i++) {
            const CTxOut& out = view.AccessCoin(txGiven.vin[i].prevout).out;
            ScriptError error;
            fComplete = VerifyScript(txGiven.vin[i].scriptSig, out.scriptPubKey, &txGiven.vin[i].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL,
                                     TransactionSignatureChecker(&txGiven, i, out.nValue, data), &error);
        }
        result.fComplete = fComplete && result.problem.isEmpty();
    }

    for (const CTxOut& out : tx.vout) {
        VaultTransaction::Output output;
        ReadOutput(out, output.address, output.asset, output.amount, output.units);
        output.fMine = pwallet->IsMine(out) & ISMINE_SPENDABLE;
        output.fVault = out.scriptPubKey.IsAssetAuthScript();
        result.outputs.append(output);
    }

    const CTransaction txGiven(proposal.mtx);
    result.hex = QString::fromStdString(EncodeHexTx(txGiven));
    result.txid = QString::fromStdString(txGiven.GetHash().GetHex());
    if (!proposal.psbt.empty()) {
        result.fPsbt = true;
        result.text = QString::fromStdString(proposal.psbt);
        return result;
    }
    UniValue text(UniValue::VOBJ);
    text.push_back(Pair("type", PROPOSAL_TYPE));
    text.push_back(Pair("version", PROPOSAL_VERSION));
    text.push_back(Pair("hex", result.hex.toStdString()));
    text.push_back(Pair("prevtxs", proposal.prevtxs));
    result.text = QString::fromStdString(text.write(1));
    return result;
}

UniValue AmountValue(qint64 amount)
{
    return UniValue(UniValue::VNUM, ValueFromAmountString(amount, AssetAmount::MAX_DECIMALS));
}

UniValue SpendOutputs(const VaultSpend& spend)
{
    UniValue value;
    if (spend.asset.isEmpty()) {
        value = AmountValue(spend.amount);
    } else {
        UniValue transfer(UniValue::VOBJ);
        transfer.push_back(Pair(spend.asset.toStdString(), AmountValue(spend.amount)));
        value = UniValue(UniValue::VOBJ);
        value.push_back(Pair("transfer", transfer));
    }
    UniValue outputs(UniValue::VOBJ);
    outputs.push_back(Pair(spend.to.toStdString(), value));
    return outputs;
}

} // namespace

CoreVaultsBackend::CoreVaultsBackend(QObject* parent) :
    VaultsBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    reader(new AssetWorker(this)),
    fReload(false),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading..."))
{
    reportTimer = new QTimer(this);
    reportTimer->setSingleShot(true);
    connect(reportTimer, SIGNAL(timeout()), this, SLOT(report()));
}

CoreVaultsBackend::~CoreVaultsBackend()
{
    delete worker; // before what they use
    delete reader;
}

CWallet* CoreVaultsBackend::wallet() const
{
    return walletModel ? walletModel->getWallet() : nullptr;
}

void CoreVaultsBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(blocksChanged()));
    blocksChanged();
}

void CoreVaultsBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    pendingDeposit.reset();
    cachedVaults.clear();
    cachedKeys.clear();
    cachedSources.clear();
    if (walletModel) {
        connect(walletModel, SIGNAL(balanceChanged(CAmount,CAmount,CAmount,CAmount,CAmount,CAmount)), this, SLOT(balanceChanged()));
        connect(walletModel, SIGNAL(transactionsChanged()), this, SLOT(balanceChanged()));
        connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SIGNAL(statusChanged()));
    }
    balanceChanged();
}

AssetFeatureStatus CoreVaultsBackend::status() const
{
    if (!walletModel || !passets)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The wallet or the asset database is not available."));

    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;

    if (!AreAssetsV2Deployed())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate token-controlled addresses have not been downloaded yet.") : tr("Token-controlled addresses are not active on this network yet. Don't send anything to one before they are: anybody could take it."));
    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. What is shown may be out of date."));
    return cachedStatus = AssetFeatureStatus();
}

int CoreVaultsBackend::maxTokens() const
{
    return MAX_ASSET_AUTH_NAMES;
}

bool CoreVaultsBackend::knowsHolders() const
{
    return fAssetIndex;
}

bool CoreVaultsBackend::isTokenName(const QString& name) const
{
    return IsAssetAuthName(name.toStdString());
}

bool CoreVaultsBackend::isValidAddress(const QString& address) const
{
    return IsValidDestinationString(address.toStdString());
}

static UniValue TokenParams(int required, const QStringList& names)
{
    UniValue list(UniValue::VARR);
    for (const QString& name : names)
        list.push_back(name.toStdString());
    UniValue params(UniValue::VARR);
    params.push_back(required);
    params.push_back(list);
    return params;
}

bool CoreVaultsBackend::startPreview(int required, const QStringList& names)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, required, names, pwallet]() -> AssetWorker::Result {
        UniValue result;
        QString error, address;
        QStringList warnings;
        if (CoreCall(pwallet, "createassetauthaddress", TokenParams(required, names), result, error)) {
            address = QString::fromStdString(find_value(result, "address").get_str());
            const UniValue& list = find_value(result, "warnings");
            for (size_t i = 0; i < list.size(); i++)
                warnings << QString::fromStdString(list[i].get_str());
        }
        return [this, required, names, address, warnings, error]() { Q_EMIT previewReady(required, names, address, warnings, error); };
    });
}

bool CoreVaultsBackend::startAdd(int required, const QStringList& names, const QString& label)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, required, names, label, pwallet]() -> AssetWorker::Result {
        UniValue result;
        QString error, address;
        UniValue params = TokenParams(required, names);
        params.push_back(label.toStdString());
        if (CoreCall(pwallet, "addassetauthaddress", params, result, error))
            address = QString::fromStdString(find_value(result, "address").get_str());
        return [this, address, error]() {
            balanceChanged();
            Q_EMIT added(address, error);
        };
    });
}

bool CoreVaultsBackend::startDeposit(const VaultDeposit& deposit)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    pendingDeposit.reset();
    return worker->start([this, deposit, pwallet]() -> AssetWorker::Result {
        std::shared_ptr<PendingDeposit> pending = std::make_shared<PendingDeposit>();
        pending->deposit = deposit;
        pending->reservekey.reset(new CReserveKey(pwallet));
        CAmount nFee = 0;
        QString error;
        {
            LOCK2(cs_main, pwallet->cs_wallet);
            const CTxDestination dest = DecodeDestination(deposit.vault.toStdString());
            if (!AreAssetsV2Deployed() || !boost::get<CAssetAuthID>(&dest)) {
                error = tr("This is not the address of a token-controlled address.");
            } else if (deposit.asset.isEmpty()) {
                int nChangePos = -1;
                std::string strError;
                const std::vector<CRecipient> vecSend{{GetScriptForDestination(dest), deposit.amount, false}};
                if (!pwallet->CreateTransaction(vecSend, pending->transaction, *pending->reservekey, nFee, nChangePos, strError, CCoinControl()))
                    error = QString::fromStdString(strError);
            } else {
                CCoinControl coinControl;
                std::pair<int, std::string> coreError;
                const std::vector<std::pair<CAssetTransfer, std::string> > vTransfers{std::make_pair(CAssetTransfer(deposit.asset.toStdString(), deposit.amount), deposit.vault.toStdString())};
                if (!CreateTransferAssetTransaction(pwallet, coinControl, vTransfers, "", coreError, pending->transaction, *pending->reservekey, nFee))
                    error = QString::fromStdString(coreError.second);
            }
        }
        return [this, pending, deposit, nFee, error]() {
            if (error.isEmpty())
                pendingDeposit = pending;
            Q_EMIT depositReady(deposit, nFee, error);
        };
    });
}

bool CoreVaultsBackend::startSendDeposit()
{
    CWallet* pwallet = wallet();
    if (!pwallet || !pendingDeposit)
        return false;

    std::shared_ptr<PendingDeposit> pending = pendingDeposit;
    pendingDeposit.reset();
    return worker->start([this, pending, pwallet]() -> AssetWorker::Result {
        QString error, txid;
        CValidationState state;
        if (pwallet->CommitTransaction(pending->transaction, *pending->reservekey, g_connman.get(), state))
            txid = QString::fromStdString(pending->transaction.GetHash().GetHex());
        else
            error = QString::fromStdString(state.GetRejectReason());
        const VaultDeposit deposit = pending->deposit;
        return [this, deposit, txid, error]() {
            balanceChanged();
            Q_EMIT depositSent(deposit, txid, error);
        };
    });
}

bool CoreVaultsBackend::startSpend(const VaultSpend& spend)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, spend, pwallet]() -> AssetWorker::Result {
        UniValue options(UniValue::VOBJ);
        options.push_back(Pair("fee_from", spend.fFeeFromWallet ? "wallet" : "address"));
        options.push_back(Pair("broadcast", false));
        UniValue params(UniValue::VARR);
        params.push_back(spend.vault.toStdString());
        params.push_back(SpendOutputs(spend));
        params.push_back("");
        params.push_back("");
        params.push_back(options);
        UniValue result;
        QString error;
        VaultTransaction transaction;
        if (CoreCall(pwallet, "spendassetauth", params, result, error)) {
            Proposal proposal;
            if (ReadProposal(QString::fromStdString(find_value(result, "hex").get_str()), proposal, error))
                transaction = Describe(pwallet, proposal);
        }
        return [this, spend, transaction, error]() { Q_EMIT spendReady(spend, transaction, error); };
    });
}

bool CoreVaultsBackend::startProposal(const VaultSpend& spend)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, spend, pwallet]() -> AssetWorker::Result {
        QString error;
        VaultTransaction transaction;
        UniValue roots(UniValue::VOBJ);
        for (auto it = spend.roots.constBegin(); it != spend.roots.constEnd(); ++it) {
            COutPoint outpoint;
            if (!ParseOutpoint(it.value(), outpoint)) {
                error = tr("%1 is not the place of a token (transaction:number).").arg(it.value());
                break;
            }
            UniValue place(UniValue::VOBJ);
            place.push_back(Pair("txid", outpoint.hash.GetHex()));
            place.push_back(Pair("vout", (int)outpoint.n));
            roots.push_back(Pair(it.key().toStdString(), place));
        }
        if (error.isEmpty()) {
            UniValue options(UniValue::VOBJ);
            options.push_back(Pair("fee_from", spend.fFeeFromWallet ? "wallet" : "address"));
            options.push_back(Pair("roots", roots));
            UniValue params(UniValue::VARR);
            params.push_back(spend.vault.toStdString());
            params.push_back(SpendOutputs(spend));
            params.push_back(options);
            UniValue result;
            if (CoreCall(pwallet, "createassetauthtx", params, result, error) && spend.fPsbt) {
                // The same transaction as a partially signed one, with the previous outputs and the preimages
                UniValue convert(UniValue::VARR), update(UniValue::VARR), process(UniValue::VARR), psbt;
                convert.push_back(find_value(result, "hex"));
                convert.push_back(UniValue(true));
                if (CoreCall(pwallet, "converttopsbt", convert, psbt, error)) {
                    update.push_back(psbt);
                    if (CoreCall(pwallet, "utxoupdatepsbt", update, psbt, error)) {
                        process.push_back(psbt);
                        process.push_back(UniValue(false));
                        process.push_back("ALL");
                        process.push_back(UniValue(true));
                        process.push_back(UniValue(false));
                        UniValue processed;
                        Proposal proposal;
                        if (CoreCall(pwallet, "walletprocesspsbt", process, processed, error) &&
                            ReadProposal(QString::fromStdString(find_value(processed, "psbt").get_str()), proposal, error))
                            transaction = Describe(pwallet, proposal);
                    }
                }
            } else if (error.isEmpty()) {
                UniValue text(UniValue::VOBJ);
                text.push_back(Pair("hex", find_value(result, "hex")));
                text.push_back(Pair("prevtxs", find_value(result, "prevtxs")));
                Proposal proposal;
                if (ReadProposal(QString::fromStdString(text.write()), proposal, error))
                    transaction = Describe(pwallet, proposal);
            }
        }
        return [this, spend, transaction, error]() { Q_EMIT proposalReady(spend, transaction, error); };
    });
}

bool CoreVaultsBackend::startFindTokens(const QStringList& names)
{
    return worker->start([this, names]() -> AssetWorker::Result {
        QMap<QString, QString> places;
        QString error;
        std::unique_ptr<CCoinsViewCursor> cursor;
        {
            LOCK(cs_main);
            FlushStateToDisk();
            cursor.reset(pcoinsdbview ? pcoinsdbview->Cursor() : nullptr);
        }
        if (!cursor)
            error = tr("The unspent outputs can't be read.");
        for (; cursor && cursor->Valid() && places.size() < names.size(); cursor->Next()) {
            if (ShutdownRequested()) {
                error = tr("The wallet is being closed.");
                break;
            }
            COutPoint outpoint;
            Coin coin;
            if (!cursor->GetKey(outpoint) || !cursor->GetValue(coin))
                break;
            std::string name;
            CAmount nAmount = 0;
            if (!coin.out.scriptPubKey.IsAnyAssetScript() || coin.out.scriptPubKey.IsAssetAuthScript() || !GetAssetInfoFromScript(coin.out.scriptPubKey, name, nAmount))
                continue;
            const QString text = QString::fromStdString(name);
            if (names.contains(text) && nAmount == OWNER_ASSET_AMOUNT)
                places[text] = OutpointText(outpoint);
        }
        return [this, places, error]() { Q_EMIT tokensFound(places, error); };
    });
}

bool CoreVaultsBackend::startReview(const QString& text)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, text, pwallet]() -> AssetWorker::Result {
        Proposal proposal;
        QString error;
        VaultTransaction transaction;
        if (ReadProposal(text, proposal, error))
            transaction = Describe(pwallet, proposal);
        return [this, transaction, error]() { Q_EMIT reviewReady(transaction, error); };
    });
}

bool CoreVaultsBackend::startSign(const VaultTransaction& given)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, given, pwallet]() -> AssetWorker::Result {
        Proposal proposal;
        QString error;
        VaultTransaction transaction;
        if (ReadProposal(given.text, proposal, error) && !proposal.psbt.empty()) {
            // The page showed what the tokens authorise, and the user agreed to it
            UniValue params(UniValue::VARR), result;
            params.push_back(proposal.psbt);
            params.push_back(UniValue(true));
            params.push_back("ALL");
            params.push_back(UniValue(true));
            params.push_back(UniValue(false));
            params.push_back(UniValue(true));
            Proposal next;
            if (CoreCall(pwallet, "walletprocesspsbt", params, result, error) &&
                ReadProposal(QString::fromStdString(find_value(result, "psbt").get_str()), next, error))
                transaction = Describe(pwallet, next);
        } else if (error.isEmpty()) {
            // The page showed what the tokens authorise, and the user agreed to it
            UniValue params(UniValue::VARR);
            params.push_back(given.hex.toStdString());
            params.push_back(proposal.prevtxs);
            params.push_back(NullUniValue);
            params.push_back("ALL");
            params.push_back(UniValue(true));
            UniValue result;
            if (CoreCall(pwallet, "signrawtransaction", params, result, error)) {
                UniValue text(UniValue::VOBJ);
                text.push_back(Pair("hex", find_value(result, "hex")));
                text.push_back(Pair("prevtxs", proposal.prevtxs));
                Proposal next;
                if (ReadProposal(QString::fromStdString(text.write()), next, error))
                    transaction = Describe(pwallet, next);
            }
        }
        return [this, transaction, error]() { Q_EMIT signedReady(transaction, error); };
    });
}

bool CoreVaultsBackend::startCombine(const VaultTransaction& given, const QString& text)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, given, text, pwallet]() -> AssetWorker::Result {
        Proposal proposal, other;
        QString error;
        VaultTransaction transaction;
        if (ReadProposal(given.text, proposal, error) && ReadProposal(text, other, error) && proposal.psbt.empty() != other.psbt.empty()) {
            error = tr("One is a partially signed transaction and the other isn't. Use the same form for both.");
        } else if (error.isEmpty() && !proposal.psbt.empty()) {
            UniValue list(UniValue::VARR), params(UniValue::VARR), result;
            list.push_back(proposal.psbt);
            list.push_back(other.psbt);
            params.push_back(list);
            Proposal next;
            if (CoreCall(pwallet, "combinepsbt", params, result, error) && ReadProposal(QString::fromStdString(result.get_str()), next, error))
                transaction = Describe(pwallet, next);
        } else if (error.isEmpty()) {
            // The same but for the signatures?
            CMutableTransaction a(proposal.mtx), b(other.mtx);
            for (CMutableTransaction* mtx : {&a, &b}) {
                for (CTxIn& in : mtx->vin) {
                    in.scriptSig.clear();
                    in.scriptWitness.SetNull();
                }
            }
            if (a.GetHash() != b.GetHash()) {
                error = tr("This is another transaction. Only signatures of the same one can be added.");
            } else {
                UniValue list(UniValue::VARR);
                list.push_back(given.hex.toStdString());
                list.push_back(EncodeHexTx(CTransaction(other.mtx)));
                UniValue params(UniValue::VARR);
                params.push_back(list);
                UniValue result;
                if (CoreCall(pwallet, "combinerawtransaction", params, result, error)) {
                    Proposal next(proposal);
                    if (DecodeHexTx(next.mtx, result.get_str(), true))
                        transaction = Describe(pwallet, next);
                }
            }
        }
        return [this, transaction, error]() { Q_EMIT signedReady(transaction, error); };
    });
}

bool CoreVaultsBackend::startSend(const VaultTransaction& transaction)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, transaction, pwallet]() -> AssetWorker::Result {
        UniValue params(UniValue::VARR);
        params.push_back(transaction.hex.toStdString());
        UniValue result;
        QString error, txid;
        if (CoreCall(pwallet, "sendrawtransaction", params, result, error))
            txid = QString::fromStdString(result.get_str());
        return [this, txid, error]() {
            balanceChanged();
            Q_EMIT sent(txid, error);
        };
    });
}

bool CoreVaultsBackend::startRescan(int height)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    return worker->start([this, height, pwallet]() -> AssetWorker::Result {
        UniValue params(UniValue::VARR);
        params.push_back(height);
        UniValue result;
        QString error;
        CoreCall(pwallet, "rescanblockchain", params, result, error);
        return [this, error]() {
            balanceChanged();
            Q_EMIT rescanned(error);
        };
    });
}

bool CoreVaultsBackend::isWorking() const
{
    return worker->isWorking();
}

bool CoreVaultsBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreVaultsBackend::unlockWallet()
{
    return UnlockWalletModel(walletModel);
}

QString CoreVaultsBackend::formatCoins(qint64 amount) const
{
    return FormatCoins(walletModel, amount);
}

bool CoreVaultsBackend::toPsbt(const VaultTransaction& transaction, QByteArray& psbt, QString& error) const
{
    if (!transaction.fPsbt) {
        error = tr("This transaction was prepared as text. To pass it on as a file, prepare it as a partially signed transaction.");
        return false;
    }
    psbt = QByteArray::fromBase64(transaction.text.toLatin1());
    if (!psbt.startsWith(QByteArray("psbt\xff", 5))) {
        error = tr("The partially signed transaction can't be read.");
        return false;
    }
    return true;
}

bool CoreVaultsBackend::fromPsbt(const QByteArray& psbt, QString& text, QString& error) const
{
    const QByteArray trimmed = psbt.trimmed();
    if (psbt.startsWith(QByteArray("psbt\xff", 5)))
        text = QString::fromLatin1(psbt.toBase64());
    else if (trimmed.startsWith("cHNidP"))
        text = QString::fromLatin1(trimmed);
    else {
        error = tr("This file is not a partially signed transaction.");
        return false;
    }
    return true;
}

void CoreVaultsBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY);
}

void CoreVaultsBackend::blocksChanged()
{
    // Tokens may have moved elsewhere
    fReload = true;
    startReport();
}

void CoreVaultsBackend::balanceChanged()
{
    fReload = true;
    startReport();
}

void CoreVaultsBackend::report()
{
    const AssetFeatureStatus before = cachedStatus;
    if (status() != before)
        Q_EMIT statusChanged();
    if (!cachedStatus.usable() || !wallet() || !fReload)
        return;
    if (reader->isWorking()) {
        startReport();
        return;
    }

    fReload = false;
    CWallet* pwallet = wallet();
    reader->start([this, pwallet]() -> AssetWorker::Result {
        const Lists lists = ReadLists(pwallet);
        return [this, pwallet, lists]() {
            if (pwallet != wallet())
                return;
            cachedVaults = lists.vaults;
            cachedKeys = lists.keys;
            cachedSources = lists.sources;
            Q_EMIT vaultsChanged();
        };
    });
}
