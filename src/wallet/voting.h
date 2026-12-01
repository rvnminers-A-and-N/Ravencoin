// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_WALLET_VOTING_H
#define RAVEN_WALLET_VOTING_H

#include "assets/voting.h"
#include "wallet/wallet.h"

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

/** What a wallet does in asset holder votes, for the RPCs and the GUI. Errors have an RPC error code. */
namespace voting {

static const uint16_t DEFAULT_QUORUM = 1000;
static const uint16_t DEFAULT_THRESHOLD = 5000;
static const int DEFAULT_LENGTH = 43200;

typedef std::pair<int, std::string> VoteError;

/** A transaction that was made, but not sent yet */
struct VoteTransaction
{
    CWalletTx wtx;
    CReserveKey reservekey;
    CAmount nFee;
    std::vector<Holder> holders; //!< whose ballots are in it

    explicit VoteTransaction(CWallet* pwallet) : reservekey(pwallet), nFee(0) {}
};

/** Whether the proposal could be made in the next block */
bool CheckNewProposal(const Proposal& proposal, VoteError& error);
/** The wallet must be unlocked. fOfficial: moves the owner token (to where it is) */
bool CreateProposal(CWallet* pwallet, const Proposal& proposal, bool fOfficial, VoteTransaction& tx, VoteError& error);
bool SendVoteTransaction(CWallet* pwallet, VoteTransaction& tx, VoteError& error);

/** An address of the wallet that held the asset at the snapshot */
struct WalletVoter
{
    Holder holder;
    CAmount nAmount;
    bool fFrozen;
    bool fSpendable;    //!< the wallet can sign for it

    WalletVoter() : nAmount(0), fFrozen(false), fSpendable(false) {}
};

/** What the wallet can say in a vote */
struct WalletVotes
{
    std::vector<WalletVoter> voters;
    CAmount nWeight;    //!< of those that can vote
    bool fHeldBefore;   //!< if none held it: had some up to the snapshot, and had sent it on
    bool fHoldsNow;     //!< has some now

    WalletVotes() : nWeight(0), fHeldBefore(false), fHoldsNow(false) {}
};
WalletVotes GetWalletVotes(CWallet* pwallet, const std::string& strAsset, const Snapshot& snapshot);

/** A ballot transaction of the wallet */
struct WalletBallot
{
    uint256 txid;
    int nHeight;    //!< -1 if it is not in a block
    int64_t nTime;
    uint16_t nChoice;
    std::set<Holder> holders;

    WalletBallot() : nHeight(-1), nTime(0), nChoice(0) {}
};
/** Those that are in the chain or on their way, in the order in which they count */
std::vector<WalletBallot> GetWalletBallots(CWallet* pwallet, const uint256& proposal);

/** Keeps coins out of coin selection for as long as it lives */
class CoinLocker
{
public:
    explicit CoinLocker(CWallet* pwalletIn) : pwallet(pwalletIn) {}
    ~CoinLocker();
    CoinLocker(const CoinLocker&) = delete;
    CoinLocker& operator=(const CoinLocker&) = delete;
    void Lock(const COutPoint& outpoint);

private:
    CWallet* pwallet;
    std::vector<COutPoint> locked;
};

/**
 * The ballots of some holders, ready to be sent. Its coins can't be used for
 * anything else as long as it lives.
 *
 * A holder without a coin has to be paid one first. The ballots can only be made
 * after that payment, so the fee is an estimate then.
 */
struct BallotPlan
{
    CWallet* pwallet;
    ProposalRecord record;
    uint256 hashSnapshot;
    uint16_t nChoice;
    std::map<Holder, CAmount> voters;
    std::map<Holder, COutPoint> coins;
    CAmount nWeight;
    std::unique_ptr<VoteTransaction> funding;   //!< null if every holder has a coin
    CAmount nFunding;                           //!< what it pays to the holders; stays in the wallet
    std::vector<std::unique_ptr<VoteTransaction> > ballots; //!< empty until they can be made
    size_t nTransactions;                       //!< the payment and the ballots
    CAmount nFee;                               //!< of all of them
    bool fEstimated;
    CoinLocker locker;

    explicit BallotPlan(CWallet* pwalletIn) : pwallet(pwalletIn), nChoice(0), nWeight(0), nFunding(0), nTransactions(0), nFee(0), fEstimated(false), locker(pwalletIn) {}
};

/** wanted: vote with these, or with all if it is empty. The wallet must be unlocked. */
bool PrepareBallots(BallotPlan& plan, const ProposalRecord& record, const Snapshot& snapshot, uint16_t nChoice, const std::set<Holder>& wanted, VoteError& error);
/** Sends them, the payment first. If it fails, what was sent before stays: see ballots and funding. nSent: ballots that were sent. */
bool SendBallots(BallotPlan& plan, size_t& nSent, VoteError& error);

/** Signs a ballot with the keys of the wallet, which must be unlocked */
bool SignBallot(CWallet* pwallet, const ProposalRecord& record, const uint256& hashSnapshot, const std::string& strAddress, uint16_t nChoice, uint32_t nSequence, SignedBallot& ballot, VoteError& error);

} // namespace voting

#endif // RAVEN_WALLET_VOTING_H
