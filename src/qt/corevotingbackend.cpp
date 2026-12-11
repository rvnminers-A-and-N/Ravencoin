// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corevotingbackend.h"

#include "clientmodel.h"
#include "optionsmodel.h"
#include "ravenunits.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "chain.h"
#include "chainparams.h"
#include "versionbits.h"
#include "rpc/voting.h"
#include "rpc/server.h"
#include "rpc/protocol.h"
#include "core_io.h"
#include "init.h"
#include "sync.h"
#include "util.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/voting.h"
#include "wallet/wallet.h"

#include <univalue.h>

#include <QCoreApplication>
#include <QSettings>
#include <QTimer>

#include <algorithm>

static const int UPDATE_DELAY = 250;            // milliseconds
static const int SEARCH_CHUNK = 500;            // blocks
static const int MAX_STORED_PROPOSALS = 500;
static const int MAX_UPDATE_BLOCKS = 7 * 1440;  // more than that are only read if the user wants it

namespace {

VoteProposal ProposalFromCore(const voting::ProposalRecord& record)
{
    VoteProposal entry;
    entry.txid = QString::fromStdString(record.txid.GetHex());
    entry.height = record.nHeight;
    entry.blockHash = QString::fromStdString(record.hashBlock.GetHex());
    entry.fOfficial = record.fOfficial;
    entry.asset = QString::fromStdString(record.proposal.strAsset);
    entry.options = record.proposal.nOptions;
    entry.fApproval = record.proposal.fApproval;
    entry.fSigned = record.proposal.fSignedBallots;
    entry.snapshotHeight = record.proposal.nSnapshotHeight;
    entry.firstHeight = record.GetFirstHeight();
    entry.endHeight = record.proposal.nEndHeight;
    entry.finalHeight = entry.endHeight + voting::VOTE_MATURITY;
    entry.quorum = record.proposal.nQuorum;
    entry.threshold = record.proposal.nThreshold;
    entry.documentHash = QString::fromStdString(HexStr(record.proposal.vchDocHash));
    std::string strError;
    if (!record.IsInWindow(strError))
        entry.error = QString::fromStdString(strError);
    return entry;
}

VoteCount CountFromCore(const voting::Count& count)
{
    VoteCount entry;
    entry.proposal = QString::fromStdString(count.record.txid.GetHex());
    entry.fFinal = count.fFinal;
    entry.countedThrough = std::min(count.nTip, (int)count.record.proposal.nEndHeight);
    entry.tipHash = QString::fromStdString(count.hashTip.GetHex());
    entry.snapshotBlock = QString::fromStdString(count.snapshot->hashBlock.GetHex());
    entry.total = count.snapshot->nTotal;
    entry.eligible = count.snapshot->nEligible;
    entry.frozen = count.snapshot->nFrozen;
    for (size_t i = 0; i < count.tally.vOptions.size(); i++) {
        entry.options.append(count.tally.vOptions[i]);
        entry.passed.append(count.tally.vPassed[i]);
    }
    entry.abstained = count.tally.nAbstain;
    entry.cast = count.tally.nCast;
    entry.voters = count.tally.nVotes;
    entry.fQuorum = count.tally.fQuorum;
    entry.winner = count.tally.nWinner;
    entry.fPassed = count.tally.fPassed;
    entry.tallyHash = QString::fromStdString(HexStr(voting::GetTallyHash(count.strText)));
    entry.text = QString::fromStdString(count.strText);
    for (const voting::CountedVote& vote : count.tally.vVotes) {
        CountedBallot ballot;
        if (vote.holder.type != voting::Holder::OTHER)
            ballot.address = QString::fromStdString(vote.holder.ToString());
        ballot.choice = vote.nChoice;
        ballot.weight = vote.nWeight;
        ballot.id = QString::fromStdString(vote.strId);
        ballot.height = vote.nHeight;
        ballot.status = QString::fromStdString(vote.strStatus);
        entry.ballots.append(ballot);
    }
    return entry;
}

class PendingBallots : public PendingVote
{
public:
    explicit PendingBallots(CWallet* pwallet) : plan(pwallet) {}
    voting::BallotPlan plan;
};

class PendingProposal : public PendingVote
{
public:
    explicit PendingProposal(CWallet* pwallet) : transaction(pwallet) {}
    voting::VoteTransaction transaction;
    voting::ProposalRecord record;
};

} // namespace

CoreVotingBackend::CoreVotingBackend(QObject* parent) :
    VotingBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading...")),
    nTip(0),
    nLowestBlock(0),
    fWalletChanged(false),
    nSearchedFrom(-1),
    nSearchedTo(-1),
    work(NoWork),
    fCancel(false)
{
    updateTimer = new QTimer(this);
    updateTimer->setSingleShot(true);
    connect(updateTimer, SIGNAL(timeout()), this, SLOT(update()));
    // Nothing more to read once the application quits: the wallets and the chain go away
    if (QCoreApplication::instance())
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, updateTimer, &QTimer::stop);
}

CoreVotingBackend::~CoreVotingBackend()
{
    stopWork();
}

void CoreVotingBackend::stopWork()
{
    queued = nullptr;
    fCancel = true;
    if (workThread.joinable())
        workThread.join();
}

void CoreVotingBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (!clientModel) {
        // The node is going down
        updateTimer->stop();
        stopWork();
        return;
    }
    connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(chainChanged()));
    loadSettings();
    chainChanged();
}

void CoreVotingBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    cachedAssets.clear();
    cachedOwned.clear();
    weightsSnapshot.reset();
    if (!walletModel) {
        updateTimer->stop();
        stopWork();
        return;
    }
    // The wallet unloads, or the application shuts down: no timer may read it after this
    connect(walletModel, &QObject::destroyed, this, [this]() {
        updateTimer->stop();
        cachedAssets.clear();
        cachedOwned.clear();
        weightsSnapshot.reset();
        stopWork();
    });
    connect(walletModel, SIGNAL(balanceChanged(CAmount,CAmount,CAmount,CAmount,CAmount,CAmount)), this, SLOT(walletHasChanged()));
    connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SIGNAL(statusChanged()));
    walletHasChanged();
}

//
// The chain and the wallet
//

AssetFeatureStatus CoreVotingBackend::status() const
{
    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;

    if (!AreAssetsDeployed()) {
        if (IsInitialBlockDownload())
            return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, tr("The blocks that activate assets have not been downloaded yet. Voting can be used when the synchronization has passed them."));
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, tr("Assets are not active on this chain yet, so there is nothing to vote with."));
    }

    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. Proposals and ballots are missing until it has finished, and every count is incomplete."));

    if (fHavePruned)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Ready, tr("This node is pruned: it has deleted the blocks before block %1. Proposals in them can't be found here, and votes with an earlier snapshot can't be counted or voted on. A node with all blocks can do it.").arg(nLowestBlock));

    return cachedStatus = AssetFeatureStatus();
}

QString CoreVotingBackend::pruneText(const std::string& strError) const
{
    if (strError.find("(pruned") == std::string::npos)
        return QString::fromStdString(strError);
    return tr("This node is pruned and no longer has a block that is needed. A node with all blocks can do it. (%1)").arg(QString::fromStdString(strError));
}

bool CoreVotingBackend::isActiveBlock(const QString& hash) const
{
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return true; // the page asks again with the next block
    auto it = mapBlockIndex.find(uint256S(hash.toStdString()));
    return it != mapBlockIndex.end() && chainActive.Contains(it->second);
}

void CoreVotingBackend::readChain()
{
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain || !chainActive.Tip()) {
        updateTimer->start(UPDATE_DELAY);
        return;
    }
    nTip = chainActive.Height();
    if (fHavePruned) {
        // Only the newest blocks are there, without a gap
        int nLowest = nTip;
        while (nLowest > 0 && chainActive[nLowest - 1]->nStatus & BLOCK_HAVE_DATA)
            nLowest--;
        nLowestBlock = nLowest;
    }
    for (voting::ProposalRecord& record : mapRecords) {
        auto it = mapBlockIndex.find(record.hashBlock);
        const bool fActive = it != mapBlockIndex.end() && chainActive.Contains(it->second);
        // Height 0 stands for an orphaned one; its block can come back
        if (!fActive)
            record.nHeight = 0;
        else
            record.nHeight = it->second->nHeight;
    }
}

void CoreVotingBackend::readWallet()
{
    if (!walletModel || !walletModel->getWallet())
        return;

    CWallet* wallet = walletModel->getWallet();
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain) {
        updateTimer->start(UPDATE_DELAY);
        return;
    }
    TRY_LOCK(wallet->cs_wallet, lockWallet);
    if (!lockWallet) {
        updateTimer->start(UPDATE_DELAY);
        return;
    }
    fWalletChanged = false;

    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    wallet->AvailableAssets(mapAssetCoins);

    cachedOwned.clear();
    QSet<QString> assets;
    for (const auto& item : mapAssetCoins) {
        AssetType type;
        const std::string& name = item.first;
        if (item.second.empty() || !IsAssetNameValid(name, type))
            continue;
        std::string votable = name;
        if (type == AssetType::OWNER) {
            cachedOwned.insert(QString::fromStdString(name));
            votable = name.substr(0, name.size() - 1);
        } else if (type == AssetType::UNIQUE) {
            votable = GetParentName(name) + "#";
        }
        if (voting::IsVotableAsset(votable))
            assets.insert(QString::fromStdString(votable));
    }
    cachedAssets = assets.values();
    cachedAssets.sort();
}

bool CoreVotingBackend::ownsToken(const QString& asset) const
{
    return cachedOwned.contains(QString::fromStdString(voting::GetOwnerToken(asset.toStdString())));
}

void CoreVotingBackend::makeList()
{
    listProposals.clear();
    for (const voting::ProposalRecord& record : mapRecords) {
        VoteProposal entry = ProposalFromCore(record);
        entry.fOrphaned = record.nHeight == 0;
        entry.fPruned = fHavePruned && entry.snapshotHeight + 1 < nLowestBlock;
        listProposals.append(entry);
    }
    for (const VoteProposal& entry : mapUnconfirmed)
        listProposals.append(entry);
    for (VoteProposal& entry : listProposals)
        entry.fMine = cachedAssets.contains(entry.asset) || ownsToken(entry.asset);
    std::stable_sort(listProposals.begin(), listProposals.end(), [](const VoteProposal& a, const VoteProposal& b) {
        return (unsigned int)a.height > (unsigned int)b.height; // unconfirmed ones first
    });
}

void CoreVotingBackend::addRecords(const std::vector<voting::ProposalRecord>& records)
{
    for (const voting::ProposalRecord& record : records) {
        const QString txid = QString::fromStdString(record.txid.GetHex());
        mapRecords[txid] = record;
        mapUnconfirmed.remove(txid);
    }
}

void CoreVotingBackend::chainChanged()
{
    if (!updateTimer->isActive())
        updateTimer->start(UPDATE_DELAY);
}

void CoreVotingBackend::walletHasChanged()
{
    fWalletChanged = true;
    chainChanged();
}

void CoreVotingBackend::update()
{
    if (ShutdownRequested())
        return; // the wallets and the chain are going away
    const AssetFeatureStatus before = cachedStatus;
    readChain();
    const bool fWallet = fWalletChanged;
    if (fWallet)
        readWallet();
    makeList();
    if (status() != before)
        Q_EMIT statusChanged();
    Q_EMIT proposalsChanged();
    if (fWallet && !fWalletChanged)
        Q_EMIT walletChanged();
    if (cachedStatus.state == AssetFeatureStatus::Unavailable)
        chainChanged(); // the node was busy, or is still loading
    startUpdate();
}

//
// What is kept from one session to the next
//

void CoreVotingBackend::loadSettings()
{
    QSettings settings;
    storedProposals = settings.value("voteProposals").toStringList();
    nSearchedFrom = settings.value("nVoteSearchedFrom", -1).toInt();
    nSearchedTo = settings.value("nVoteSearchedTo", -1).toInt();
    hashSearchedTo = uint256S(settings.value("strVoteSearchedTo").toString().toStdString());
}

void CoreVotingBackend::saveSettings() const
{
    QStringList list = storedProposals;
    for (const VoteProposal& entry : listProposals) {
        if (entry.height > 0 && list.size() < MAX_STORED_PROPOSALS)
            list.append(entry.txid + ":" + QString::number(entry.height));
    }
    QSettings settings;
    settings.setValue("voteProposals", list);
    settings.setValue("nVoteSearchedFrom", nSearchedFrom);
    settings.setValue("nVoteSearchedTo", nSearchedTo);
    settings.setValue("strVoteSearchedTo", QString::fromStdString(hashSearchedTo.GetHex()));
}

//
// Work
//

voting::VoteProgress CoreVotingBackend::progress(int nFrom, int nTo)
{
    std::shared_ptr<int> last = std::make_shared<int>(-1);
    return [this, nFrom, nTo, last](int nPercent) {
        nPercent = nFrom + (nTo - nFrom) * nPercent / 100;
        if (nPercent != *last) {
            *last = nPercent;
            QMetaObject::invokeMethod(this, "workProgress", Qt::QueuedConnection, Q_ARG(int, nPercent));
        }
        return !fCancel;
    };
}

void CoreVotingBackend::runWork(Work kind, std::function<void(Result&)> function)
{
    if (workThread.joinable())
        workThread.join();
    work = kind;
    fCancel = false;
    workThread = std::thread([this, function]() {
        RenameThread("raven-votework");
        Result found;
        try {
            function(found);
        } catch (const std::exception& e) {
            found.strError = e.what();
        } catch (...) {
            found.strError = "Unknown error";
        }
        {
            std::lock_guard<std::mutex> lock(mutexResult);
            result = std::move(found);
        }
        QMetaObject::invokeMethod(this, "workDone", Qt::QueuedConnection);
    });
}

bool CoreVotingBackend::startWork(Work kind, std::function<void(Result&)> function)
{
    if (isWorking() || queued)
        return false;
    if (work == Update) {
        // It is short, and goes on with the next block
        fCancel = true;
        queued = [this, kind, function]() { runWork(kind, function); };
        return true;
    }
    runWork(kind, function);
    return true;
}

void CoreVotingBackend::cancelWork()
{
    fCancel = true;
}

void CoreVotingBackend::workDone()
{
    const Work kind = work;
    Result found;
    {
        std::lock_guard<std::mutex> lock(mutexResult);
        std::swap(found, result);
    }
    work = NoWork;
    const bool fCancelled = fCancel;

    const int nBefore = mapRecords.size();
    addRecords(found.records);
    if (found.fSearched) {
        nSearchedFrom = found.nFrom;
        nSearchedTo = found.nTo;
        hashSearchedTo = found.hashTo;
    }
    if (kind == Update && !fCancelled) {
        storedProposals.clear();
        if (!found.fSearched) {
            // Too much has happened since the last search, or that block is unknown: the user has to search
            nSearchedFrom = nSearchedTo = -1;
        }
    }
    if (kind == Update || kind == Search || kind == Lookup) {
        readChain();
        makeList();
        if (found.fSearched || !found.records.empty()) {
            saveSettings();
            Q_EMIT proposalsChanged();
        }
    }

    const QString error = pruneText(found.strError);
    switch (kind) {
    case Search:
        Q_EMIT searchFinished(mapRecords.size() - nBefore, error);
        break;
    case Lookup:
        Q_EMIT lookupFinished(found.txid, error);
        break;
    case Weights:
        if (error.isEmpty()) {
            weightsTxid = found.weights.proposal;
            weightsSnapshot = found.snapshot;
        }
        Q_EMIT weightsFinished(found.weights, error);
        break;
    case CountVotes:
        Q_EMIT countFinished(found.count, error);
        break;
    case TokenResult:
        Q_EMIT tokenResultFinished(found.tokenResult, QString::fromStdString(found.strError));
        break;
    default:
        break;
    }

    if (queued && work == NoWork) {
        std::function<void()> next = queued;
        queued = nullptr;
        next();
    } else if (kind != Update) {
        startUpdate(); // blocks that came meanwhile
    }
}

bool CoreVotingBackend::startUpdate()
{
    if (work != NoWork || !clientModel || cachedStatus.state != AssetFeatureStatus::Ready)
        return false;

    const bool fSearched = nSearchedTo >= 0;
    if (storedProposals.isEmpty() && (!fSearched || (nSearchedTo == nTip && isActiveBlock(QString::fromStdString(hashSearchedTo.GetHex())))))
        return false;

    std::vector<std::pair<uint256, int> > stored;
    for (const QString& item : storedProposals)
        stored.push_back(std::make_pair(uint256S(item.section(':', 0, 0).toStdString()), item.section(':', 1).toInt()));
    const int nFrom = nSearchedFrom;
    const uint256 hashTo = hashSearchedTo;

    runWork(Update, [this, stored, fSearched, nFrom, hashTo](Result& found) {
        for (const auto& item : stored) {
            if (fCancel)
                return;
            voting::ProposalRecord record;
            std::string strIgnored;
            if (voting::LoadProposal(item.first, item.second, record, strIgnored))
                found.records.push_back(record);
        }
        if (!fSearched)
            return;

        // Go on after the last block that was read and still is in the chain
        int nStart = -1;
        int nEnd;
        uint256 hashEnd;
        {
            LOCK(cs_main);
            nEnd = chainActive.Height();
            hashEnd = chainActive.Tip()->GetBlockHash();
            auto it = mapBlockIndex.find(hashTo);
            if (it != mapBlockIndex.end())
                nStart = chainActive.FindFork(it->second)->nHeight + 1;
        }
        if (nStart < 0 || nEnd - nStart > MAX_UPDATE_BLOCKS)
            return;
        std::string strError;
        if (!voting::FindProposals("", nStart, nEnd, found.records, strError, [this](int) { return !fCancel; }))
            return;
        found.fSearched = true;
        found.nFrom = std::min(nFrom, nStart);
        found.nTo = nEnd;
        found.hashTo = hashEnd;
    });
    return true;
}

bool CoreVotingBackend::startSearch(int fromHeight)
{
    return startWork(Search, [this, fromHeight](Result& found) {
        int nEnd;
        {
            LOCK(cs_main);
            nEnd = chainActive.Height();
            found.hashTo = chainActive.Tip()->GetBlockHash();
        }
        const int nStart = std::max(0, std::min(fromHeight, nEnd));
        found.nTo = nEnd;
        // The newest blocks first; what was found stays if it is cancelled, or if older blocks are gone
        for (int nTo = nEnd; nTo >= nStart; nTo -= SEARCH_CHUNK) {
            const int nFrom = std::max(nStart, nTo - SEARCH_CHUNK + 1);
            const int nAll = nEnd - nStart + 1;
            if (!voting::FindProposals("", nFrom, nTo, found.records, found.strError, progress(100LL * (nEnd - nTo) / nAll, 100LL * (nEnd - nFrom + 1) / nAll)))
                return;
            found.fSearched = true;
            found.nFrom = nFrom;
        }
    });
}

bool CoreVotingBackend::startLookup(const QString& txid, int height)
{
    return startWork(Lookup, [txid, height](Result& found) {
        found.txid = txid;
        voting::ProposalRecord record;
        if (voting::LoadProposal(uint256S(txid.toStdString()), height, record, found.strError))
            found.records.push_back(record);
    });
}

bool CoreVotingBackend::startWeights(const VoteProposal& proposal)
{
    if (!walletModel || !walletModel->getWallet() || !mapRecords.contains(proposal.txid))
        return false;

    CWallet* wallet = walletModel->getWallet();
    const voting::ProposalRecord record = mapRecords.value(proposal.txid);
    return startWork(Weights, [this, wallet, record](Result& found) {
        const CBlockIndex* pindex;
        {
            LOCK(cs_main);
            pindex = chainActive[(int)record.proposal.nSnapshotHeight];
        }
        if (!pindex) {
            found.strError = "The snapshot block does not exist yet";
            return;
        }
        found.snapshot = voting::GetSnapshot(record.proposal.strAsset, pindex, found.strError, progress());
        if (!found.snapshot)
            return;

        const voting::Snapshot& snapshot = *found.snapshot;
        VoteWeights& weights = found.weights;
        weights.proposal = QString::fromStdString(record.txid.GetHex());
        weights.snapshotBlock = QString::fromStdString(snapshot.hashBlock.GetHex());
        weights.eligible = snapshot.nEligible;

        const voting::WalletVotes votes = voting::GetWalletVotes(wallet, record.proposal.strAsset, snapshot);
        weights.weight = votes.nWeight;
        bool fWatchOnly = false;
        for (const voting::WalletVoter& voter : votes.voters) {
            VoteAddress address;
            address.address = QString::fromStdString(voter.holder.ToString());
            address.amount = voter.nAmount;
            if (voter.fFrozen) {
                address.kind = VoteAddress::Frozen;
                weights.frozen += voter.nAmount;
            } else if (!voter.fSpendable) {
                address.kind = VoteAddress::WatchOnly;
                fWatchOnly = true;
            } else if (!snapshot.GetWeight(voter.holder)) {
                address.kind = VoteAddress::NoVote;
            }
            weights.addresses.append(address);
        }
        weights.fSentSince = weights.weight > 0 && !votes.fHoldsNow;
        if (weights.weight > 0)
            weights.reason = VoteWeights::None;
        else if (weights.frozen > 0)
            weights.reason = VoteWeights::AllFrozen;
        else if (fWatchOnly)
            weights.reason = VoteWeights::WatchOnlyWallet;
        else if (votes.fHeldBefore)
            weights.reason = VoteWeights::SentBefore;
        else if (votes.fHoldsNow)
            weights.reason = VoteWeights::ReceivedLater;

        for (const voting::WalletBallot& item : voting::GetWalletBallots(wallet, record.txid)) {
            OwnBallot ballot;
            ballot.txid = QString::fromStdString(item.txid.GetHex());
            ballot.height = item.nHeight;
            ballot.choice = item.nChoice;
            for (const voting::Holder& holder : item.holders) {
                if (snapshot.GetWeight(holder))
                    ballot.addresses.append(QString::fromStdString(holder.ToString()));
            }
            if (!ballot.addresses.isEmpty())
                weights.ballots.append(ballot);
        }
    });
}

bool CoreVotingBackend::parseBallots(const QString& text, std::vector<voting::SignedBallot>& ballots, QString& error)
{
    ballots.clear();
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return true;
    // Pieces: the whole text, or one per line
    QStringList pieces;
    UniValue whole;
    if (whole.read(trimmed.toStdString()))
        pieces.append(trimmed);
    else
        pieces = trimmed.split('\n');
    for (const QString& piece : pieces) {
        if (piece.trimmed().isEmpty())
            continue;
        UniValue value;
        if (!value.read(piece.trimmed().toStdString()) || (!value.isArray() && !value.isObject())) {
            error = tr("This is not a list of signed ballots.");
            return false;
        }
        UniValue list(UniValue::VARR);
        if (value.isArray())
            list = value;
        else
            list.push_back(value);
        try {
            const std::vector<voting::SignedBallot> parsed = ParseSignedBallots(list);
            ballots.insert(ballots.end(), parsed.begin(), parsed.end());
        } catch (const UniValue& e) {
            error = QString::fromStdString(find_value(e, "message").get_str());
            return false;
        } catch (const std::exception&) {
            error = tr("This is not a list of signed ballots.");
            return false;
        }
    }
    return true;
}

bool CoreVotingBackend::startCount(const VoteProposal& proposal, const QString& ballots, bool fAudit)
{
    if (!mapRecords.contains(proposal.txid))
        return false;
    const voting::ProposalRecord record = mapRecords.value(proposal.txid);
    return startWork(CountVotes, [this, record, ballots, fAudit](Result& found) {
        std::vector<voting::SignedBallot> list;
        QString error;
        if (record.proposal.fSignedBallots && !parseBallots(ballots, list, error)) {
            found.strError = error.toStdString();
            return;
        }
        voting::ProposalRecord counted = record;
        if (fAudit) {
            // The proposal too is read again
            if (!voting::LoadProposal(record.txid, record.nHeight, counted, found.strError))
                return;
        }
        voting::Count count;
        if (!voting::CountVote(counted, list, count, found.strError, progress(), &ballotCache, fAudit))
            return;
        found.count = CountFromCore(count);
        found.count.fAudit = fAudit;
    });
}

//
// Sending
//

bool CoreVotingBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreVotingBackend::unlockWallet()
{
    if (!walletModel)
        return nullptr;

    std::shared_ptr<WalletModel::UnlockContext> context = std::make_shared<WalletModel::UnlockContext>(walletModel->requestUnlock());
    if (!context->isValid())
        return nullptr;
    return context;
}

std::unique_ptr<PendingVote> CoreVotingBackend::prepareBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& error)
{
    if (!walletModel || !walletModel->getWallet() || !mapRecords.contains(proposal.txid) || proposal.fSigned)
        return nullptr;
    if (!weightsSnapshot || weightsTxid != proposal.txid) {
        error = tr("Work out the votes of this wallet first.");
        return nullptr;
    }

    const voting::ProposalRecord record = mapRecords.value(proposal.txid);
    std::set<voting::Holder> holders;
    for (const QString& address : addresses) {
        voting::Holder holder;
        if (!voting::Holder::FromAddress(address.toStdString(), holder)) {
            error = tr("Invalid address: %1").arg(address);
            return nullptr;
        }
        holders.insert(holder);
    }
    if (holders.empty() || !record.proposal.IsChoiceValid(choice)) {
        error = tr("Choose an address and an option.");
        return nullptr;
    }

    LOCK2(cs_main, walletModel->getWallet()->cs_wallet);
    const CBlockIndex* pindex = chainActive[(int)record.proposal.nSnapshotHeight];
    const CBlockIndex* pindexProposal = chainActive[record.nHeight];
    if (!pindex || pindex->GetBlockHash() != weightsSnapshot->hashBlock || !pindexProposal || pindexProposal->GetBlockHash() != record.hashBlock) {
        error = tr("The chain was reorganised. Work out the votes of this wallet again.");
        return nullptr;
    }
    if (chainActive.Height() + 1 < record.GetFirstHeight() || chainActive.Height() >= (int)record.proposal.nEndHeight) {
        error = tr("Ballots count only in the blocks from %1 to %2.").arg(record.GetFirstHeight()).arg(record.proposal.nEndHeight);
        return nullptr;
    }

    std::unique_ptr<PendingBallots> pending(new PendingBallots(walletModel->getWallet()));
    voting::VoteError coreError;
    if (!voting::PrepareBallots(pending->plan, record, *weightsSnapshot, choice, holders, coreError)) {
        error = QString::fromStdString(coreError.second);
        return nullptr;
    }
    pending->fee = pending->plan.nFee;
    pending->fEstimated = pending->plan.fEstimated;
    pending->transactions = pending->plan.nTransactions;
    pending->funding = pending->plan.nFunding;
    pending->weight = pending->plan.nWeight;
    return std::unique_ptr<PendingVote>(pending.release());
}

std::unique_ptr<PendingVote> CoreVotingBackend::prepareProposal(const ProposalDraft& draft, QString& error)
{
    if (!walletModel || !walletModel->getWallet())
        return nullptr;

    std::unique_ptr<PendingProposal> pending(new PendingProposal(walletModel->getWallet()));
    voting::Proposal& proposal = pending->record.proposal;
    LOCK2(cs_main, walletModel->getWallet()->cs_wallet);
    const int nHeight = chainActive.Height();
    const int nSnapshot = draft.snapshotHeight ? draft.snapshotHeight : nHeight;
    proposal.strAsset = draft.asset.toStdString();
    proposal.vchDocHash = ParseHex(draft.documentHash.toStdString());
    proposal.nOptions = draft.options;
    proposal.fApproval = draft.fApproval;
    proposal.fSignedBallots = draft.fSigned;
    proposal.nSnapshotHeight = nSnapshot;
    proposal.nEndHeight = std::max(nSnapshot, nHeight + 1) + voting::VOTE_MATURITY + draft.length - 1;
    proposal.nQuorum = draft.quorum;
    proposal.nThreshold = draft.threshold;

    voting::VoteError coreError;
    voting::VoteTransaction& tx = pending->transaction;
    if (!voting::CreateProposal(walletModel->getWallet(), proposal, draft.fOfficial, tx, coreError)) {
        error = QString::fromStdString(coreError.second);
        return nullptr;
    }
    pending->record.txid = tx.wtx.GetHash();
    pending->record.nHeight = nHeight + 1;
    pending->record.fOfficial = draft.fOfficial;
    pending->fee = tx.nFee;
    pending->snapshotHeight = nSnapshot;
    pending->firstHeight = pending->record.GetFirstHeight();
    pending->endHeight = proposal.nEndHeight;
    pending->finalHeight = proposal.nEndHeight + voting::VOTE_MATURITY;
    return std::unique_ptr<PendingVote>(pending.release());
}

bool CoreVotingBackend::send(PendingVote& pending, QStringList& txids, QString& error)
{
    if (!walletModel || !walletModel->getWallet())
        return false;

    voting::VoteError coreError;
    if (PendingProposal* proposal = dynamic_cast<PendingProposal*>(&pending)) {
        if (!voting::SendVoteTransaction(walletModel->getWallet(), proposal->transaction, coreError)) {
            error = QString::fromStdString(coreError.second);
            return false;
        }
        VoteProposal entry = ProposalFromCore(proposal->record);
        entry.height = -1;
        mapUnconfirmed[entry.txid] = entry;
        txids.append(entry.txid);
        // A wallet that makes proposals also finds them
        if (nSearchedTo < 0) {
            LOCK(cs_main);
            hashSearchedTo = chainActive.Tip()->GetBlockHash();
            nSearchedFrom = nSearchedTo = chainActive.Height();
        }
        chainChanged();
        return true;
    }

    PendingBallots* ballots = dynamic_cast<PendingBallots*>(&pending);
    if (!ballots)
        return false;
    size_t nSent = 0;
    const bool fSent = voting::SendBallots(ballots->plan, nSent, coreError);
    for (size_t i = 0; i < nSent; i++)
        txids.append(QString::fromStdString(ballots->plan.ballots[i]->wtx.GetHash().GetHex()));
    if (fSent)
        pending.fee = ballots->plan.nFee;
    else
        error = QString::fromStdString(coreError.second);
    return fSent;
}

bool CoreVotingBackend::signBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& ballots, QString& error)
{
    if (!walletModel || !walletModel->getWallet() || !mapRecords.contains(proposal.txid) || !proposal.fSigned)
        return false;
    if (!weightsSnapshot || weightsTxid != proposal.txid) {
        error = tr("Work out the votes of this wallet first.");
        return false;
    }
    const voting::ProposalRecord record = mapRecords.value(proposal.txid);
    if (!record.proposal.IsChoiceValid(choice) || addresses.isEmpty()) {
        error = tr("Choose an address and an option.");
        return false;
    }
    if (!isActiveBlock(QString::fromStdString(weightsSnapshot->hashBlock.GetHex()))) {
        error = tr("The chain was reorganised. Work out the votes of this wallet again.");
        return false;
    }

    // The time as the sequence number: a later ballot replaces an earlier one, also when another wallet with the keys made it
    const uint32_t nSequence = GetTime();
    UniValue list(UniValue::VARR);
    for (const QString& address : addresses) {
        voting::SignedBallot ballot;
        voting::VoteError coreError;
        if (!voting::SignBallot(walletModel->getWallet(), record, weightsSnapshot->hashBlock, address.toStdString(), choice, nSequence, ballot, coreError)) {
            error = QString::fromStdString(coreError.second);
            return false;
        }
        list.push_back(SignedBallotToJSON(ballot));
    }
    ballots = QString::fromStdString(list.write(2));
    return true;
}

QString CoreVotingBackend::formatAmount(qint64 amount) const
{
    const int nUnit = walletModel && walletModel->getOptionsModel() ? walletModel->getOptionsModel()->getDisplayUnit() : (int)RavenUnits::RVN;
    return RavenUnits::formatWithUnit(nUnit, amount);
}

QString CoreVotingBackend::gatewayUrl() const
{
    return walletModel && walletModel->getOptionsModel() ? walletModel->getOptionsModel()->getIpfsUrl() : QString();
}

// ----- Vote tokens: through the RPC table, so the page does exactly what the RPCs do (doc/vote-tokens.md 12)

namespace {
qint64 ToAmount(const UniValue& value)
{
    if (value.isNull())
        return 0;
    try {
        return AmountFromValue(value);
    } catch (...) {
        return 0;
    }
}

UniValue CallRpc(const std::string& method, const UniValue& params, QString& error)
{
    JSONRPCRequest request;
    request.strMethod = method;
    request.params = params;
    request.fHelp = false;
    try {
        return tableRPC.execute(request);
    } catch (const UniValue& e) {
        error = QString::fromStdString(find_value(e, "message").get_str());
    } catch (const std::exception& e) {
        error = QString::fromStdString(e.what());
    }
    return NullUniValue;
}

UniValue AmountValue(qint64 amount)
{
    return ValueFromAmount(amount);
}
} // namespace

bool CoreVotingBackend::tokenVotesActive() const
{
    return AreVoteTokensDeployed();
}

TokenVoteActivation CoreVotingBackend::tokenVoteActivation() const
{
    static const char* const names[] = {"defined", "started", "locked_in", "active", "failed"};
    TokenVoteActivation a;
    const Consensus::Params& params = GetParams().GetConsensus();
    const Consensus::BIP9Deployment& d = params.vDeployments[Consensus::DEPLOYMENT_VOTE_TOKENS];
    LOCK(cs_main);
    const ThresholdState state = VersionBitsTipState(params, Consensus::DEPLOYMENT_VOTE_TOKENS);
    a.state = QString::fromLatin1(names[static_cast<int>(state)]);
    a.bit = d.bit;
    a.startTime = d.nStartTime;
    a.timeout = d.nTimeout;
    a.lockedInPeriods = std::max<int>(1, d.nLockedInPeriods);
    a.sinceHeight = VersionBitsTipStateSinceHeight(params, Consensus::DEPLOYMENT_VOTE_TOKENS);
    const BIP9Stats stats = VersionBitsTipStatistics(params, Consensus::DEPLOYMENT_VOTE_TOKENS);
    a.period = stats.period;
    a.threshold = stats.threshold;
    a.elapsed = stats.elapsed;
    a.count = stats.count;
    a.fAssetsV2Active = AreAssetsV2Deployed();
    return a;
}

QStringList CoreVotingBackend::tokenVoteSources() const
{
    QStringList list;
    if (!walletModel || !walletModel->getWallet())
        return list;
    CWallet* wallet = walletModel->getWallet();
    LOCK2(cs_main, wallet->cs_wallet);
    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    wallet->AvailableAssets(mapAssetCoins);
    for (const auto& item : mapAssetCoins) {
        if (!IsAssetNameAnOwner(item.first))
            continue;
        const std::string base = item.first.substr(0, item.first.size() - 1);
        list << QString::fromStdString(base);
        auto cache = GetCurrentAssetCache();
        CNewAsset restricted;
        if (cache && cache->GetAssetMetaDataIfExists("$" + base, restricted))
            list << QString::fromStdString("$" + base);
        list << QString::fromStdString(base + "#");
    }
    return list;
}

QList<TokenVote> CoreVotingBackend::tokenVotes() const
{
    QList<TokenVote> list;
    QString error;
    UniValue votes = CallRpc("listvotetokens", UniValue(UniValue::VARR), error);
    if (!votes.isArray())
        return list;
    std::map<std::string, UniValue> balances;
    if (walletModel && walletModel->getWallet()) {
        UniValue b = CallRpc("listvotetokenbalances", UniValue(UniValue::VARR), error);
        if (b.isArray())
            for (size_t i = 0; i < b.size(); i++)
                balances[b[i]["name"].get_str()] = b[i];
    }
    const QStringList owned = tokenVoteSources();
    for (size_t i = 0; i < votes.size(); i++) {
        const UniValue& v = votes[i];
        TokenVote t;
        t.name = QString::fromStdString(v["name"].get_str());
        t.source = QString::fromStdString(v["source"].get_str());
        t.state = QString::fromStdString(v["state"].get_str());
        t.options = v["options"].get_int();
        t.units = v["units"].get_int();
        t.registrationHeight = v["registration_height"].get_int();
        t.snapshotHeight = v["snapshot_height"].get_int();
        t.endHeight = v["end_height"].get_int();
        t.finalHeight = v["final_at_height"].get_int();
        t.quorum = v["quorum"].get_int();
        t.threshold = v["threshold"].get_int();
        t.minted = ToAmount(v["minted"]);
        if (v.exists("document_hash"))
            t.documentHash = QString::fromStdString(v["document_hash"].get_str());
        const UniValue& tallies = v["tallies"];
        for (size_t j = 0; j < tallies.size(); j++) {
            t.tallies << ToAmount(tallies[j]["votes"]);
            t.tallyAddresses << QString::fromStdString(tallies[j]["tally_address"].get_str());
        }
        auto it = balances.find(v["name"].get_str());
        if (it != balances.end()) {
            t.held = ToAmount(it->second["held"]);
            t.credited = ToAmount(it->second["credited"]);
            t.claimed = ToAmount(it->second["claimed"]);
            t.claimable = ToAmount(it->second["claimable"]);
        }
        const QString base = t.name.left(t.name.indexOf('^'));
        t.fOwner = owned.contains(base);
        list << t;
    }
    return list;
}

bool CoreVotingBackend::issueTokenVote(const TokenVoteDraft& draft, QString& txid, QString& error)
{
    UniValue params(UniValue::VARR);
    params.push_back(draft.source.toStdString());
    params.push_back(draft.part.toStdString());
    params.push_back(draft.options);
    const int nSnapshot = draft.snapshotHeight ? draft.snapshotHeight : tipHeight() + 1;
    params.push_back(nSnapshot + draft.length);
    UniValue settings(UniValue::VOBJ);
    settings.pushKV("snapshot_height", draft.snapshotHeight);
    if (!draft.documentHash.isEmpty())
        settings.pushKV("document_hash", draft.documentHash.toStdString());
    settings.pushKV("quorum", draft.quorum);
    settings.pushKV("threshold", draft.threshold);
    params.push_back(settings);
    UniValue result = CallRpc("issuevotetoken", params, error);
    if (!result.isObject())
        return false;
    txid = QString::fromStdString(result["txid"].get_str());
    Q_EMIT walletChanged();
    return true;
}

TokenVoteResult CoreVotingBackend::TokenResultFromJSON(const UniValue& v)
{
    TokenVoteResult r;
    if (!v.isObject())
        return r;
    r.name = v["name"].isStr() ? QString::fromStdString(v["name"].get_str()) : QString();
    r.minted = ToAmount(v["minted"]);
    r.cast = ToAmount(v["cast"]);
    r.eligibleSupply = ToAmount(v["eligible_supply"]);
    r.eligibleVotes = ToAmount(v["eligible_votes"]);
    r.frozenSupply = ToAmount(v["frozen_supply"]);
    r.winner = v["winner"].isNum() ? v["winner"].get_int() : -1;
    r.fFinal = v["final"].isBool() && v["final"].get_bool();
    r.fQuorumMet = v["quorum_met"].isBool() && v["quorum_met"].get_bool();
    r.fPassed = v["passed"].isBool() && v["passed"].get_bool();
    r.tallyHash = v["tally_hash"].isStr() ? QString::fromStdString(v["tally_hash"].get_str()) : QString();
    return r;
}

bool CoreVotingBackend::startTokenResult(const QString& name)
{
    const std::string strName = name.toStdString();
    return startWork(TokenResult, [strName](Result& found) {
        UniValue params(UniValue::VARR);
        params.push_back(strName);
        params.push_back(true);
        QString error;
        const UniValue v = CallRpc("getvotetokentally", params, error);
        if (!v.isObject()) {
            found.strError = error.toStdString();
            return;
        }
        found.tokenResult = TokenResultFromJSON(v);
    });
}

bool CoreVotingBackend::claimTokens(const QString& name, QString& txid, qint64& minted, QString& error)
{
    UniValue params(UniValue::VARR);
    params.push_back(name.toStdString());
    UniValue result = CallRpc("claimvotetokens", params, error);
    if (!result.isObject())
        return false;
    txid = QString::fromStdString(result["txid"].get_str());
    minted = ToAmount(result["minted"]);
    Q_EMIT walletChanged();
    return true;
}

bool CoreVotingBackend::castTokens(const QString& name, int option, qint64 amount, QString& txid, QString& error)
{
    UniValue params(UniValue::VARR);
    params.push_back(name.toStdString());
    params.push_back(option);
    if (amount > 0)
        params.push_back(AmountValue(amount));
    UniValue result = CallRpc("castvotetoken", params, error);
    if (!result.isObject())
        return false;
    txid = QString::fromStdString(result["txid"].get_str());
    Q_EMIT walletChanged();
    return true;
}

bool CoreVotingBackend::delegateTokens(const QString& name, const QString& address, qint64 amount, QString& txid, QString& error)
{
    UniValue params(UniValue::VARR);
    params.push_back(name.toStdString());
    params.push_back(AmountValue(amount));
    params.push_back(address.toStdString());
    UniValue result = CallRpc("transfer", params, error);
    if (result.isNull())
        return false;
    txid = result.isArray() && result.size() ? QString::fromStdString(result[0].get_str()) : QString::fromStdString(result.write());
    Q_EMIT walletChanged();
    return true;
}
