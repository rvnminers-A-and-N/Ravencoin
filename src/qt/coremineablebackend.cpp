// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "coremineablebackend.h"

#include "assetworker.h"
#include "clientmodel.h"
#include "corecall.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "assets/mineable.h"
#include "base58.h"
#include "chainparams.h"
#include "net.h"
#include "script/standard.h"
#include "sync.h"
#include "txmempool.h"
#include "util.h"
#include "validation.h"
#include "wallet/coincontrol.h"
#include "wallet/wallet.h"

#include <QDateTime>
#include <QTimer>

#include <set>

static const int REPORT_DELAY = 250; // milliseconds

/** A registration that was prepared; its key goes back to the wallet if it isn't sent */
struct CoreMineableBackend::Pending
{
    MineableTerms terms;
    CWalletTx transaction;
    std::unique_ptr<CReserveKey> reservekey;
};

namespace {

CMineableAsset TermsToCore(const MineableTerms& terms)
{
    CMineableAsset asset;
    asset.strName = terms.name.toStdString();
    asset.nTotal = terms.total;
    asset.nPerBlock = terms.perPayout;
    asset.nInterval = terms.interval;
    asset.nUnits = terms.units;
    asset.nFundAmount = terms.fundAmount;
    if (!terms.hash.isEmpty())
        asset.strHash = DecodeAssetData(terms.hash.toStdString());
    return asset;
}

MineableTerms TermsFromCore(const CMineableAsset& asset)
{
    MineableTerms terms;
    terms.name = QString::fromStdString(asset.strName);
    terms.total = asset.nTotal;
    terms.perPayout = asset.nPerBlock;
    terms.interval = asset.nInterval;
    terms.units = asset.nUnits;
    terms.fundAmount = asset.nFundAmount;
    if (!asset.strHash.empty())
        terms.hash = QString::fromStdString(EncodeAssetData(asset.strHash));
    return terms;
}

/** Owner tokens that keys of this wallet hold. Locks must be held. */
std::set<std::string> HeldOwnerTokens(CWallet* pwallet)
{
    std::set<std::string> setTokens;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
    for (const auto& item : mapAssetCoins) {
        if (IsAssetNameAnOwner(item.first) && !item.second.empty())
            setTokens.insert(item.first);
    }
    return setTokens;
}

struct Lists
{
    int height = 0;
    QList<MineableEntry> entries;
    QList<MineableClaim> claims;
    QStringList names;
};

Lists ReadLists(CWallet* pwallet)
{
    Lists lists;
    LOCK2(cs_main, pwallet->cs_wallet);
    lists.height = chainActive.Height();
    if (!AreAssetsV2Deployed())
        return lists;

    const std::set<std::string> setTokens = HeldOwnerTokens(pwallet);
    for (const auto& item : mineableRegistry.mapSchedules) {
        const CMineableSchedule& schedule = item.second;
        MineableEntry entry;
        entry.terms = TermsFromCore(schedule.asset);
        const std::string token = MineableFundToken(schedule.asset.strName);
        entry.fundToken = QString::fromStdString(token);
        CTxDestination dest;
        if (ExtractDestination(schedule.fundScript, dest))
            entry.fundAddress = QString::fromStdString(EncodeDestination(dest));
        entry.fTokenHere = setTokens.count(token);
        entry.startHeight = schedule.nStartHeight;
        entry.lastHeight = schedule.LastHeight();
        entry.nextHeight = schedule.NextHeight(lists.height);
        entry.payouts = schedule.asset.Payouts();
        entry.matured = schedule.MaturedPayouts(lists.height);
        entry.claimed = schedule.nClaimed;
        // What the next block can do
        entry.backlog = schedule.Backlog(lists.height + 1);
        entry.claimable = schedule.ClaimablePayouts(lists.height + 1);
        entry.fComplete = schedule.IsComplete();
        lists.entries.append(entry);
    }

    for (const std::string& token : setTokens) {
        const std::string name = "&" + token.substr(0, token.size() - 1);
        AssetType type = AssetType::INVALID;
        std::string strError;
        CMineableSchedule schedule;
        if (!IsAssetNameValid(name, type, strError) || mineableRegistry.Get(name, schedule))
            continue;
        bool fAll = true;
        for (const std::string& needed : MineableRequiredTokens(name))
            fAll = fAll && setTokens.count(needed);
        if (fAll)
            lists.names.append(QString::fromStdString(name));
    }

    for (const auto& item : pwallet->mapWallet) {
        const CWalletTx& wtx = item.second;
        if (!wtx.IsCoinBase() || !wtx.IsInMainChain())
            continue;
        const auto block = mapBlockIndex.find(wtx.hashBlock);
        // What each asset of this block paid, output by output: to the miner, and the share of the owner if there is one
        std::map<std::string, std::vector<std::pair<CAmount, CScript> > > mapOutputs;
        for (const CTxOut& out : wtx.tx->vout) {
            std::string name;
            CAmount nAmount = 0;
            if (out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(out.scriptPubKey, name, nAmount) && !name.empty() && name[0] == '&')
                mapOutputs[name].emplace_back(nAmount, out.scriptPubKey);
        }
        for (const auto& outputs : mapOutputs) {
            CMineableSchedule schedule;
            if (!mineableRegistry.Get(outputs.first, schedule))
                continue;
            const CMineableAsset& asset = schedule.asset;
            CAmount nAll = 0;
            for (const auto& output : outputs.second)
                nAll += output.first;
            const int64_t nPayouts = nAll / asset.nPerBlock;
            const bool fSameAmounts = asset.nFundAmount * 2 == asset.nPerBlock;

            MineableClaim claim;
            for (const auto& output : outputs.second) {
                if (!(pwallet->IsMine(CTxOut(0, output.second)) & ISMINE_SPENDABLE))
                    continue;
                // Told apart by the amounts; if they are the same, by where the owner token is now
                const bool fFund = asset.nFundAmount > 0 && output.first == nPayouts * asset.nFundAmount &&
                                   (!fSameAmounts || (claim.funded == 0 && (claim.mined > 0 || MineableDestination(output.second) == schedule.fundScript)));
                (fFund ? claim.funded : claim.mined) += output.first;
            }
            if (claim.mined + claim.funded == 0)
                continue;
            claim.name = QString::fromStdString(outputs.first);
            claim.txid = QString::fromStdString(item.first.GetHex());
            claim.time = wtx.GetTxTime();
            claim.height = block != mapBlockIndex.end() ? block->second->nHeight : 0;
            claim.payouts = nPayouts;
            claim.units = asset.nUnits;
            claim.blocksToMaturity = wtx.GetBlocksToMaturity();
            lists.claims.append(claim);
        }
    }
    return lists;
}

} // namespace

CoreMineableBackend::CoreMineableBackend(QObject* parent) :
    MineableBackend(parent),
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

CoreMineableBackend::~CoreMineableBackend()
{
    delete worker; // before what they use
    delete reader;
}

CWallet* CoreMineableBackend::wallet() const
{
    return walletModel ? walletModel->getWallet() : nullptr;
}

void CoreMineableBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(changed()));
    changed();
}

void CoreMineableBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    pending.reset();
    cachedEntries.clear();
    cachedClaims.clear();
    cachedNames.clear();
    if (walletModel) {
        connect(walletModel, SIGNAL(transactionsChanged()), this, SLOT(changed()));
        connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SIGNAL(statusChanged()));
    }
    changed();
}

AssetFeatureStatus CoreMineableBackend::status() const
{
    if (!walletModel || !passets)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The wallet or the asset database is not available."));

    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;

    if (!AreAssetsV2Deployed())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate mineable assets have not been downloaded yet.") : tr("Mineable assets are not active on this network yet."));
    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. What is shown may be out of date."));
    return cachedStatus = AssetFeatureStatus();
}

int CoreMineableBackend::claimLimit() const
{
    return MINEABLE_MAX_PAYOUTS_PER_CLAIM;
}

int CoreMineableBackend::assetLimit() const
{
    return MINEABLE_MAX_CLAIMS_PER_BLOCK;
}

int CoreMineableBackend::minInterval() const
{
    return MINEABLE_MIN_INTERVAL;
}

int CoreMineableBackend::maxInterval() const
{
    return MINEABLE_MAX_INTERVAL;
}

bool CoreMineableBackend::checkHash(const QString& hash) const
{
    std::string strError;
    const std::string data = DecodeAssetData(hash.toStdString());
    return !data.empty() && CheckEncoded(data, strError);
}

QStringList CoreMineableBackend::requiredTokens(const QString& name) const
{
    QStringList list;
    for (const std::string& token : MineableRequiredTokens(name.toStdString()))
        list.append(QString::fromStdString(token));
    return list;
}

bool CoreMineableBackend::testRun(const MineableTerms& terms, MineableTestRun& result, QString& error) const
{
    const CMineableAsset asset = TermsToCore(terms);
    std::string strError;
    if (!asset.IsValid(strError)) {
        error = reasonText(QString::fromStdString(strError));
        return false;
    }
    result.cost = asset.RegistrationCost();
    result.payouts = asset.Payouts();
    result.blocks = result.payouts * asset.nInterval;
    result.seconds = result.blocks * GetParams().GetConsensus().nPowTargetSpacing;
    result.toFund = result.payouts * asset.nFundAmount;
    result.toMiners = asset.nTotal - result.toFund;
    return true;
}

QString CoreMineableBackend::reasonText(const QString& reason)
{
    if (reason == "bad-mineable-name")
        return tr("This is not a name of a mineable asset: & and the name of an asset.");
    if (reason == "bad-mineable-units")
        return tr("An asset has 0 to 8 decimals.");
    if (reason == "bad-mineable-amounts")
        return tr("The total is at least 1 and at most 21 billion, and a payout is not more than the total.");
    if (reason == "bad-mineable-total-not-multiple-of-per-block")
        return tr("The total has to be a multiple of the payout.");
    if (reason == "bad-mineable-amount-units")
        return tr("The amounts have more decimals than the asset.");
    if (reason == "bad-mineable-fund-amount")
        return tr("The share of the owner has to be less than the payout.");
    if (reason == "bad-mineable-interval")
        return tr("A payout can come every 1 to %1 blocks.").arg(MINEABLE_MAX_INTERVAL);
    if (reason == "bad-mineable-hash")
        return tr("This is not an IPFS hash or transaction ID.");
    if (reason == "bad-mineable-already-exists")
        return tr("It was registered already. A name can only be registered once.");
    return reason;
}

bool CoreMineableBackend::startPrepare(const MineableTerms& terms)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;

    pending.reset();
    return worker->start([this, terms, pwallet]() -> AssetWorker::Result {
        std::shared_ptr<Pending> next = std::make_shared<Pending>();
        next->terms = terms;
        next->reservekey.reset(new CReserveKey(pwallet));
        CAmount nFee = 0;
        QString error;
        {
            LOCK2(cs_main, pwallet->cs_wallet);
            std::pair<int, std::string> coreError;
            if (!AreAssetsV2Deployed())
                error = tr("Mineable assets are not active on this network yet.");
            else if (!CreateMineableTransaction(pwallet, CCoinControl(), TermsToCore(terms), coreError, next->transaction, *next->reservekey, nFee))
                error = reasonText(QString::fromStdString(coreError.second));
        }
        return [this, next, terms, nFee, error]() {
            if (error.isEmpty())
                pending = next;
            Q_EMIT prepared(terms, nFee, error);
        };
    });
}

bool CoreMineableBackend::startRegister()
{
    CWallet* pwallet = wallet();
    if (!pwallet || !pending)
        return false;

    std::shared_ptr<Pending> current = pending;
    pending.reset();
    return worker->start([this, current, pwallet]() -> AssetWorker::Result {
        QString error, txid;
        std::string strTxid;
        std::pair<int, std::string> coreError;
        if (SendAssetTransaction(pwallet, current->transaction, *current->reservekey, coreError, strTxid))
            txid = QString::fromStdString(strTxid);
        else
            error = reasonText(QString::fromStdString(coreError.second));
        const MineableTerms terms = current->terms;
        return [this, terms, txid, error]() {
            changed();
            Q_EMIT registered(terms, txid, error);
        };
    });
}

bool CoreMineableBackend::isWorking() const
{
    return worker->isWorking();
}

bool CoreMineableBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreMineableBackend::unlockWallet()
{
    return UnlockWalletModel(walletModel);
}

QString CoreMineableBackend::formatCoins(qint64 amount) const
{
    return FormatCoins(walletModel, amount);
}

void CoreMineableBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY);
}

void CoreMineableBackend::changed()
{
    fReload = true;
    startReport();
}

void CoreMineableBackend::report()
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
            cachedClaims = lists.claims;
            cachedNames = lists.names;
            Q_EMIT mineableChanged();
        };
    });
}
