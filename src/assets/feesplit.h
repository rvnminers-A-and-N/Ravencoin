// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// fee_split: asset fees split between burn, a future-miner pool and a governed community fund.
// See docs/proposals/fee-split.md.

#ifndef RAVEN_ASSETS_FEESPLIT_H
#define RAVEN_ASSETS_FEESPLIT_H

#include <amount.h>
#include <consensus/params.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <serialize.h>
#include <uint256.h>

#include <map>
#include <string>
#include <vector>

class CBlock;
class CBlockIndex;
class Coin;
class UniValue;

/* Payload (section 6): OP_RETURN <push "FND" 01 op fields> */
static const unsigned char FUND_MAGIC[3] = {0x46, 0x4e, 0x44};
static const uint8_t FUND_VERSION = 1;

enum FundOp : uint8_t {
    FUND_OP_PROPOSE = 1,
    FUND_OP_BALLOT = 2,
    FUND_OP_EXECUTE = 3,
    FUND_OP_VETO = 4,
    FUND_OP_DONATE = 5,
};

enum FundChoice : uint8_t { FUND_YES = 0, FUND_NO = 1, FUND_ABSTAIN = 2 };
enum FundTarget : uint8_t { FUND_TARGET_POOL = 0, FUND_TARGET_FUND = 1 };

static const size_t FUND_MAX_TITLE = 64;

/** Who votes on fund proposals (section 8). The proposal, tally, cap and execution code does not depend on it. */
enum class FundElectorate : uint8_t {
    COIN_AGE = 1,            //!< holders, by the value of coins created before the proposal and spent with a ballot
    COIN_AGE_MINER_VETO = 2, //!< COIN_AGE, plus a miner veto in the objection window (recommended, owner to confirm)
};

struct CFundPayload {
    uint8_t nOp = 0;
    CAmount nAmount = 0;     //!< PROPOSE, EXECUTE
    CScript payee;           //!< PROPOSE
    uint256 documentHash;    //!< PROPOSE
    std::string strTitle;    //!< PROPOSE
    uint256 proposal;        //!< BALLOT, EXECUTE, VETO
    uint8_t nChoice = 0;     //!< BALLOT
    uint8_t nTarget = 0;     //!< DONATE

    std::vector<unsigned char> Encode() const;
    bool Decode(const std::vector<unsigned char>& data, std::string& strReject);
    CScript GetScript() const;
    std::string OpName() const;
};

/** Is this script a fund payload (magic after OP_RETURN and one push), well-formed or not? */
bool IsFundPayloadScript(const CScript& script);
/** Decode a payload script; false (with the reason) if it is not one or is malformed */
bool FundPayloadFromScript(const CScript& script, CFundPayload& payload, std::string& strReject);
/** Index of the transaction's payload output, -1 if none, -2 if more than one or malformed (strReject set) */
int FindFundPayload(const CTransaction& tx, CFundPayload& payload, std::string& strReject);
/** Coin an EXECUTE takes from the fund (read from the payload, no context), else 0 */
CAmount FundClaimedRelease(const CTransaction& tx);

/** The pool and fund shares of a fee output of value nValue (4.3); the rest is burned */
void FeeSplitAmounts(const Consensus::Params& params, CAmount nValue, CAmount& nBurn, CAmount& nPool, CAmount& nFund);
/** Is this script the P2PKH script of one of the chain's fee burn addresses (4.1)? */
bool IsFeeBurnScript(const CScript& script);
/** The fee burn scripts of the chain (4.1) */
const std::vector<CScript>& FeeBurnScripts();
/** supply(h): the subsidy of blocks 1..h */
CAmount FeeSplitSupply(int nHeight, const Consensus::Params& params);
/** Pool payout of a block whose parent left the pool at nPool: ceil(nPool / N) */
CAmount FeePoolPayout(CAmount nPool, const Consensus::Params& params);

/** Global numbers of the split (section 9) */
struct CFeeSplitScalars {
    CAmount nPool = 0;
    CAmount nFund = 0;
    int32_t nCapPeriod = -1;
    CAmount nCapBase = 0;
    CAmount nSpent = 0;
    CAmount nFees = 0;
    CAmount nBurned = 0;
    CAmount nToPool = 0;
    CAmount nToFund = 0;
    CAmount nPoolPaid = 0;
    CAmount nPoolReturned = 0;
    CAmount nFundPaid = 0;
    CAmount nDeposits = 0;
    CAmount nDonationsPool = 0;
    CAmount nDonationsFund = 0;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nPool); READWRITE(nFund); READWRITE(nCapPeriod); READWRITE(nCapBase); READWRITE(nSpent);
        READWRITE(nFees); READWRITE(nBurned); READWRITE(nToPool); READWRITE(nToFund); READWRITE(nPoolPaid);
        READWRITE(nPoolReturned); READWRITE(nFundPaid); READWRITE(nDeposits); READWRITE(nDonationsPool);
        READWRITE(nDonationsFund);
    }
    bool operator==(const CFeeSplitScalars& o) const;
    bool operator!=(const CFeeSplitScalars& o) const { return !(*this == o); }
    CAmount Cap(const Consensus::Params& params) const;
};

enum class FundStatus { VOTING, REJECTED, OBJECTION, VETOED, PAYABLE, EXECUTED, EXPIRED };
std::string FundStatusName(FundStatus status);
bool FundStatusFromName(const std::string& strName, FundStatus& status);

struct CFundProposal {
    uint256 txid;
    int32_t nHeight = 0;
    CAmount nAmount = 0;
    CScript payee;
    uint256 documentHash;
    std::string strTitle;
    CAmount nDeposit = 0;
    CAmount nBase = 0;        //!< supply(nHeight - 1), the quorum base
    CAmount nYes = 0;
    CAmount nNo = 0;
    CAmount nAbstain = 0;
    int32_t nVetoes = 0;
    int32_t nLastVetoHeight = 0;
    int32_t nExecutedHeight = 0;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(txid); READWRITE(nHeight); READWRITE(nAmount); READWRITE(*(CScriptBase*)(&payee));
        READWRITE(documentHash); READWRITE(LIMITED_STRING(strTitle, FUND_MAX_TITLE)); READWRITE(nDeposit);
        READWRITE(nBase); READWRITE(nYes); READWRITE(nNo); READWRITE(nAbstain); READWRITE(nVetoes);
        READWRITE(nLastVetoHeight); READWRITE(nExecutedHeight);
    }
    bool operator==(const CFundProposal& o) const;

    int VoteEnd(const Consensus::Params& p) const { return nHeight + p.nFundVoteBlocks; }
    int ObjectionEnd(const Consensus::Params& p) const { return VoteEnd(p) + p.nFundObjectionBlocks; }
    int ExecuteEnd(const Consensus::Params& p) const { return ObjectionEnd(p) + p.nFundExecuteBlocks; }
    bool QuorumMet(const Consensus::Params& p) const;
    bool Passed(const Consensus::Params& p) const;
    int VetoesNeeded(const Consensus::Params& p) const;
    bool Vetoed(const Consensus::Params& p) const;
    //! Status for the block at height nHeight
    FundStatus Status(const Consensus::Params& p, int nHeight) const;
    bool IsOpen(const Consensus::Params& p, int nHeight) const;
};

/** Undo of one block: the scalars before it and the prior proposals it touched (FU-1) */
struct CFeeSplitBlockUndo {
    CFeeSplitScalars prior;
    std::vector<std::pair<uint256, std::pair<bool, CFundProposal>>> vProposals; //!< (txid, (existed, prior))

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(prior);
        READWRITE(vProposals);
    }
};

class CFeeSplitRegistry
{
public:
    CFeeSplitScalars scalars;
    std::map<uint256, CFundProposal> mapProposals;
    uint256 hashBestBlock;

    void ApplyUndo(const CFeeSplitBlockUndo& undo, const uint256& hashPrev);
    bool IsEmpty() const { return mapProposals.empty() && scalars == CFeeSplitScalars(); }
    uint256 StateHash() const;
};

extern CFeeSplitRegistry feeSplitRegistry;

/** Changes of a block or a transaction on top of a registry */
class CFeeSplitView
{
public:
    explicit CFeeSplitView(const CFeeSplitRegistry* pbase) : base(pbase), scalars(pbase ? pbase->scalars : CFeeSplitScalars()) {}
    CFeeSplitScalars scalars;
    bool GetProposal(const uint256& txid, CFundProposal& p) const;
    void SetProposal(const CFundProposal& p);
    int CountOpen(const Consensus::Params& params, int nHeight) const;
    void Commit(CFeeSplitRegistry& reg, CFeeSplitBlockUndo& undo) const;
    bool Changed() const { return !proposals.empty() || (base ? scalars != base->scalars : scalars != CFeeSplitScalars()); }

private:
    const CFeeSplitRegistry* base;
    std::map<uint256, CFundProposal> proposals;
    std::vector<uint256> vOrder;
};

/** Weight of a ballot transaction for proposal p in block nHeight under the chain's electorate (8.1) */
CAmount FundBallotWeight(const Consensus::Params& params, const CTransaction& tx, const std::vector<Coin>& vSpent, const CFundProposal& p, int nHeight);
/** Does a veto in block nHeight count for proposal p under the chain's electorate (8.1)? */
bool FundVetoCounts(const Consensus::Params& params, const CFundProposal& p, int nHeight);

/** Start of block nHeight: cap period (FG-9) and the pool payout (FP-1), taken from the pool. Returns the payout. */
CAmount FeeSplitBeginBlock(const Consensus::Params& params, int nHeight, CFeeSplitView& view);
/** The coinbase's vetoes (FG-6) */
bool FeeSplitProcessCoinbase(const Consensus::Params& params, const CTransaction& tx, int nHeight, CFeeSplitView& view, std::string& strReject);
/** One non-coinbase transaction: FB spends (FS-3), fee outputs (FS-1), payloads (section 7). vSpent: its spent coins. */
bool FeeSplitProcessTx(const Consensus::Params& params, const CTransaction& tx, const std::vector<Coin>& vSpent, int nHeight, CFeeSplitView& view, std::string& strReject);
/** End of block: an unclaimed payout goes back to the pool (FP-2). nLimit includes the payout. */
void FeeSplitEndBlock(CAmount nPayout, CAmount nLimit, CAmount nCoinbaseValue, CFeeSplitView& view);
/** Does the transaction matter to fee_split (payload, fee output; FB spends are checked for every transaction)? */
bool IsFeeSplitRelevantTx(const CTransaction& tx);
bool TxHasFundPayload(const CTransaction& tx);

/** ConnectBlock's fee total of a block, so that ConnectTip need not read the undo data back (FP-2) */
void FeeSplitNoteBlockFees(const uint256& hash, CAmount nFees);

/** Registry upkeep, as the vault registry (FU-2) */
bool FeeSplitConnectBlock(const CBlock& block, const CBlockIndex* pindex);
bool FeeSplitDisconnectBlock(const CBlockIndex* pindex);
bool FeeSplitRegistryAt(const CBlockIndex* pindex, CFeeSplitRegistry& registry);
bool FeeSplitLoad();

/** Next-block view for the mempool, RPC and the miner (cs_main held): state at the tip */
bool FeeSplitCheckTxNextBlock(const CTransaction& tx, const std::vector<Coin>& vSpent, std::string& strReject);
CAmount FeeSplitNextPayout();
/** Remove mempool transactions that no longer pass against the new tip (FM-4); cs_main held */
void FeeSplitRemoveInvalidFromMempool();

/** Miner vetoes of this node (-fundveto, setfundveto) */
void SetFundVeto(const uint256& txid, bool fVeto);
std::vector<uint256> GetFundVetoes();
/** Veto outputs for a block at nHeight built on the tip */
std::vector<CTxOut> FundVetoOutputs(int nHeight);

/** JSON */
UniValue FundProposalToJSON(const CFundProposal& p, int nHeight);
UniValue FundPayloadToJSON(const CFundPayload& payload);

#endif // RAVEN_ASSETS_FEESPLIT_H
