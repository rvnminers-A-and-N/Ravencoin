// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VOTINGBACKEND_H
#define RAVEN_QT_VOTINGBACKEND_H

#include "assetpage.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** A proposal, without types of the core. */
struct VoteProposal
{
    enum State {
        Unconfirmed,    //!< sent by this wallet, not in a block yet
        NotOpen,        //!< in a block; ballots count later
        Open,
        Closing,        //!< the last block for ballots is there, but not the one that makes the result final
        Final,
        Invalid,        //!< its heights make no sense, it can't be voted on
        Orphaned        //!< its block was replaced by another one
    };

    QString txid;
    int height = -1;
    QString blockHash;
    bool fOfficial = false;         //!< the transaction moved the owner token
    QString asset;
    int options = 2;
    bool fApproval = false;         //!< any number of options per ballot
    bool fSigned = false;           //!< ballots are signed messages, the weaker kind
    int snapshotHeight = 0;
    int firstHeight = 0;            //!< first block for ballots
    int endHeight = 0;              //!< last block for ballots
    int finalHeight = 0;
    int quorum = 0;                 //!< 1/10000
    int threshold = 0;              //!< 1/10000
    QString documentHash;
    QString error;                  //!< of an invalid one
    bool fOrphaned = false;
    bool fPruned = false;           //!< this node no longer has the blocks that a count needs
    bool fMine = false;             //!< the wallet holds the asset or its owner token

    State stateAt(int tip) const
    {
        if (fOrphaned)
            return Orphaned;
        if (height < 0)
            return Unconfirmed;
        if (!error.isEmpty())
            return Invalid;
        if (tip + 1 < firstHeight)
            return NotOpen;
        if (tip < endHeight)
            return Open;
        return tip < finalHeight ? Closing : Final;
    }
    /** The choices of a ballot */
    static const quint16 ABSTAIN = 0xffff;
    quint16 abstain() const { return fApproval ? 0 : ABSTAIN; }
    bool chooses(quint16 choice, int option) const { return fApproval ? (choice >> option) & 1 : choice == option; }
};

/** What an address of the wallet held at the snapshot. */
struct VoteAddress
{
    enum Kind {
        CanVote,
        Frozen,
        WatchOnly,      //!< the wallet can't sign for it
        NoVote          //!< a burn address
    };
    QString address;
    qint64 amount = 0;
    Kind kind = CanVote;
};

/** A ballot that the wallet sent. */
struct OwnBallot
{
    QString txid;
    int height = -1;                //!< -1 if it is not in a block
    quint16 choice = 0;
    QStringList addresses;
};

/** The votes of the wallet in a proposal. */
struct VoteWeights
{
    enum Reason {
        None,           //!< there is weight
        AllFrozen,
        WatchOnlyWallet,
        SentBefore,     //!< it held some earlier, but not at the snapshot
        ReceivedLater,  //!< it holds some now, but did not at the snapshot
        NeverHeld
    };
    QString proposal;
    QString snapshotBlock;
    qint64 weight = 0;
    qint64 frozen = 0;
    qint64 eligible = 0;            //!< of all holders
    Reason reason = NeverHeld;
    bool fSentSince = false;        //!< the wallet holds none now; its ballots count all the same
    QList<VoteAddress> addresses;
    QList<OwnBallot> ballots;       //!< the last one of an address counts
};

/** How a ballot was counted. */
struct CountedBallot
{
    QString address;
    quint16 choice = 0;
    qint64 weight = 0;
    QString id;                     //!< transaction, or sequence number of a signed ballot
    int height = 0;
    QString status;                 //!< as the RPCs say it
};

/** A count of a proposal. */
struct VoteCount
{
    QString proposal;
    bool fFinal = false;
    bool fAudit = false;            //!< everything was read again, nothing was taken from an earlier count
    int countedThrough = 0;
    QString tipHash;
    QString snapshotBlock;
    qint64 total = 0;
    qint64 eligible = 0;
    qint64 frozen = 0;
    QList<qint64> options;
    QList<bool> passed;
    qint64 abstained = 0;
    qint64 cast = 0;
    int voters = 0;
    bool fQuorum = false;
    int winner = -1;
    bool fPassed = false;
    QString tallyHash;
    QString text;
    QList<CountedBallot> ballots;
};

/** What the form for a new proposal holds. */
struct ProposalDraft
{
    QString asset;
    QString documentHash;
    int options = 2;
    bool fApproval = false;
    bool fSigned = false;
    bool fOfficial = false;
    int snapshotHeight = 0;         //!< 0: the block that is the newest when it is sent
    int length = 0;                 //!< blocks in which ballots count
    int quorum = 0;
    int threshold = 0;
};

/** Transactions that were prepared for sending, with their fee. */
class PendingVote
{
public:
    virtual ~PendingVote() {}

    qint64 fee = 0;
    bool fEstimated = false;        //!< the fee is an estimate
    int transactions = 1;
    qint64 funding = 0;             //!< what is paid to addresses of the wallet that have no coins
    qint64 weight = 0;              //!< of the ballots
    int snapshotHeight = 0;         //!< of the proposal
    int firstHeight = 0;
    int endHeight = 0;
    int finalHeight = 0;
};

/** A vote token BASE^PART (consensus votes, deployment vote_tokens), without types of the core. */
struct TokenVote
{
    QString name;                   //!< BASE^PART
    QString source;                 //!< BASE, $BASE, BASE# or &BASE
    QString state;                  //!< before_snapshot, open, expired, pruned (as the RPCs say it)
    QString documentHash;
    int options = 2;
    int units = 0;
    int registrationHeight = 0;
    int snapshotHeight = 0;
    int endHeight = 0;              //!< last block in which tokens can be claimed, moved or cast
    int finalHeight = 0;
    int quorum = 0;                 //!< 1/10000
    int threshold = 0;
    qint64 minted = 0;
    QList<qint64> tallies;          //!< votes per option, as every node counts them
    QStringList tallyAddresses;
    qint64 held = 0;                //!< tokens of this wallet, not cast
    qint64 credited = 0;            //!< rights of the wallet's holders from snapshot coins spent since
    qint64 claimed = 0;
    qint64 claimable = 0;           //!< what a claim could mint now
    bool fOwner = false;            //!< the wallet holds BASE!

    qint64 cast() const { qint64 n = 0; for (qint64 t : tallies) n += t; return n; }
};

/** Where the deployment vote_tokens stands (BIP9, as getblockchaininfo says it) */
struct TokenVoteActivation
{
    QString state;                  //!< defined, started, locked_in, active, failed; empty if unknown
    int bit = 17;
    qint64 startTime = 0;           //!< median time from which blocks may signal
    qint64 timeout = 0;
    int period = 0;                 //!< blocks per signalling window
    int threshold = 0;              //!< signalling blocks needed in a window
    int elapsed = 0;                //!< blocks of the current window so far
    int count = 0;                  //!< signalling blocks among them
    int sinceHeight = 0;            //!< first block of the current state
    int lockedInPeriods = 1;        //!< windows from the lock-in to the activation
    bool fAssetsV2Active = false;   //!< vote tokens need assets_v2 as well

    bool active() const { return state == "active" && fAssetsV2Active; }
    int activationHeight() const { return sinceHeight + period * lockedInPeriods; }
};

/** What the form for a new vote token holds. */
/** The count of a vote token against its snapshot, as getvotetokentally with_snapshot tells it */
struct TokenVoteResult
{
    QString name;
    qint64 minted = 0;
    qint64 cast = 0;
    qint64 eligibleSupply = 0;      //!< source units after the snapshot block that can vote
    qint64 eligibleVotes = 0;       //!< the vote tokens they are worth
    qint64 frozenSupply = 0;
    int winner = -1;                //!< -1: none
    bool fFinal = false;
    bool fQuorumMet = false;
    bool fPassed = false;
    QString tallyHash;
};

struct TokenVoteDraft
{
    QString source;
    QString part;
    QString documentHash;           //!< IPFS hash (Qm...) or txid, may be empty
    int options = 2;
    int snapshotHeight = 0;         //!< 0: the block with the registration
    int length = 43200;             //!< blocks from the snapshot to the end
    int quorum = 1000;
    int threshold = 5000;
};

/**
 * What the voting page needs from the core and the wallet. The page and its models only know this interface, so they can
 * be tested without a node, and are the same on every chain.
 */
class VotingBackend : public QObject
{
    Q_OBJECT

public:
    explicit VotingBackend(QObject* parent = nullptr) : QObject(parent) {}

    /** Whether voting can be used */
    virtual AssetFeatureStatus status() const = 0;
    virtual bool isSyncing() const = 0;
    /** The height of the newest block */
    virtual int tipHeight() const = 0;

    /** The proposals that were found */
    virtual QList<VoteProposal> proposals() const = 0;
    /** The first block that was searched, -1 if none was */
    virtual int searchedFrom() const = 0;
    /** The assets in the wallet whose holders can vote, and whether it holds their owner token */
    virtual QStringList votableAssets() const = 0;
    virtual bool ownsToken(const QString& asset) const = 0;
    /** False if the block of the count was replaced, so that it has to be made again */
    virtual bool isCurrent(const VoteCount& count) const = 0;
    virtual bool isCurrent(const VoteWeights& weights) const = 0;

    /** Work in the background, one at a time. Returns false if there is work already. */
    virtual bool startSearch(int fromHeight) = 0;                                           //!< reads blocks
    virtual bool startLookup(const QString& txid, int height) = 0;                          //!< height < 0 if it isn't known
    virtual bool startWeights(const VoteProposal& proposal) = 0;                            //!< reads the chain state
    virtual bool startCount(const VoteProposal& proposal, const QString& ballots, bool fAudit) = 0;
    virtual void cancelWork() = 0;
    virtual bool isWorking() const = 0;

    virtual bool isWalletLocked() const = 0;
    /** Ask for the passphrase if it is needed. The wallet stays unlocked as long as the result lives; null if it was cancelled. */
    virtual std::shared_ptr<void> unlockWallet() = 0;
    /** The weights have to be worked out before */
    virtual std::unique_ptr<PendingVote> prepareBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& error) = 0;
    virtual std::unique_ptr<PendingVote> prepareProposal(const ProposalDraft& draft, QString& error) = 0;
    virtual bool send(PendingVote& pending, QStringList& txids, QString& error) = 0;
    /** Signed ballots, as text. The wallet must be unlocked. */
    virtual bool signBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& ballots, QString& error) = 0;

    /** Vote tokens (consensus votes). The defaults say "not available", so a backend may leave them out. */
    virtual bool tokenVotesActive() const { return false; }
    virtual TokenVoteActivation tokenVoteActivation() const { return TokenVoteActivation(); }
    virtual QList<TokenVote> tokenVotes() const { return QList<TokenVote>(); }
    /** Sources whose owner token the wallet holds: it can register a vote on them */
    virtual QStringList tokenVoteSources() const { return QStringList(); }
    virtual bool issueTokenVote(const TokenVoteDraft& draft, QString& txid, QString& error) { error = tr("Vote tokens aren't available"); return false; }
    virtual bool claimTokens(const QString& name, QString& txid, qint64& minted, QString& error) { error = tr("Vote tokens aren't available"); return false; }
    /** amount 0: everything the wallet holds and can claim */
    /** Count a vote token against its snapshot in the background (a pass over the chain state); tokenResultFinished tells it */
    virtual bool startTokenResult(const QString& name) { Q_UNUSED(name); return false; }
    virtual bool castTokens(const QString& name, int option, qint64 amount, QString& txid, QString& error) { error = tr("Vote tokens aren't available"); return false; }
    virtual bool delegateTokens(const QString& name, const QString& address, qint64 amount, QString& txid, QString& error) { error = tr("Vote tokens aren't available"); return false; }

    virtual QString formatAmount(qint64 amount) const = 0;
    /** Address of the IPFS viewer of the user, with %s for the hash */
    virtual QString gatewayUrl() const = 0;

Q_SIGNALS:
    void statusChanged();
    /** Proposals, or the chain they are in */
    void proposalsChanged();
    void walletChanged();
    void workProgress(int percent);
    /** error is empty on success */
    void searchFinished(int found, const QString& error);
    void lookupFinished(const QString& txid, const QString& error);
    void weightsFinished(const VoteWeights& weights, const QString& error);
    void countFinished(const VoteCount& count, const QString& error);
    void tokenResultFinished(const TokenVoteResult& result, const QString& error);
};

#endif // RAVEN_QT_VOTINGBACKEND_H
