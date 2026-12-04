// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corevaultassetsbackend.h"

#include "assetamount.h"
#include "assetworker.h"
#include "clientmodel.h"
#include "corecall.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "assets/assetsv2.h"
#include "assets/vault.h"
#include "base58.h"
#include "chainparams.h"
#include "core_io.h"
#include "rpc/server.h"
#include "sync.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QTimer>

#include <set>

static const int REPORT_DELAY_MS = 250;

namespace {

qint64 Sat(const UniValue& v)
{
    if (v.isNull())
        return 0;
    try {
        return AmountFromValue(v);
    } catch (...) {
        // AmountFromValue refuses negative amounts
        const std::string s = v.getValStr();
        if (!s.empty() && s[0] == '-')
            return -AmountFromValue(UniValue(UniValue::VNUM, s.substr(1)));
        return 0;
    }
}

UniValue Coins(qint64 amount)
{
    return ValueFromAmount(amount);
}

struct Lists {
    int height = 0;
    QList<VaultAssetEntry> entries;
    QStringList names;
    QList<VaultAssetSource> sources;
};

Lists ReadLists(CWallet* pwallet)
{
    Lists lists;
    UniValue vaults, mine;
    QString error;
    {
        LOCK(cs_main);
        lists.height = chainActive.Height();
    }
    if (!CoreCall(pwallet, "listvaults", UniValue(UniValue::VARR), vaults, error) || !vaults.isArray())
        return lists;
    UniValue addresses;
    if (CoreCall(pwallet, "listassetauthaddresses", UniValue(UniValue::VARR), addresses, error) && addresses.isArray()) {
        for (size_t i = 0; i < addresses.size(); i++) {
            const UniValue& a = addresses[i];
            VaultAssetSource source;
            source.address = QString::fromStdString(a["address"].get_str());
            source.required = a["nrequired"].get_int();
            for (size_t n = 0; n < a["owner_assets"].size(); n++)
                source.names << QString::fromStdString(a["owner_assets"][n].get_str());
            for (size_t n = 0; n < a["held_by_wallet"].size(); n++)
                source.held << QString::fromStdString(a["held_by_wallet"][n].get_str());
            source.coins = Sat(a["balance"]);
            const UniValue& assets = a["assets"];
            for (const std::string& key : assets.getKeys())
                if (!key.empty() && key[0] == '^')
                    source.units[QString::fromStdString(key)] = Sat(assets[key]);
            lists.sources.append(source);
        }
    }
    UniValue params(UniValue::VARR);
    params.push_back("*");
    std::map<std::string, CAmount> held;
    if (CoreCall(pwallet, "listmyassets", params, mine, error) && mine.isObject())
        for (const std::string& key : mine.getKeys())
            held[key] = Sat(mine[key]);
    std::set<std::string> vaultNames;
    for (size_t i = 0; i < vaults.size(); i++) {
        const UniValue& v = vaults[i];
        VaultAssetEntry e;
        e.name = QString::fromStdString(v["name"].get_str());
        vaultNames.insert(v["name"].get_str());
        e.ownerToken = QString::fromStdString(v["owner_token"].get_str());
        e.units = v["units"].get_int();
        e.total = Sat(v["total"]);
        e.melted = Sat(v["melted"]);
        e.circulating = Sat(v["circulating"]);
        e.fund = Sat(v["fund"]);
        e.reserve = Sat(v["reserve"]);
        e.faceValue = Sat(v["face_value"]);
        const UniValue& f = v["flags"];
        e.fRemintable = f["remintable"].get_bool();
        e.fUnmeltByVote = f["unmelt_by_vote"].get_bool();
        e.fZeroRemintByVote = f["zero_remint_by_vote"].get_bool();
        e.fTermsByVote = f["terms_by_vote"].get_bool();
        e.fMetadataMutable = f["metadata_mutable"].get_bool();
        const UniValue& t = v["terms"];
        e.period = t["period"].get_int();
        e.rate = t["rate"].get_int64();
        e.fixed = Sat(t["fixed"]);
        e.interestAddress = QString::fromStdString(t["interest_address"].get_str());
        e.kind = QString::fromStdString(t["kind"].get_str());
        e.nextChange = Sat(t["next_change"]);
        e.nextBoundary = t["next_boundary"].get_int64();
        e.quorumMin = v["quorum_min"].get_int();
        e.thresholdMin = v["threshold_min"].get_int();
        e.mintHeight = v["mint_height"].get_int();
        e.metadataHash = QString::fromStdString(v["metadata_hash"].get_str());
        e.held = held.count(v["name"].get_str()) ? held[v["name"].get_str()] : 0;
        e.fOwner = held.count(v["owner_token"].get_str()) > 0;
        if (v["pending_txid"].isStr())
            e.pendingTxid = QString::fromStdString(v["pending_txid"].get_str());
        const UniValue& p = v["proposal"];
        e.fProposal = p.isObject();
        if (e.fProposal) {
            e.proposal.txid = QString::fromStdString(p["txid"].get_str());
            e.proposal.state = QString::fromStdString(p["state"].get_str());
            e.proposal.actionHash = QString::fromStdString(p["action_hash"].get_str());
            e.proposal.snapshotHeight = p["snapshot_height"].get_int();
            e.proposal.votingStarts = p["voting_starts"].get_int();
            e.proposal.endHeight = p["end_height"].get_int();
            e.proposal.quorum = p["quorum"].get_int();
            e.proposal.threshold = p["threshold"].get_int();
            e.proposal.yes = Sat(p["yes"]);
            e.proposal.no = Sat(p["no"]);
            e.proposal.abstain = Sat(p["abstain"]);
            e.proposal.eligible = Sat(p["eligible"]);
            e.proposal.fPassed = p["passed"].get_bool();
            e.proposal.fExecuted = p["executed"].get_bool();
            e.proposal.fExecutable = p["executable"].get_bool();
        }
        lists.entries.append(e);
    }
    // Owner tokens of root and sub-assets whose vault doesn't exist yet
    for (const auto& item : held) {
        const std::string& name = item.first;
        if (!IsAssetNameAnOwner(name))
            continue;
        const std::string base = name.substr(0, name.size() - 1);
        AssetType type;
        if (!IsAssetNameValid(base, type) || (type != AssetType::ROOT && type != AssetType::SUB))
            continue;
        const std::string vault = "^" + base;
        if (IsVaultName(vault) && !vaultNames.count(vault))
            lists.names << QString::fromStdString(vault);
    }
    return lists;
}

UniValue ActionObject(const VaultAssetRequest& r)
{
    UniValue a(UniValue::VOBJ);
    a.pushKV("type", r.actionType.toStdString());
    if (r.actionType == "terms") {
        a.pushKV("period", r.period);
        a.pushKV("rate", (int64_t)r.rate);
        if (r.fixed)
            a.pushKV("fixed", Coins(r.fixed));
        if (!r.interestAddress.isEmpty())
            a.pushKV("interest_address", r.interestAddress.toStdString());
    } else {
        a.pushKV("amount", Coins(r.actionAmount));
    }
    return a;
}

//! from_address and the tokens of other holders (roots) of an operation from a token-controlled address
void AddFrom(const VaultAssetRequest& r, UniValue& o)
{
    if (r.from.isEmpty())
        return;
    o.pushKV("from_address", r.from.toStdString());
    if (r.roots.isEmpty())
        return;
    UniValue roots(UniValue::VOBJ);
    for (auto it = r.roots.constBegin(); it != r.roots.constEnd(); ++it) {
        const QStringList parts = it.value().split(':');
        UniValue place(UniValue::VOBJ);
        place.pushKV("txid", parts.value(0).toStdString());
        place.pushKV("vout", parts.value(1).toInt());
        roots.pushKV(it.key().toStdString(), place);
    }
    o.pushKV("roots", roots);
}

bool Refuse(QString& error)
{
    error = QObject::tr("Only melt, top-up and votes can come from a token-controlled address.");
    return false;
}

} // namespace

bool CoreVaultAssetsBackend::RequestToCall(const VaultAssetRequest& r, std::string& method, UniValue& params, QString& error)
{
    params = UniValue(UniValue::VARR);
    const std::string name = r.name.toStdString();
    switch (r.op) {
    case VaultAssetRequest::Issue: {
        method = "issuevault";
        params.push_back(name);
        params.push_back(Coins(r.amount));
        params.push_back(Coins(r.fund));
        UniValue o(UniValue::VOBJ);
        o.pushKV("units", r.units);
        if (r.reserve) o.pushKV("reserve", Coins(r.reserve));
        if (!r.address.isEmpty()) o.pushKV("to_address", r.address.toStdString());
        o.pushKV("remintable", UniValue(r.fRemintable));  // UniValue has no bool pushKV: a bare bool becomes a number
        o.pushKV("unmelt_by_vote", UniValue(r.fUnmeltByVote));  // UniValue has no bool pushKV: a bare bool becomes a number
        o.pushKV("zero_remint_by_vote", UniValue(r.fZeroRemintByVote));  // UniValue has no bool pushKV: a bare bool becomes a number
        o.pushKV("terms_by_vote", UniValue(r.fTermsByVote));  // UniValue has no bool pushKV: a bare bool becomes a number
        o.pushKV("metadata_mutable", UniValue(r.fMetadataMutable));  // UniValue has no bool pushKV: a bare bool becomes a number
        if (!r.ipfsHash.isEmpty()) o.pushKV("ipfs_hash", r.ipfsHash.toStdString());
        o.pushKV("period", r.period);
        o.pushKV("rate", (int64_t)r.rate);
        if (r.fixed) o.pushKV("fixed", r.fixed < 0 ? UniValue(UniValue::VNUM, "-" + ValueFromAmount(-r.fixed).getValStr()) : Coins(r.fixed));
        if (!r.interestAddress.isEmpty()) o.pushKV("interest_address", r.interestAddress.toStdString());
        o.pushKV("quorum_min", r.quorumMin);
        o.pushKV("threshold_min", r.thresholdMin);
        params.push_back(o);
        return true;
    }
    case VaultAssetRequest::Melt:
    case VaultAssetRequest::Unmelt:
    case VaultAssetRequest::Remint: {
        method = r.op == VaultAssetRequest::Melt ? "meltvault" : r.op == VaultAssetRequest::Unmelt ? "unmeltvault" : "remintvault";
        params.push_back(name);
        params.push_back(Coins(r.amount));
        params.push_back(r.address.toStdString());
        UniValue o(UniValue::VOBJ);
        if (r.coins >= 0)
            o.pushKV(r.op == VaultAssetRequest::Melt ? "payout" : "deposit", Coins(r.coins));
        if (r.op == VaultAssetRequest::Melt)
            AddFrom(r, o);
        else if (!r.from.isEmpty())
            return Refuse(error);
        params.push_back(o);
        return true;
    }
    case VaultAssetRequest::TopUp:
    case VaultAssetRequest::Reserve:
    case VaultAssetRequest::Withdraw:
        method = r.op == VaultAssetRequest::TopUp ? "topupvault" : r.op == VaultAssetRequest::Reserve ? "fundvaultreserve" : "withdrawvaultreserve";
        params.push_back(name);
        params.push_back(Coins(r.amount));
        if (r.op == VaultAssetRequest::TopUp && !r.from.isEmpty()) {
            UniValue o(UniValue::VOBJ);
            AddFrom(r, o);
            params.push_back(o);
        } else if (!r.from.isEmpty()) {
            return Refuse(error);
        }
        return true;
    case VaultAssetRequest::Propose: {
        method = "proposevaultaction";
        params.push_back(name);
        params.push_back(ActionObject(r));
        UniValue o(UniValue::VOBJ);
        o.pushKV("snapshot_delay", r.snapshotDelay);
        o.pushKV("duration", r.duration);
        params.push_back(o);
        return true;
    }
    case VaultAssetRequest::Vote:
        method = "votevault";
        params.push_back(r.proposal.toStdString());
        params.push_back(r.choice.toStdString());
        if (!r.from.isEmpty()) {
            UniValue o(UniValue::VOBJ);
            AddFrom(r, o);
            params.push_back(o);
        }
        return true;
    case VaultAssetRequest::Execute: {
        method = "executevaultaction";
        params.push_back(name);
        params.push_back(ActionObject(r));
        UniValue o(UniValue::VOBJ);
        if (r.coins >= 0)
            o.pushKV("deposit", Coins(r.coins));
        if (!r.address.isEmpty())
            o.pushKV("to_address", r.address.toStdString());
        params.push_back(o);
        return true;
    }
    }
    error = QObject::tr("Unknown operation");
    return false;
}

QString CoreVaultAssetsBackend::reasonText(const QString& reason)
{
    static const std::map<QString, QString> texts = {
        {"bad-vault-payout", tr("The payout is more than the face value of the units.")},
        {"bad-vault-deposit", tr("The payment is less than the face value of the units.")},
        {"bad-vault-owner-token", tr("This needs the owner token of the asset.")},
        {"bad-vault-vote-required", tr("This vault unmelts only by a holder vote.")},
        {"bad-vault-reserve-locked", tr("While interest is paid, the reserve can only be withdrawn by a holder vote.")},
        {"bad-vault-empty", tr("No units circulate, so nothing can be added to the fund.")},
        {"bad-vault-flag", tr("Rights can only be made stricter.")},
        {"bad-vault-not-remintable", tr("This vault can't be reminted.")},
        {"bad-vault-execute", tr("The vote hasn't passed, isn't over, was carried out already or has expired.")},
        {"bad-vault-exists", tr("The vault exists already.")},
        {"bad-vault-amount", tr("The amount is out of range or doesn't fit the decimals.")},
        {"vault-op-already-in-mempool", tr("Another operation of this vault waits for a block. Try again after it.")},
    };
    for (const auto& item : texts)
        if (reason.contains(item.first))
            return item.second + " (" + item.first + ")";
    return reason;
}

CoreVaultAssetsBackend::CoreVaultAssetsBackend(QObject* parent) :
    VaultAssetsBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    reader(new AssetWorker(this)),
    fReload(false),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading...")),
    nCachedHeight(0)
{
    reportTimer = new QTimer(this);
    reportTimer->setSingleShot(true);
    connect(reportTimer, SIGNAL(timeout()), this, SLOT(report()));
}

CoreVaultAssetsBackend::~CoreVaultAssetsBackend()
{
    delete worker;
    delete reader;
}

CWallet* CoreVaultAssetsBackend::wallet() const
{
    return walletModel ? walletModel->getWallet() : nullptr;
}

void CoreVaultAssetsBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(changed()));
    changed();
}

void CoreVaultAssetsBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    cachedEntries.clear();
    cachedNames.clear();
    if (walletModel) {
        connect(walletModel, SIGNAL(transactionsChanged()), this, SLOT(changed()));
        connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SIGNAL(statusChanged()));
    }
    changed();
}

AssetFeatureStatus CoreVaultAssetsBackend::status() const
{
    if (!walletModel || !passets)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The wallet or the asset database is not available."));
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;
    if (!IsVaultAssetsActiveAfter(chainActive.Tip()))
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate vault assets have not been downloaded yet.") : tr("Vault assets are not active on this network yet."));
    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. What is shown may be out of date."));
    return cachedStatus = AssetFeatureStatus();
}

bool CoreVaultAssetsBackend::schedule(const QString& name, int periods, QList<VaultAssetPeriod>& rows, QString& error) const
{
    UniValue params(UniValue::VARR), result;
    params.push_back(name.toStdString());
    params.push_back(periods);
    if (!CoreCall(wallet(), "getvaultschedule", params, result, error))
        return false;
    const UniValue& list = result["periods"];
    for (size_t i = 0; i < list.size(); i++) {
        VaultAssetPeriod p;
        p.period = list[i]["period"].get_int64();
        p.height = list[i]["height"].get_int64();
        p.change = Sat(list[i]["change"]);
        p.fund = Sat(list[i]["fund"]);
        p.reserve = Sat(list[i]["reserve"]);
        p.faceValue = Sat(list[i]["face_value"]);
        rows.append(p);
    }
    return true;
}

bool CoreVaultAssetsBackend::checkHash(const QString& hash) const
{
    return !DecodeAssetHashText(hash.toStdString()).empty();
}

bool CoreVaultAssetsBackend::checkAddress(const QString& address) const
{
    return IsValidDestination(DecodeDestination(address.toStdString()));
}

QString CoreVaultAssetsBackend::actionHash(const VaultAssetRequest& request, QString& error) const
{
    UniValue params(UniValue::VARR), result;
    params.push_back(request.name.toStdString());
    params.push_back(ActionObject(request));
    if (!CoreCall(wallet(), "vaultactionhash", params, result, error))
        return QString();
    return QString::fromStdString(result.get_str());
}

bool CoreVaultAssetsBackend::startSend(const VaultAssetRequest& request)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;
    return worker->start([this, request, pwallet]() -> AssetWorker::Result {
        std::string method;
        UniValue params, result;
        QString error, txid, detail, psbt;
        QStringList tokens;
        if (RequestToCall(request, method, params, error) && CoreCall(pwallet, method, params, result, error)) {
            if (result.isObject() && !find_value(result, "psbt").isNull() && find_value(result, "txid").isNull()) {
                // From a token-controlled address, and other holders still sign
                psbt = QString::fromStdString(find_value(result, "psbt").get_str());
                const UniValue& required = find_value(result, "required_tokens");
                for (size_t i = 0; i < required.size(); i++)
                    tokens << QString::fromStdString(required[i].get_str());
                if (!find_value(result, "payout").isNull())
                    detail = tr("payout %1").arg(QString::fromStdString(find_value(result, "payout").getValStr()));
            } else if (result.isStr()) {
                txid = QString::fromStdString(result.get_str());
            } else {
                txid = QString::fromStdString(find_value(result, "txid").get_str());
                if (!find_value(result, "payout").isNull())
                    detail = tr("payout %1").arg(QString::fromStdString(find_value(result, "payout").getValStr()));
                if (!find_value(result, "deposit").isNull())
                    detail = tr("paid in %1").arg(QString::fromStdString(find_value(result, "deposit").getValStr()));
            }
        } else {
            error = reasonText(error);
        }
        return [this, request, txid, detail, error, psbt, tokens]() {
            changed();
            if (!psbt.isEmpty())
                Q_EMIT signaturesNeeded(request, psbt, tokens, detail);
            else
                Q_EMIT sent(request, txid, detail, error);
        };
    });
}

bool CoreVaultAssetsBackend::isWorking() const
{
    return worker->isWorking();
}

bool CoreVaultAssetsBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreVaultAssetsBackend::unlockWallet()
{
    return UnlockWalletModel(walletModel);
}

QString CoreVaultAssetsBackend::formatCoins(qint64 amount) const
{
    return FormatCoins(walletModel, amount);
}

QString CoreVaultAssetsBackend::formatUnits(qint64 amount, int units) const
{
    return AssetAmount::format(amount, units, true);
}

void CoreVaultAssetsBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY_MS);
}

void CoreVaultAssetsBackend::changed()
{
    fReload = true;
    startReport();
}

void CoreVaultAssetsBackend::report()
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
            nCachedHeight = lists.height;
            cachedEntries = lists.entries;
            cachedNames = lists.names;
            cachedSources = lists.sources;
            Q_EMIT vaultsChanged();
        };
    });
}
