// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_ASSETS_VOTING_H
#define RAVEN_ASSETS_VOTING_H

#include "amount.h"
#include "primitives/transaction.h"
#include "script/script.h"
#include "script/standard.h"
#include "uint256.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class CBlockIndex;

/**
 * Asset holder votes, versions 1 and 2. See doc/asset-voting.md for the formats and
 * the counting rules.
 *
 * Nothing in here is part of consensus. Proposals and ballots are ordinary
 * OP_RETURN outputs (or signed messages), and the result is a function of the
 * block chain that any node can compute again.
 */
namespace voting {

static const unsigned char PAYLOAD_VERSION = 1;
/** Version 2: version 1 plus token-controlled (P2AH) holders. Needs assets_v2. doc/asset-voting.md, section 10. */
static const unsigned char PAYLOAD_VERSION_TOKEN_CONTROLLED = 2;
static const unsigned char MAX_PAYLOAD_VERSION = 2;
static const unsigned char TYPE_PROPOSAL = 1;
static const unsigned char TYPE_BALLOT = 2;

/** Largest payload that fits a standard data carrier output */
static const size_t MAX_PAYLOAD_SIZE = 80;
static const size_t PROPOSAL_HEADER_SIZE = 49;
static const size_t BALLOT_SIZE = 46;

/** Blocks between the later of proposal and snapshot and the first ballot, and
 *  between the last ballot and a final result. Equal to the depth the network
 *  does not reorganise past. Part of the format, -maxreorg does not change it. */
static const int VOTE_MATURITY = 60;
/** Longest voting window, and largest distance between proposal and snapshot */
static const int MAX_VOTE_SPAN = 525600;

static const uint16_t BASIS_POINTS = 10000;
/** Abstain, for a single choice ballot. An approval ballot abstains with 0. */
static const uint16_t CHOICE_ABSTAIN = 0xffff;

/** Is told the percentage that is done; returns false to stop. The work then fails with VOTE_CANCELLED. */
typedef std::function<bool(int)> VoteProgress;
extern const std::string VOTE_CANCELLED;

/** The key or script hash that holds an asset output */
struct Holder
{
    enum Type : unsigned char { OTHER = 0, KEY = 1, SCRIPT = 2, AUTH = 3 }; //!< AUTH: token-controlled (P2AH), version 2 only
    unsigned char type;
    uint160 hash;

    Holder() : type(OTHER) {}
    Holder(unsigned char t, const uint160& h) : type(t), hash(h) {}

    bool operator<(const Holder& o) const { return type != o.type ? type < o.type : hash < o.hash; }
    bool operator==(const Holder& o) const { return type == o.type && hash == o.hash; }

    std::string ToString() const;
    static bool FromAddress(const std::string& strAddress, Holder& holder);
};

struct Proposal
{
    unsigned char nVersion;     //!< payload version, 1 or 2
    unsigned char nOptions;     //!< 2 to 16
    bool fApproval;             //!< true: any number of options per ballot; false: one
    bool fSignedBallots;        //!< true: ballots are signed messages; false: transactions
    uint32_t nSnapshotHeight;
    uint32_t nEndHeight;
    uint16_t nQuorum;           //!< basis points of the eligible supply
    uint16_t nThreshold;        //!< basis points of the weight that did not abstain
    std::vector<unsigned char> vchDocHash; //!< SHA256 of the document, 32 bytes
    std::string strAsset;

    Proposal() : nVersion(PAYLOAD_VERSION), nOptions(2), fApproval(false), fSignedBallots(false), nSnapshotHeight(0), nEndHeight(0),
                 nQuorum(0), nThreshold(0), vchDocHash(32, 0) {}

    bool IsValid(std::string& strError) const;
    bool IsChoiceValid(uint16_t nChoice) const;
    bool IsAbstain(uint16_t nChoice) const { return fApproval ? nChoice == 0 : nChoice == CHOICE_ABSTAIN; }
    bool Approves(uint16_t nChoice, int nOption) const;
};

struct Ballot
{
    unsigned char nVersion;     //!< the version of its proposal
    uint256 proposal;
    std::vector<unsigned char> vchSnapshot; //!< first 8 bytes of the snapshot block hash
    uint16_t nChoice;

    Ballot() : nVersion(PAYLOAD_VERSION), vchSnapshot(8, 0), nChoice(0) {}
};

/** Payload and script encoding */
bool IsVotableAsset(const std::string& strAsset);
/** The owner token whose holder makes official proposals, empty if there is none */
std::string GetOwnerToken(const std::string& strAsset);
bool MatchesAsset(const std::string& strVoteAsset, const std::string& strName);
std::vector<unsigned char> EncodeProposal(const Proposal& proposal);
std::vector<unsigned char> EncodeBallot(const Ballot& ballot);
bool DecodeProposal(const std::vector<unsigned char>& payload, Proposal& proposal, std::string& strError);
bool DecodeBallot(const std::vector<unsigned char>& payload, Ballot& ballot, std::string& strError);
CScript GetVoteScript(const std::vector<unsigned char>& payload);
/** The payload of a vote output, if the script is exactly OP_RETURN and one minimal push that starts like one */
bool GetVotePayload(const CScript& script, std::vector<unsigned char>& payload);
std::vector<unsigned char> SnapshotTag(const uint256& hashBlock);

/**
 * An output that a transaction spends. fAssetsV2: it was made in a block with assets_v2 (IsAssetsV2Coin in coins.h),
 * which decides what its script is.
 */
struct SpentOutput
{
    CTxOut out;
    bool fAssetsV2;

    SpentOutput() : fAssetsV2(false) {}
    SpentOutput(const CTxOut& outIn, bool fAssetsV2In) : out(outIn), fAssetsV2(fAssetsV2In) {}
};

/**
 * Asset outputs and their holders. fAssetsV2 says whether the output was made in a block with assets_v2: only then
 * is an asset behind a P2SH script one on Ravencoin, and are the records with letters Q and R read. nVersion is
 * the payload version of the vote: from 2 on such an output on the P2AH base has a token-controlled holder.
 */
bool GetAssetFromScript(const CScript& script, bool fAssetsV2, unsigned char nVersion, Holder& holder, std::string& strName, CAmount& nAmount);
/** The holder of any output, asset or not */
Holder GetScriptHolder(const CScript& script, bool fAssetsV2, unsigned char nVersion);
/** Whether every signature in an input covers the whole transaction, and there is at least one */
bool IsInputSignedAll(const CTxIn& txin);
/**
 * The holders that authorised a transaction. prevouts are the outputs its inputs spend. A token-controlled holder
 * (version 2) authorised it if one of its outputs is spent: consensus let that be only with its tokens moving.
 */
std::set<Holder> GetSigningHolders(const CTransaction& tx, const std::vector<SpentOutput>& prevouts, unsigned char nVersion);

/** Signed ballots */
std::string GetBallotMessage(const uint256& proposal, const uint256& hashSnapshot, const std::string& strAddress, uint16_t nChoice, uint32_t nSequence);
uint256 GetMessageHash(const std::string& strMessage);
bool RecoverSigner(const std::string& strMessage, const std::string& strSignature, CKeyID& keyid);

struct SignedBallot
{
    std::string strAddress;
    uint16_t nChoice;
    uint32_t nSequence;
    std::vector<std::string> vSignatures;   //!< base64, as signmessage makes them
    std::vector<unsigned char> vchRedeemScript; //!< for a script holder

    SignedBallot() : nChoice(0), nSequence(0) {}
};

/** Checks the signatures of one ballot. A script holder needs a standard multisig redeem script. */
bool VerifySignedBallot(const SignedBallot& ballot, const uint256& proposal, const uint256& hashSnapshot, Holder& holder, std::string& strError);
/** Joins partial ballots: those for the same address, choice and sequence share their signatures */
std::vector<SignedBallot> MergeSignedBallots(const std::vector<SignedBallot>& ballots);

/** A freeze or unfreeze of a restricted asset */
struct FreezeChange
{
    std::string strAsset;
    Holder holder;  //!< OTHER for a global change
    bool fFreeze;

    FreezeChange() : fFreeze(false) {}
};

/**
 * Reads an address or global freeze output. fAssetsV2: it is in a block with assets_v2, where the typed forms for
 * script-hash and token-controlled holders exist.
 */
bool GetFreezeFromScript(const CScript& script, bool fAssetsV2, FreezeChange& change);

/** What is frozen of one restricted asset */
struct FreezeState
{
    std::set<Holder> holders;
    bool fGlobal;

    FreezeState() : fGlobal(false) {}

    /**
     * Goes back over one block. Consensus checks every change against the state
     * of the parent block, so all changes of one holder in a block are the same,
     * and the state before is the opposite. Fails if the changes don't fit.
     */
    bool UndoBlock(const std::vector<FreezeChange>& changes, std::string& strError);
};

/** Who holds the asset after one block */
struct Snapshot
{
    unsigned char nVersion; //!< payload version it was made for: who is a holder
    int nHeight;
    uint256 hashBlock;
    std::map<Holder, CAmount> holders;
    CAmount nTotal;     //!< everything, burned and unreadable outputs included
    CAmount nEligible;  //!< what has a holder that can vote
    CAmount nFrozen;    //!< what could vote if it was not frozen
    FreezeState freezes;

    Snapshot() : nVersion(PAYLOAD_VERSION), nHeight(0), nTotal(0), nEligible(0), nFrozen(0) {}
    void Finish();      //!< drops empty holders and fills the totals
    bool IsFrozen(const Holder& holder) const { return freezes.fGlobal || freezes.holders.count(holder); }
    bool IsEligible(const Holder& holder) const;
    /** Holds something that could vote if it was not frozen */
    bool HasFrozen(const Holder& holder) const;
    CAmount GetWeight(const Holder& holder) const;
    std::vector<unsigned char> GetHash() const; //!< SHA256 of the sorted list of eligible holders
};

/**
 * Computes the holders of an asset after block pindex: the asset outputs in the
 * chain state, with the blocks after pindex undone. Needs no index, and works
 * for any height whose later blocks have not been pruned. Freezes of a
 * restricted asset are taken back in the same way.
 */
bool ComputeSnapshot(const std::string& strAsset, const CBlockIndex* pindex, unsigned char nVersion, Snapshot& snapshot, std::string& strError, const VoteProgress& progress = VoteProgress());

/**
 * The same, but the last few are kept, as they never change. One is computed at
 * a time. fAgain: compute it even if it is there. Null if it failed.
 */
std::shared_ptr<const Snapshot> GetSnapshot(const std::string& strAsset, const CBlockIndex* pindex, unsigned char nVersion, std::string& strError, const VoteProgress& progress = VoteProgress(), bool fAgain = false);

struct ProposalRecord
{
    uint256 txid;
    Proposal proposal;
    int nHeight;
    uint256 hashBlock;
    bool fOfficial; //!< the transaction moved the owner token of the asset

    ProposalRecord() : nHeight(0), fOfficial(false) {}

    int GetFirstHeight() const;
    bool IsInWindow(std::string& strError) const;
};

/** The payload version that a new proposal gets: 2 once assets_v2 is active for the next block, else 1 */
unsigned char GetDefaultVersion();
/** Whether a proposal of this version counts in a block. pindexPrev is the block's parent. */
bool IsVersionActive(unsigned char nVersion, const CBlockIndex* pindexPrev);

/** Finds a proposal in the active chain. nHeight < 0 if it isn't known. */
bool LoadProposal(const uint256& txid, int nHeight, ProposalRecord& record, std::string& strError);
/** All proposals in a range of blocks, for one asset or (empty name) all */
bool FindProposals(const std::string& strAsset, int nFrom, int nTo, std::vector<ProposalRecord>& records, std::string& strError, const VoteProgress& progress = VoteProgress());

/** How one holder's ballot was treated */
struct CountedVote
{
    Holder holder;
    uint16_t nChoice;
    CAmount nWeight;
    std::string strId;      //!< txid, or sequence number of a signed ballot
    int nHeight;            //!< 0 for a signed ballot
    std::string strStatus;  //!< counted, superseded, no-weight, frozen, conflict or a reason for refusal

    CountedVote() : nChoice(0), nWeight(0), nHeight(0) {}
};

struct Tally
{
    std::vector<CAmount> vOptions;
    CAmount nAbstain;
    CAmount nCast;      //!< all counted weight
    int nVotes;         //!< counted holders
    bool fQuorum;
    int nWinner;        //!< -1 if none
    bool fPassed;
    std::vector<bool> vPassed; //!< per option, quorum and threshold
    std::vector<CountedVote> vVotes; //!< everything seen, in the order it was seen

    Tally() : nAbstain(0), nCast(0), nVotes(0), fQuorum(false), nWinner(-1), fPassed(false) {}
};

/** Ballots taken from the chain, in chain order; holder is OTHER for one that was refused as a whole. Those of blocks before nFrom are left out. */
bool CollectChainBallots(const ProposalRecord& record, const uint256& hashSnapshot, int nFrom, int nTip, std::vector<CountedVote>& votes, std::string& strError, const VoteProgress& progress = VoteProgress());
/** Checks signed ballots and applies the sequence rule */
std::vector<CountedVote> CollectSignedBallots(const ProposalRecord& record, const uint256& hashSnapshot, const std::vector<SignedBallot>& ballots);

/** The count itself, without any access to the chain */
Tally CountVotes(const Proposal& proposal, const Snapshot& snapshot, const std::vector<CountedVote>& votes);
/** The text whose SHA256 identifies a result */
std::string GetTallyText(const std::string& strGenesis, const ProposalRecord& record, const Snapshot& snapshot, const Tally& tally);
std::vector<unsigned char> GetTallyHash(const std::string& strText);

/** A count of the active chain */
struct Count
{
    ProposalRecord record;
    std::shared_ptr<const Snapshot> snapshot;
    Tally tally;
    std::string strText;
    bool fFinal;
    int nTip;
    uint256 hashTip;

    Count() : fFinal(false), nTip(0) {}
};

/** The ballots of the blocks that were read for an earlier count of the same proposal */
struct BallotCache
{
    uint256 proposal;
    uint256 hashProposalBlock;
    uint256 hashSnapshot;
    uint256 hashBlock;  //!< the last block that was read
    std::vector<CountedVote> votes;
};

/** Counts a vote. With a cache, only the blocks after those in it are read. fAgain: take nothing from an earlier count. */
bool CountVote(const ProposalRecord& record, const std::vector<SignedBallot>& ballots, Count& count, std::string& strError, const VoteProgress& progress = VoteProgress(), BallotCache* cache = nullptr, bool fAgain = false);

} // namespace voting

#endif // RAVEN_ASSETS_VOTING_H
