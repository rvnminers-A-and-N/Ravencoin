// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREVOTINGBACKEND_H
#define RAVEN_QT_COREVOTINGBACKEND_H

#include "votingbackend.h"

#include "assets/voting.h"

#include <QMap>
#include <QPointer>
#include <QSet>

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

class ClientModel;
class WalletModel;

QT_BEGIN_NAMESPACE
class QTimer;
QT_END_NAMESPACE

/** The voting backend of the node and the wallet that run in this process. */
class UniValue;

class CoreVotingBackend : public VotingBackend
{
    Q_OBJECT

public:
    explicit CoreVotingBackend(QObject* parent = nullptr);
    ~CoreVotingBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    bool isSyncing() const override { return cachedStatus.state == AssetFeatureStatus::Syncing; }
    int tipHeight() const override { return nTip; }
    QList<VoteProposal> proposals() const override { return listProposals; }
    int searchedFrom() const override { return nSearchedFrom; }
    QStringList votableAssets() const override { return cachedAssets; }
    bool ownsToken(const QString& asset) const override;
    bool isCurrent(const VoteCount& count) const override { return isActiveBlock(count.tipHash); }
    bool isCurrent(const VoteWeights& weights) const override { return isActiveBlock(weights.snapshotBlock); }
    bool startSearch(int fromHeight) override;
    bool startLookup(const QString& txid, int height) override;
    bool startWeights(const VoteProposal& proposal) override;
    bool startCount(const VoteProposal& proposal, const QString& ballots, bool fAudit) override;
    bool startTokenResult(const QString& name) override;
    /** getvotetokentally with_snapshot, as the panel needs it */
    static TokenVoteResult TokenResultFromJSON(const UniValue& v);
    void cancelWork() override;
    bool isWorking() const override { return work != NoWork && work != Update; }
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    std::unique_ptr<PendingVote> prepareBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& error) override;
    std::unique_ptr<PendingVote> prepareProposal(const ProposalDraft& draft, QString& error) override;
    bool send(PendingVote& pending, QStringList& txids, QString& error) override;
    bool signBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& ballots, QString& error) override;
    QString formatAmount(qint64 amount) const override;
    QString gatewayUrl() const override;

    bool tokenVotesActive() const override;
    TokenVoteActivation tokenVoteActivation() const override;
    QList<TokenVote> tokenVotes() const override;
    QStringList tokenVoteSources() const override;
    bool issueTokenVote(const TokenVoteDraft& draft, QString& txid, QString& error) override;
    bool claimTokens(const QString& name, QString& txid, qint64& minted, QString& error) override;
    bool castTokens(const QString& name, int option, qint64 amount, QString& txid, QString& error) override;
    bool delegateTokens(const QString& name, const QString& address, qint64 amount, QString& txid, QString& error) override;

    /** Signed ballots as they are in files: a list, one ballot, or one per line */
    static bool parseBallots(const QString& text, std::vector<voting::SignedBallot>& ballots, QString& error);

private Q_SLOTS:
    void chainChanged();
    void walletHasChanged();
    void update();
    void workDone();

private:
    enum Work {
        NoWork,
        Update,     //!< of the list, for new blocks; the user isn't told
        Search,
        Lookup,
        Weights,
        CountVotes,
        TokenResult
    };

    /** What the work has found. Guarded by the mutex. */
    struct Result {
        std::vector<voting::ProposalRecord> records;
        bool fSearched = false;     //!< the range below is valid
        int nFrom = -1;
        int nTo = -1;
        uint256 hashTo;
        QString txid;
        VoteWeights weights;
        std::shared_ptr<const voting::Snapshot> snapshot;
        VoteCount count;
        TokenVoteResult tokenResult;
        std::string strError;
    };

    ClientModel* clientModel;
    //! cleared when the model is destroyed: at shutdown the wallet goes first, and a late timer must not reach it
    QPointer<WalletModel> walletModel;
    QTimer* updateTimer;

    mutable AssetFeatureStatus cachedStatus;
    int nTip;
    int nLowestBlock;               //!< the first block that a pruned node still has
    QStringList cachedAssets;
    QSet<QString> cachedOwned;      //!< owner tokens
    bool fWalletChanged;

    QList<VoteProposal> listProposals;
    QMap<QString, voting::ProposalRecord> mapRecords;
    QMap<QString, VoteProposal> mapUnconfirmed;
    int nSearchedFrom, nSearchedTo;
    uint256 hashSearchedTo;
    QStringList storedProposals;    //!< of an earlier session, not loaded yet

    QString weightsTxid;
    std::shared_ptr<const voting::Snapshot> weightsSnapshot;
    voting::BallotCache ballotCache; //!< only used by the work

    Work work;
    std::function<void()> queued;   //!< what the user wants while an update runs
    std::thread workThread;
    std::atomic<bool> fCancel;
    std::mutex mutexResult;
    Result result;

    void loadSettings();
    void saveSettings() const;
    void readChain();
    void readWallet();
    void makeList();
    void addRecords(const std::vector<voting::ProposalRecord>& records);
    bool isActiveBlock(const QString& hash) const;
    void stopWork();
    /** Start the work, or queue it if an update is running */
    bool startWork(Work kind, std::function<void(Result&)> function);
    void runWork(Work kind, std::function<void(Result&)> function);
    voting::VoteProgress progress(int nFrom = 0, int nTo = 100);
    bool startUpdate();
    QString pruneText(const std::string& strError) const;
};

#endif // RAVEN_QT_COREVOTINGBACKEND_H
