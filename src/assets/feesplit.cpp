// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// fee_split: asset fees split between burn, a future-miner pool and a governed community fund.
// See docs/proposals/fee-split.md.

#include <assets/feesplit.h>

#include <arith_uint256.h>
#include <assets/assetdb.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <core_io.h>
#include <crypto/common.h>
#include <hash.h>
#include <primitives/block.h>
#include <script/standard.h>
#include <streams.h>
#include <txmempool.h>
#include <undo.h>
#include <univalue.h>
#include <util.h>
#include <utilmoneystr.h>
#include <utilstrencodings.h>
#include <validation.h>

#include <algorithm>
#include <mutex>
#include <set>

CFeeSplitRegistry feeSplitRegistry;

//! Asset DB keys: scalars, proposals, per-block undo, the last block applied
static const char FEESPLIT_FLAG = 'X';
static const char FEESPLIT_PROPOSAL_FLAG = 'x';
static const char FEESPLIT_UNDO_FLAG = 'w';
static const char FEESPLIT_BEST_BLOCK_FLAG = 'e';

bool FeeSplitReadUndo(CBlockUndo& blockundo, const CDiskBlockPos& pos, const uint256& hashBlock); // validation.cpp

/* ---------------------------------------------------------------------------------------------------------------- */
/* Arithmetic                                                                                                         */

namespace {
//! floor(a × bps / 10000) for 0 <= a <= MAX_MONEY, 0 <= bps <= 10000, without overflow
CAmount MulBps(CAmount a, int64_t bps)
{
    return (a / 10000) * bps + (a % 10000) * bps / 10000;
}

arith_uint256 U(CAmount a) { return arith_uint256((uint64_t)(a < 0 ? 0 : a)); }

void PutI64(std::vector<unsigned char>& v, int64_t x) { uint64_t u = (uint64_t)x; for (int i = 0; i < 8; i++) v.push_back((u >> (8 * i)) & 0xff); }

struct Reader {
    const unsigned char* p;
    const unsigned char* end;
    bool ok = true;
    bool Need(size_t n) { if (!ok || (size_t)(end - p) < n) ok = false; return ok; }
    uint8_t U8() { if (!Need(1)) return 0; return *p++; }
    int64_t I64() { if (!Need(8)) return 0; int64_t x = (int64_t)ReadLE64(p); p += 8; return x; }
    std::string Str() { uint8_t n = U8(); if (!Need(n)) return std::string(); std::string s((const char*)p, n); p += n; return s; }
    uint256 Hash() { uint256 h; if (!Need(32)) return h; memcpy(h.begin(), p, 32); p += 32; return h; }
};

bool Fail(std::string& strReject, const std::string& reason)
{
    strReject = reason;
    return false;
}

bool IsPayeeScript(const CScript& s)
{
    return s.IsPayToPublicKeyHash() || s.IsPayToScriptHash();
}

bool IsMinimalPush(const std::vector<unsigned char>& data, opcodetype op)
{
    if (data.size() <= 75) return op == data.size();
    if (data.size() <= 255) return op == OP_PUSHDATA1;
    return false;
}

//! OP_RETURN and exactly one push: its data
bool SingleReturnPush(const CScript& script, std::vector<unsigned char>& data, bool& fMinimal)
{
    if (script.size() < 2 || script[0] != OP_RETURN)
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype op;
    if (!script.GetOp(pc, op, data) || op > OP_PUSHDATA4 || pc != script.end())
        return false;
    fMinimal = IsMinimalPush(data, op);
    return true;
}
} // namespace

void FeeSplitAmounts(const Consensus::Params& params, CAmount nValue, CAmount& nBurn, CAmount& nPool, CAmount& nFund)
{
    if (nValue <= 0) {
        nBurn = nPool = nFund = 0;
        return;
    }
    nPool = MulBps(nValue, params.nFeeSplitPoolBps);
    nFund = MulBps(nValue, params.nFeeSplitFundBps);
    nBurn = nValue - nPool - nFund;
}

CAmount FeePoolPayout(CAmount nPool, const Consensus::Params& params)
{
    if (nPool <= 0 || params.nFeePoolReleaseBlocks <= 0)
        return 0;
    const CAmount n = params.nFeePoolReleaseBlocks;
    return nPool / n + (nPool % n ? 1 : 0);
}

CAmount FeeSplitSupply(int nHeight, const Consensus::Params& params)
{
    const int64_t nInterval = params.nSubsidyHalvingInterval;
    CAmount nSum = 0;
    for (int64_t nEra = 0; nInterval > 0; nEra++) {
        const int64_t nStart = std::max<int64_t>(1, nEra * nInterval);
        const int64_t nEnd = std::min<int64_t>(nHeight, (nEra + 1) * nInterval - 1);
        if (nStart > nEnd)
            break;
        const CAmount nSubsidy = GetBlockSubsidy((int)nStart, params);
        if (nSubsidy <= 0)
            break;
        nSum += (nEnd - nStart + 1) * nSubsidy;
    }
    return nSum;
}

const std::vector<CScript>& FeeBurnScripts()
{
    static std::mutex cs;
    static std::map<std::string, std::vector<CScript>> cache;
    std::lock_guard<std::mutex> lock(cs);
    const CChainParams& params = GetParams();
    auto it = cache.find(params.NetworkIDString());
    if (it != cache.end())
        return it->second;
    std::vector<CScript> v;
    for (const std::string& a : {params.IssueAssetBurnAddress(), params.ReissueAssetBurnAddress(), params.IssueSubAssetBurnAddress(),
                                 params.IssueUniqueAssetBurnAddress(), params.IssueMsgChannelAssetBurnAddress(),
                                 params.IssueQualifierAssetBurnAddress(), params.IssueSubQualifierAssetBurnAddress(),
                                 params.IssueRestrictedAssetBurnAddress(), params.AddNullQualifierTagBurnAddress(),
                                 params.IssueMineableAssetBurnAddress()}) {
        CTxDestination dest = DecodeDestination(a);
        if (IsValidDestination(dest))
            v.push_back(GetScriptForDestination(dest));
    }
    return cache.emplace(params.NetworkIDString(), v).first->second;
}

bool IsFeeBurnScript(const CScript& script)
{
    if (script.size() != 25 || !script.IsPayToPublicKeyHash())
        return false;
    for (const CScript& s : FeeBurnScripts())
        if (s == script)
            return true;
    return false;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Payload                                                                                                            */

std::vector<unsigned char> CFundPayload::Encode() const
{
    std::vector<unsigned char> v(FUND_MAGIC, FUND_MAGIC + 3);
    v.push_back(FUND_VERSION);
    v.push_back(nOp);
    switch (nOp) {
    case FUND_OP_PROPOSE:
        PutI64(v, nAmount);
        v.push_back((unsigned char)payee.size());
        v.insert(v.end(), payee.begin(), payee.end());
        v.insert(v.end(), documentHash.begin(), documentHash.end());
        v.push_back((unsigned char)strTitle.size());
        v.insert(v.end(), strTitle.begin(), strTitle.end());
        break;
    case FUND_OP_BALLOT:
        v.insert(v.end(), proposal.begin(), proposal.end());
        v.push_back(nChoice);
        break;
    case FUND_OP_EXECUTE:
        v.insert(v.end(), proposal.begin(), proposal.end());
        PutI64(v, nAmount);
        break;
    case FUND_OP_VETO:
        v.insert(v.end(), proposal.begin(), proposal.end());
        break;
    case FUND_OP_DONATE:
        v.push_back(nTarget);
        break;
    }
    return v;
}

bool CFundPayload::Decode(const std::vector<unsigned char>& data, std::string& strReject)
{
    *this = CFundPayload();
    if (data.size() < 5 || !std::equal(FUND_MAGIC, FUND_MAGIC + 3, data.begin()) || data[3] != FUND_VERSION)
        return Fail(strReject, "bad-fund-payload");
    Reader r{data.data() + 5, data.data() + data.size()};
    nOp = data[4];
    switch (nOp) {
    case FUND_OP_PROPOSE: {
        nAmount = r.I64();
        std::string s = r.Str();
        payee = CScript((const unsigned char*)s.data(), (const unsigned char*)s.data() + s.size());
        documentHash = r.Hash();
        strTitle = r.Str();
        if (!r.ok || nAmount < COIN || nAmount > MAX_MONEY || !IsPayeeScript(payee) || strTitle.empty() || strTitle.size() > FUND_MAX_TITLE)
            return Fail(strReject, "bad-fund-payload");
        for (unsigned char c : strTitle)
            if (c < 0x20 || c > 0x7e)
                return Fail(strReject, "bad-fund-payload");
        break;
    }
    case FUND_OP_BALLOT:
        proposal = r.Hash();
        nChoice = r.U8();
        if (!r.ok || nChoice > FUND_ABSTAIN)
            return Fail(strReject, "bad-fund-payload");
        break;
    case FUND_OP_EXECUTE:
        proposal = r.Hash();
        nAmount = r.I64();
        if (!r.ok || nAmount < COIN || nAmount > MAX_MONEY)
            return Fail(strReject, "bad-fund-payload");
        break;
    case FUND_OP_VETO:
        proposal = r.Hash();
        break;
    case FUND_OP_DONATE:
        nTarget = r.U8();
        if (!r.ok || nTarget > FUND_TARGET_FUND)
            return Fail(strReject, "bad-fund-payload");
        break;
    default:
        return Fail(strReject, "bad-fund-payload");
    }
    if (!r.ok || r.p != r.end || Encode() != data)
        return Fail(strReject, "bad-fund-payload");
    return true;
}

CScript CFundPayload::GetScript() const
{
    return CScript() << OP_RETURN << Encode();
}

std::string CFundPayload::OpName() const
{
    switch (nOp) {
    case FUND_OP_PROPOSE: return "propose";
    case FUND_OP_BALLOT: return "ballot";
    case FUND_OP_EXECUTE: return "execute";
    case FUND_OP_VETO: return "veto";
    case FUND_OP_DONATE: return "donate";
    }
    return "unknown";
}

bool IsFundPayloadScript(const CScript& script)
{
    std::vector<unsigned char> data;
    bool fMinimal;
    return SingleReturnPush(script, data, fMinimal) && data.size() >= 3 && std::equal(FUND_MAGIC, FUND_MAGIC + 3, data.begin());
}

bool FundPayloadFromScript(const CScript& script, CFundPayload& payload, std::string& strReject)
{
    std::vector<unsigned char> data;
    bool fMinimal = false;
    if (!SingleReturnPush(script, data, fMinimal) || data.size() < 3 || !std::equal(FUND_MAGIC, FUND_MAGIC + 3, data.begin()))
        return Fail(strReject, "bad-fund-payload");
    if (!fMinimal || data.size() > 255)
        return Fail(strReject, "bad-fund-payload");
    return payload.Decode(data, strReject);
}

int FindFundPayload(const CTransaction& tx, CFundPayload& payload, std::string& strReject)
{
    int nFound = -1;
    for (size_t i = 0; i < tx.vout.size(); i++) {
        if (!IsFundPayloadScript(tx.vout[i].scriptPubKey))
            continue;
        if (nFound >= 0) {
            strReject = "bad-fund-multiple";
            return -2;
        }
        if (!FundPayloadFromScript(tx.vout[i].scriptPubKey, payload, strReject))
            return -2;
        nFound = (int)i;
    }
    return nFound;
}

CAmount FundClaimedRelease(const CTransaction& tx)
{
    if (tx.IsCoinBase())
        return 0;
    CFundPayload payload;
    std::string strReject;
    if (FindFundPayload(tx, payload, strReject) >= 0 && payload.nOp == FUND_OP_EXECUTE)
        return payload.nAmount;
    return 0;
}

bool TxHasFundPayload(const CTransaction& tx)
{
    for (const CTxOut& out : tx.vout)
        if (IsFundPayloadScript(out.scriptPubKey))
            return true;
    return false;
}

bool IsFeeSplitRelevantTx(const CTransaction& tx)
{
    for (const CTxOut& out : tx.vout)
        if (IsFeeBurnScript(out.scriptPubKey) || IsFundPayloadScript(out.scriptPubKey))
            return true;
    return false;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* State                                                                                                              */

bool CFeeSplitScalars::operator==(const CFeeSplitScalars& o) const
{
    return nPool == o.nPool && nFund == o.nFund && nCapPeriod == o.nCapPeriod && nCapBase == o.nCapBase && nSpent == o.nSpent &&
           nFees == o.nFees && nBurned == o.nBurned && nToPool == o.nToPool && nToFund == o.nToFund && nPoolPaid == o.nPoolPaid &&
           nPoolReturned == o.nPoolReturned && nFundPaid == o.nFundPaid && nDeposits == o.nDeposits &&
           nDonationsPool == o.nDonationsPool && nDonationsFund == o.nDonationsFund;
}

CAmount CFeeSplitScalars::Cap(const Consensus::Params& params) const
{
    return MulBps(nCapBase, params.nFundCapBps);
}

bool CFundProposal::operator==(const CFundProposal& o) const
{
    return txid == o.txid && nHeight == o.nHeight && nAmount == o.nAmount && payee == o.payee && documentHash == o.documentHash &&
           strTitle == o.strTitle && nDeposit == o.nDeposit && nBase == o.nBase && nYes == o.nYes && nNo == o.nNo &&
           nAbstain == o.nAbstain && nVetoes == o.nVetoes && nLastVetoHeight == o.nLastVetoHeight && nExecutedHeight == o.nExecutedHeight;
}

bool CFundProposal::QuorumMet(const Consensus::Params& p) const
{
    const arith_uint256 cast = U(nYes) + U(nNo) + U(nAbstain);
    return cast > 0 && cast * 10000 >= U(nBase) * (uint64_t)p.nFundQuorumBps;
}

bool CFundProposal::Passed(const Consensus::Params& p) const
{
    return QuorumMet(p) && nYes > nNo && U(nYes) * 10000 >= (U(nYes) + U(nNo)) * (uint64_t)p.nFundThresholdBps;
}

int CFundProposal::VetoesNeeded(const Consensus::Params& p) const
{
    const int64_t n = (int64_t)p.nFundObjectionBlocks * p.nFundVetoBps;
    return std::max<int64_t>(1, n / 10000 + (n % 10000 ? 1 : 0));
}

bool CFundProposal::Vetoed(const Consensus::Params& p) const
{
    return (FundElectorate)p.nFundElectorate == FundElectorate::COIN_AGE_MINER_VETO && nVetoes >= VetoesNeeded(p);
}

FundStatus CFundProposal::Status(const Consensus::Params& p, int h) const
{
    if (h <= VoteEnd(p))
        return FundStatus::VOTING;
    if (!Passed(p))
        return FundStatus::REJECTED;
    if (h <= ObjectionEnd(p))
        return FundStatus::OBJECTION;
    if (Vetoed(p))
        return FundStatus::VETOED;
    if (nExecutedHeight > 0)
        return FundStatus::EXECUTED;
    if (h <= ExecuteEnd(p))
        return FundStatus::PAYABLE;
    return FundStatus::EXPIRED;
}

bool CFundProposal::IsOpen(const Consensus::Params& p, int h) const
{
    const FundStatus s = Status(p, h);
    return s == FundStatus::VOTING || s == FundStatus::OBJECTION || s == FundStatus::PAYABLE;
}

static const std::vector<std::pair<FundStatus, std::string>> STATUS_NAMES = {
    {FundStatus::VOTING, "voting"}, {FundStatus::REJECTED, "rejected"}, {FundStatus::OBJECTION, "objection"},
    {FundStatus::VETOED, "vetoed"}, {FundStatus::PAYABLE, "payable"}, {FundStatus::EXECUTED, "executed"},
    {FundStatus::EXPIRED, "expired"}};

std::string FundStatusName(FundStatus status)
{
    for (const auto& s : STATUS_NAMES)
        if (s.first == status)
            return s.second;
    return "unknown";
}

bool FundStatusFromName(const std::string& strName, FundStatus& status)
{
    for (const auto& s : STATUS_NAMES)
        if (s.second == strName) {
            status = s.first;
            return true;
        }
    return false;
}

void CFeeSplitRegistry::ApplyUndo(const CFeeSplitBlockUndo& undo, const uint256& hashPrev)
{
    scalars = undo.prior;
    for (auto it = undo.vProposals.rbegin(); it != undo.vProposals.rend(); ++it) {
        if (it->second.first)
            mapProposals[it->first] = it->second.second;
        else
            mapProposals.erase(it->first);
    }
    hashBestBlock = hashPrev;
}

uint256 CFeeSplitRegistry::StateHash() const
{
    CHashWriter hw(SER_GETHASH, 0);
    hw << scalars;
    for (const auto& item : mapProposals)
        hw << item.second;
    return hw.GetHash();
}

bool CFeeSplitView::GetProposal(const uint256& txid, CFundProposal& p) const
{
    auto it = proposals.find(txid);
    if (it != proposals.end()) {
        p = it->second;
        return true;
    }
    if (!base)
        return false;
    auto jt = base->mapProposals.find(txid);
    if (jt == base->mapProposals.end())
        return false;
    p = jt->second;
    return true;
}

void CFeeSplitView::SetProposal(const CFundProposal& p)
{
    if (!proposals.count(p.txid))
        vOrder.push_back(p.txid);
    proposals[p.txid] = p;
}

int CFeeSplitView::CountOpen(const Consensus::Params& params, int nHeight) const
{
    int n = 0;
    for (const auto& item : proposals)
        if (item.second.IsOpen(params, nHeight))
            n++;
    if (base)
        for (const auto& item : base->mapProposals)
            if (!proposals.count(item.first) && item.second.IsOpen(params, nHeight))
                n++;
    return n;
}

void CFeeSplitView::Commit(CFeeSplitRegistry& reg, CFeeSplitBlockUndo& undo) const
{
    undo.prior = reg.scalars;
    undo.vProposals.clear();
    for (const uint256& txid : vOrder) {
        auto it = reg.mapProposals.find(txid);
        if (it != reg.mapProposals.end())
            undo.vProposals.emplace_back(txid, std::make_pair(true, it->second));
        else
            undo.vProposals.emplace_back(txid, std::make_pair(false, CFundProposal()));
        reg.mapProposals[txid] = proposals.at(txid);
    }
    reg.scalars = scalars;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Electorate (section 8)                                                                                             */

CAmount FundBallotWeight(const Consensus::Params& params, const CTransaction& tx, const std::vector<Coin>& vSpent, const CFundProposal& p, int nHeight)
{
    (void)tx;
    (void)nHeight;
    switch ((FundElectorate)params.nFundElectorate) {
    case FundElectorate::COIN_AGE:
    case FundElectorate::COIN_AGE_MINER_VETO: {
        // FG-3: the value of the coins created before the proposal's block
        CAmount nWeight = 0;
        for (const Coin& coin : vSpent)
            if ((int)coin.nHeight < p.nHeight && coin.out.nValue > 0 && MoneyRange(nWeight + coin.out.nValue))
                nWeight += coin.out.nValue;
        return nWeight;
    }
    }
    return 0;
}

bool FundVetoCounts(const Consensus::Params& params, const CFundProposal& p, int nHeight)
{
    if ((FundElectorate)params.nFundElectorate != FundElectorate::COIN_AGE_MINER_VETO)
        return false;
    return p.Passed(params) && nHeight > p.VoteEnd(params) && nHeight <= p.ObjectionEnd(params) && p.nLastVetoHeight != nHeight;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Block and transaction rules                                                                                        */

CAmount FeeSplitBeginBlock(const Consensus::Params& params, int nHeight, CFeeSplitView& view)
{
    CFeeSplitScalars& s = view.scalars;
    const int32_t nPeriod = params.nFundCapPeriod > 0 ? nHeight / params.nFundCapPeriod : 0;
    if (nPeriod != s.nCapPeriod) {
        s.nCapPeriod = nPeriod;
        s.nCapBase = s.nFund;
        s.nSpent = 0;
    }
    const CAmount nPayout = FeePoolPayout(s.nPool, params);
    s.nPool -= nPayout;
    s.nPoolPaid += nPayout;
    return nPayout;
}

void FeeSplitEndBlock(CAmount nPayout, CAmount nLimit, CAmount nCoinbaseValue, CFeeSplitView& view)
{
    const CAmount nUnclaimed = nLimit - nCoinbaseValue;
    const CAmount nReturned = std::max<CAmount>(0, std::min(nPayout, nUnclaimed));
    view.scalars.nPool += nReturned;
    view.scalars.nPoolPaid -= nReturned;
    view.scalars.nPoolReturned += nReturned;
}

bool FeeSplitProcessCoinbase(const Consensus::Params& params, const CTransaction& tx, int nHeight, CFeeSplitView& view, std::string& strReject)
{
    std::set<uint256> setSeen;
    for (const CTxOut& out : tx.vout) {
        if (!IsFundPayloadScript(out.scriptPubKey))
            continue;
        CFundPayload payload;
        if (!FundPayloadFromScript(out.scriptPubKey, payload, strReject))
            return false;
        if (payload.nOp != FUND_OP_VETO || out.nValue != 0 || !setSeen.insert(payload.proposal).second || (int)setSeen.size() > params.nFundMaxOpen)
            return Fail(strReject, "bad-fund-coinbase");
        CFundProposal p;
        if (!view.GetProposal(payload.proposal, p) || !FundVetoCounts(params, p, nHeight))
            return Fail(strReject, "bad-fund-veto");
        p.nVetoes++;
        p.nLastVetoHeight = nHeight;
        view.SetProposal(p);
    }
    return true;
}

bool FeeSplitProcessTx(const Consensus::Params& params, const CTransaction& tx, const std::vector<Coin>& vSpent, int nHeight, CFeeSplitView& view, std::string& strReject)
{
    // FS-3: fee burn coins stay burned
    for (const Coin& coin : vSpent)
        if (IsFeeBurnScript(coin.out.scriptPubKey))
            return Fail(strReject, "bad-txns-spends-fee-burn");

    CFundPayload payload;
    const int nPayload = FindFundPayload(tx, payload, strReject);
    if (nPayload == -2)
        return false;

    CFeeSplitScalars& s = view.scalars;

    // FS-1: fee outputs
    for (size_t i = 0; i < tx.vout.size(); i++) {
        const CTxOut& out = tx.vout[i];
        if ((int)i == nPayload || !IsFeeBurnScript(out.scriptPubKey) || out.nValue <= 0)
            continue;
        CAmount nBurn, nPool, nFund;
        FeeSplitAmounts(params, out.nValue, nBurn, nPool, nFund);
        s.nFees += out.nValue;
        s.nBurned += nBurn;
        s.nToPool += nPool;
        s.nToFund += nFund;
        s.nPool += nPool;
        s.nFund += nFund;
    }

    if (nPayload < 0)
        return true;
    const CAmount nValue = tx.vout[nPayload].nValue;

    switch (payload.nOp) {
    case FUND_OP_PROPOSE: {
        if (nValue < params.nFundProposalDeposit || nValue > MAX_MONEY)
            return Fail(strReject, "bad-fund-value");
        if (view.CountOpen(params, nHeight) >= params.nFundMaxOpen)
            return Fail(strReject, "bad-fund-too-many");
        CFundProposal p;
        if (view.GetProposal(tx.GetHash(), p))
            return Fail(strReject, "bad-fund-payload");
        p.txid = tx.GetHash();
        p.nHeight = nHeight;
        p.nAmount = payload.nAmount;
        p.payee = payload.payee;
        p.documentHash = payload.documentHash;
        p.strTitle = payload.strTitle;
        p.nDeposit = nValue;
        p.nBase = FeeSplitSupply(nHeight - 1, params);
        view.SetProposal(p);
        s.nFund += nValue;
        s.nDeposits += nValue;
        break;
    }
    case FUND_OP_BALLOT: {
        if (nValue != 0)
            return Fail(strReject, "bad-fund-value");
        CFundProposal p;
        if (!view.GetProposal(payload.proposal, p))
            return Fail(strReject, "bad-fund-unknown-proposal");
        if (nHeight <= p.nHeight || nHeight > p.VoteEnd(params))
            return Fail(strReject, "bad-fund-ballot-window");
        const CAmount nWeight = FundBallotWeight(params, tx, vSpent, p, nHeight);
        if (nWeight <= 0)
            return Fail(strReject, "bad-fund-ballot-weight");
        CAmount& tally = payload.nChoice == FUND_YES ? p.nYes : payload.nChoice == FUND_NO ? p.nNo : p.nAbstain;
        tally += nWeight;
        view.SetProposal(p);
        break;
    }
    case FUND_OP_EXECUTE: {
        if (nValue != 0)
            return Fail(strReject, "bad-fund-value");
        CFundProposal p;
        if (!view.GetProposal(payload.proposal, p))
            return Fail(strReject, "bad-fund-unknown-proposal");
        if (p.Status(params, nHeight) != FundStatus::PAYABLE || payload.nAmount != p.nAmount)
            return Fail(strReject, "bad-fund-execute");
        if (p.nAmount > s.nFund || s.nSpent + p.nAmount > s.Cap(params))
            return Fail(strReject, "bad-fund-cap");
        CAmount nPaid = 0;
        for (const CTxOut& out : tx.vout)
            if (out.scriptPubKey == p.payee)
                nPaid += out.nValue;
        if (nPaid < p.nAmount)
            return Fail(strReject, "bad-fund-payee");
        s.nFund -= p.nAmount;
        s.nSpent += p.nAmount;
        s.nFundPaid += p.nAmount;
        p.nExecutedHeight = nHeight;
        view.SetProposal(p);
        break;
    }
    case FUND_OP_DONATE:
        if (nValue < 1 || nValue > MAX_MONEY)
            return Fail(strReject, "bad-fund-value");
        if (payload.nTarget == FUND_TARGET_POOL) {
            s.nPool += nValue;
            s.nDonationsPool += nValue;
        } else {
            s.nFund += nValue;
            s.nDonationsFund += nValue;
        }
        break;
    default: // VETO outside a coinbase
        return Fail(strReject, "bad-fund-coinbase");
    }
    if (!MoneyRange(s.nPool) || !MoneyRange(s.nFund))
        return Fail(strReject, "bad-fund-value");
    return true;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Registry upkeep (FU-1, FU-2)                                                                                       */

static bool ReadFeeSplitUndo(const uint256& hash, CFeeSplitBlockUndo& undo, bool& fFound)
{
    fFound = passetsdb && passetsdb->Exists(std::make_pair(FEESPLIT_UNDO_FLAG, hash));
    if (!fFound)
        return true;
    return passetsdb->Read(std::make_pair(FEESPLIT_UNDO_FLAG, hash), undo);
}

static void WriteState(CDBBatch& batch, const CFeeSplitBlockUndo& undo)
{
    batch.Write(FEESPLIT_FLAG, feeSplitRegistry.scalars);
    for (const auto& e : undo.vProposals) {
        auto it = feeSplitRegistry.mapProposals.find(e.first);
        if (it != feeSplitRegistry.mapProposals.end())
            batch.Write(std::make_pair(FEESPLIT_PROPOSAL_FLAG, e.first), it->second);
        else
            batch.Erase(std::make_pair(FEESPLIT_PROPOSAL_FLAG, e.first));
    }
}

static std::mutex csBlockFees;
static std::map<uint256, CAmount> mapBlockFees;

void FeeSplitNoteBlockFees(const uint256& hash, CAmount nFees)
{
    std::lock_guard<std::mutex> lock(csBlockFees);
    if (mapBlockFees.size() > 64)
        mapBlockFees.clear();
    mapBlockFees[hash] = nFees;
}

//! The block's changes, recomputed from the block, and its undo data (spent coins) where needed
static bool FeeSplitViewOfBlock(const CBlock& block, const CBlockIndex* pindex, CFeeSplitView& view)
{
    const Consensus::Params& params = GetParams().GetConsensus();
    CAmount nKnownFees = -1;
    {
        std::lock_guard<std::mutex> lock(csBlockFees);
        auto it = mapBlockFees.find(block.GetHash());
        if (it != mapBlockFees.end()) {
            nKnownFees = it->second;
            mapBlockFees.erase(it);
        }
    }
    bool fRelevant = false;
    for (size_t i = 1; i < block.vtx.size() && !fRelevant; i++)
        fRelevant = IsFeeSplitRelevantTx(*block.vtx[i]);
    CBlockUndo blockundo;
    const bool fUndo = block.vtx.size() > 1 && (fRelevant || nKnownFees < 0);
    if (fUndo) {
        if (!pindex->pprev || pindex->GetUndoPos().IsNull() || !FeeSplitReadUndo(blockundo, pindex->GetUndoPos(), pindex->pprev->GetBlockHash()) ||
            blockundo.vtxundo.size() + 1 != block.vtx.size())
            return error("%s: no undo data for block %s", __func__, pindex->GetBlockHash().GetHex());
    }
    const CAmount nPayout = FeeSplitBeginBlock(params, pindex->nHeight, view);
    std::string strReject;
    if (!FeeSplitProcessCoinbase(params, *block.vtx[0], pindex->nHeight, view, strReject))
        return error("%s: coinbase of block %d: %s", __func__, pindex->nHeight, strReject);
    CAmount nFees = 0;
    for (size_t i = 1; fUndo && i < block.vtx.size(); i++) {
        const CTransaction& tx = *block.vtx[i];
        const std::vector<Coin>& vSpent = blockundo.vtxundo[i - 1].vprevout;
        CAmount nIn = FundClaimedRelease(tx);
        for (const Coin& c : vSpent)
            nIn += c.out.nValue;
        nFees += nIn - tx.GetValueOut(AreEnforcedValuesDeployed());
        if (IsFeeSplitRelevantTx(tx) && !FeeSplitProcessTx(params, tx, vSpent, pindex->nHeight, view, strReject))
            return error("%s: transaction %s of block %d: %s", __func__, tx.GetHash().GetHex(), pindex->nHeight, strReject);
    }
    if (nKnownFees >= 0)
        nFees = nKnownFees;
    const CAmount nLimit = nFees + GetBlockSubsidy(pindex->nHeight, params) + nPayout;
    FeeSplitEndBlock(nPayout, nLimit, block.vtx[0]->GetValueOut(AreEnforcedValuesDeployed()), view);
    return true;
}

bool FeeSplitConnectBlock(const CBlock& block, const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (!feeSplitRegistry.hashBestBlock.IsNull() && feeSplitRegistry.hashBestBlock != hashPrev && !feeSplitRegistry.IsEmpty())
        return error("%s: fee split registry at %s, not at the parent of %s", __func__, feeSplitRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());

    CFeeSplitView view(&feeSplitRegistry);
    if (!FeeSplitViewOfBlock(block, pindex, view))
        return false;
    const bool fChanged = view.Changed();
    CFeeSplitBlockUndo undo;
    view.Commit(feeSplitRegistry, undo);
    feeSplitRegistry.hashBestBlock = pindex->GetBlockHash();
    if (!passetsdb)
        return true;
    CDBBatch batch(*passetsdb);
    if (fChanged) {
        WriteState(batch, undo);
        batch.Write(std::make_pair(FEESPLIT_UNDO_FLAG, pindex->GetBlockHash()), undo);
    }
    batch.Write(FEESPLIT_BEST_BLOCK_FLAG, pindex->GetBlockHash());
    return passetsdb->WriteBatch(batch);
}

bool FeeSplitDisconnectBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (feeSplitRegistry.hashBestBlock != pindex->GetBlockHash()) {
        if (feeSplitRegistry.IsEmpty())
            return true;
        return error("%s: fee split registry at %s, not at %s", __func__, feeSplitRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());
    }
    CFeeSplitBlockUndo undo;
    bool fFound = false;
    if (!ReadFeeSplitUndo(pindex->GetBlockHash(), undo, fFound))
        return error("%s: failed to read fee split undo data for %s", __func__, pindex->GetBlockHash().GetHex());
    if (!fFound) { // the block changed nothing
        feeSplitRegistry.hashBestBlock = hashPrev;
    } else {
        feeSplitRegistry.ApplyUndo(undo, hashPrev);
    }
    if (!passetsdb)
        return true;
    CDBBatch batch(*passetsdb);
    if (fFound) {
        WriteState(batch, undo);
        batch.Erase(std::make_pair(FEESPLIT_UNDO_FLAG, pindex->GetBlockHash()));
    }
    batch.Write(FEESPLIT_BEST_BLOCK_FLAG, hashPrev);
    return passetsdb->WriteBatch(batch);
}

bool FeeSplitRegistryAt(const CBlockIndex* pindex, CFeeSplitRegistry& registry)
{
    AssertLockHeld(cs_main);
    registry = feeSplitRegistry;
    if (registry.IsEmpty() || registry.hashBestBlock.IsNull()) {
        registry = CFeeSplitRegistry();
        registry.hashBestBlock = pindex ? pindex->GetBlockHash() : uint256();
        return true;
    }
    auto it = mapBlockIndex.find(registry.hashBestBlock);
    if (it == mapBlockIndex.end() || !pindex)
        return false;
    const CBlockIndex* p = it->second;
    if (p->nHeight < pindex->nHeight || p->GetAncestor(pindex->nHeight) != pindex)
        return false;
    while (p != pindex) {
        CFeeSplitBlockUndo undo;
        bool fFound = false;
        if (!ReadFeeSplitUndo(p->GetBlockHash(), undo, fFound))
            return false;
        if (fFound)
            registry.ApplyUndo(undo, p->pprev->GetBlockHash());
        else
            registry.hashBestBlock = p->pprev->GetBlockHash();
        p = p->pprev;
    }
    return true;
}

static bool FeeSplitReplay(const CBlockIndex* pfrom)
{
    const CBlockIndex* ptip = chainActive.Tip();
    for (int h = pfrom ? pfrom->nHeight + 1 : 0; ptip && h <= ptip->nHeight; h++) {
        const CBlockIndex* pindex = chainActive[h];
        if (!IsFeeSplitActiveAfter(pindex->pprev)) {
            feeSplitRegistry.hashBestBlock = pindex->GetBlockHash();
            continue;
        }
        CBlock block;
        if (!ReadBlockFromDisk(block, pindex, GetParams().GetConsensus()))
            return error("%s: failed to read block %d to rebuild the fee split registry (try -reindex)", __func__, h);
        if (!FeeSplitConnectBlock(block, pindex))
            return false;
    }
    if (passetsdb && ptip) {
        CDBBatch batch(*passetsdb);
        batch.Write(FEESPLIT_BEST_BLOCK_FLAG, ptip->GetBlockHash());
        passetsdb->WriteBatch(batch);
    }
    return true;
}

template <typename Key>
static void EraseAll(CDBBatch& batch, const Key& start, char flag)
{
    std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
    pcursor->Seek(start);
    Key key;
    while (pcursor->Valid() && pcursor->GetKey(key) && key.first == flag) {
        batch.Erase(key);
        pcursor->Next();
    }
}

static bool FeeSplitRebuild()
{
    LogPrintf("%s: rebuilding the fee split registry from the block files\n", __func__);
    feeSplitRegistry = CFeeSplitRegistry();
    if (passetsdb) {
        CDBBatch batch(*passetsdb);
        EraseAll(batch, std::make_pair(FEESPLIT_PROPOSAL_FLAG, uint256()), FEESPLIT_PROPOSAL_FLAG);
        EraseAll(batch, std::make_pair(FEESPLIT_UNDO_FLAG, uint256()), FEESPLIT_UNDO_FLAG);
        batch.Erase(FEESPLIT_FLAG);
        batch.Erase(FEESPLIT_BEST_BLOCK_FLAG);
        if (!passetsdb->WriteBatch(batch))
            return false;
    }
    const CBlockIndex* ptip = chainActive.Tip();
    if (!ptip || !IsFeeSplitActiveAfter(ptip->pprev))
        return true;
    int lo = 0, hi = ptip->nHeight;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (IsFeeSplitActiveAfter(chainActive[mid]->pprev))
            hi = mid;
        else
            lo = mid + 1;
    }
    feeSplitRegistry.hashBestBlock = lo > 0 ? chainActive[lo - 1]->GetBlockHash() : uint256();
    return FeeSplitReplay(lo > 0 ? chainActive[lo - 1] : nullptr);
}

bool FeeSplitLoad()
{
    LOCK(cs_main);
    feeSplitRegistry = CFeeSplitRegistry();
    if (!passetsdb)
        return false;
    const Consensus::Params& params = GetParams().GetConsensus();
    if (params.nFeeSplitBurnBps + params.nFeeSplitPoolBps + params.nFeeSplitFundBps != 10000)
        return error("%s: the fee split shares don't add up to 10000", __func__);
    if (passetsdb->Exists(FEESPLIT_FLAG) && !passetsdb->Read(FEESPLIT_FLAG, feeSplitRegistry.scalars))
        return error("%s: failed to read the fee split state", __func__);
    {
        std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
        pcursor->Seek(std::make_pair(FEESPLIT_PROPOSAL_FLAG, uint256()));
        while (pcursor->Valid()) {
            std::pair<char, uint256> key;
            if (!pcursor->GetKey(key) || key.first != FEESPLIT_PROPOSAL_FLAG)
                break;
            CFundProposal p;
            if (!pcursor->GetValue(p))
                return error("%s: failed to read fund proposal %s", __func__, key.second.GetHex());
            feeSplitRegistry.mapProposals[key.second] = p;
            pcursor->Next();
        }
    }
    uint256 hashBest;
    if (passetsdb->Exists(FEESPLIT_BEST_BLOCK_FLAG) && !passetsdb->Read(FEESPLIT_BEST_BLOCK_FLAG, hashBest))
        return error("%s: failed to read the fee split registry's best block", __func__);
    feeSplitRegistry.hashBestBlock = hashBest;

    const CBlockIndex* ptip = chainActive.Tip();
    bool fOk = true;
    if (hashBest.IsNull()) {
        if (!feeSplitRegistry.IsEmpty() || (ptip && IsFeeSplitActiveAfter(ptip->pprev)))
            fOk = FeeSplitRebuild();
    } else if (!ptip || hashBest != ptip->GetBlockHash()) {
        auto it = mapBlockIndex.find(hashBest);
        const CBlockIndex* p = it == mapBlockIndex.end() ? nullptr : it->second;
        while (fOk && p && !chainActive.Contains(p)) {
            if (!FeeSplitDisconnectBlock(p))
                fOk = false;
            p = p->pprev;
            feeSplitRegistry.hashBestBlock = p ? p->GetBlockHash() : uint256();
        }
        if (!fOk || !p) {
            fOk = FeeSplitRebuild();
        } else {
            LogPrintf("%s: bringing the fee split registry from block %s to the tip\n", __func__, p->GetBlockHash().GetHex());
            feeSplitRegistry.hashBestBlock = p->GetBlockHash();
            fOk = FeeSplitReplay(p);
            if (!fOk)
                fOk = FeeSplitRebuild();
        }
    }
    LogPrintf("Loaded fee split state: pool %s, fund %s, %u proposals\n", FormatMoney(feeSplitRegistry.scalars.nPool),
        FormatMoney(feeSplitRegistry.scalars.nFund), feeSplitRegistry.mapProposals.size());
    return fOk;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Next block: mempool, RPC, miner                                                                                    */

bool FeeSplitCheckTxNextBlock(const CTransaction& tx, const std::vector<Coin>& vSpent, std::string& strReject)
{
    AssertLockHeld(cs_main);
    const Consensus::Params& params = GetParams().GetConsensus();
    CFeeSplitView view(&feeSplitRegistry);
    FeeSplitBeginBlock(params, chainActive.Height() + 1, view);
    return FeeSplitProcessTx(params, tx, vSpent, chainActive.Height() + 1, view, strReject);
}

CAmount FeeSplitNextPayout()
{
    AssertLockHeld(cs_main);
    if (!IsFeeSplitActiveAfter(chainActive.Tip()))
        return 0;
    return FeePoolPayout(feeSplitRegistry.scalars.nPool, GetParams().GetConsensus());
}

void FeeSplitRemoveInvalidFromMempool()
{
    AssertLockHeld(cs_main);
    const bool fActive = IsFeeSplitActiveAfter(chainActive.Tip());
    LOCK(mempool.cs);
    std::vector<CTransactionRef> vRemove;
    if (fActive) {
        // Checked in the order they would go into a block (by arrival): limits shared by several (cap, open count) apply
        const Consensus::Params& params = GetParams().GetConsensus();
        CFeeSplitView view(&feeSplitRegistry);
        FeeSplitBeginBlock(params, chainActive.Height() + 1, view);
        std::vector<CTxMemPool::txiter> vFund;
        for (CTxMemPool::txiter it = mempool.mapTx.begin(); it != mempool.mapTx.end(); ++it)
            if (TxHasFundPayload(it->GetTx()))
                vFund.push_back(it);
        std::sort(vFund.begin(), vFund.end(), [](const CTxMemPool::txiter& a, const CTxMemPool::txiter& b) { return a->GetTime() < b->GetTime(); });
        CCoinsViewMemPool viewMempool(pcoinsTip, mempool);
        for (const auto& it : vFund) {
            const CTransaction& tx = it->GetTx();
            std::vector<Coin> vSpent;
            bool fCoins = true;
            for (const CTxIn& in : tx.vin) {
                Coin coin;
                if (!viewMempool.GetCoin(in.prevout, coin)) { fCoins = false; break; }
                if (mempool.exists(in.prevout.hash))
                    coin.nHeight = chainActive.Height() + 1; // an unconfirmed coin is young
                vSpent.push_back(coin);
            }
            std::string strReject;
            if (!fCoins || !FeeSplitProcessTx(params, tx, vSpent, chainActive.Height() + 1, view, strReject))
                vRemove.push_back(it->GetSharedTx());
        }
    } else {
        for (CTxMemPool::txiter it = mempool.mapTx.begin(); it != mempool.mapTx.end(); ++it)
            if (TxHasFundPayload(it->GetTx()))
                vRemove.push_back(it->GetSharedTx());
    }
    for (const CTransactionRef& tx : vRemove)
        mempool.removeRecursive(*tx, MemPoolRemovalReason::CONFLICT);
}

static std::mutex csVetoes;
static std::set<uint256> setVetoes;

void SetFundVeto(const uint256& txid, bool fVeto)
{
    std::lock_guard<std::mutex> lock(csVetoes);
    if (fVeto)
        setVetoes.insert(txid);
    else
        setVetoes.erase(txid);
}

std::vector<uint256> GetFundVetoes()
{
    std::lock_guard<std::mutex> lock(csVetoes);
    std::vector<uint256> v(setVetoes.begin(), setVetoes.end());
    for (const std::string& s : gArgs.GetArgs("-fundveto"))
        if (IsHex(s) && s.size() == 64) {
            uint256 h = uint256S(s);
            if (std::find(v.begin(), v.end(), h) == v.end())
                v.push_back(h);
        }
    return v;
}

std::vector<CTxOut> FundVetoOutputs(int nHeight)
{
    AssertLockHeld(cs_main);
    std::vector<CTxOut> vOut;
    const Consensus::Params& params = GetParams().GetConsensus();
    if (!IsFeeSplitActiveAfter(chainActive.Tip()))
        return vOut;
    for (const uint256& txid : GetFundVetoes()) {
        auto it = feeSplitRegistry.mapProposals.find(txid);
        if (it == feeSplitRegistry.mapProposals.end() || !FundVetoCounts(params, it->second, nHeight))
            continue;
        if ((int)vOut.size() >= params.nFundMaxOpen)
            break;
        CFundPayload payload;
        payload.nOp = FUND_OP_VETO;
        payload.proposal = txid;
        vOut.emplace_back(0, payload.GetScript());
    }
    return vOut;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* JSON                                                                                                               */

static std::string ScriptAddress(const CScript& script)
{
    CTxDestination dest;
    if (ExtractDestination(script, dest))
        return EncodeDestination(dest);
    return HexStr(script.begin(), script.end());
}

UniValue FundProposalToJSON(const CFundProposal& p, int nHeight)
{
    const Consensus::Params& params = GetParams().GetConsensus();
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("txid", p.txid.GetHex()));
    o.push_back(Pair("height", p.nHeight));
    o.push_back(Pair("amount", ValueFromAmount(p.nAmount)));
    o.push_back(Pair("payee", ScriptAddress(p.payee)));
    o.push_back(Pair("document_hash", p.documentHash.GetHex()));
    o.push_back(Pair("title", p.strTitle));
    o.push_back(Pair("deposit", ValueFromAmount(p.nDeposit)));
    o.push_back(Pair("status", FundStatusName(p.Status(params, nHeight))));
    o.push_back(Pair("vote_end", p.VoteEnd(params)));
    o.push_back(Pair("objection_end", p.ObjectionEnd(params)));
    o.push_back(Pair("execute_end", p.ExecuteEnd(params)));
    o.push_back(Pair("yes", ValueFromAmount(p.nYes)));
    o.push_back(Pair("no", ValueFromAmount(p.nNo)));
    o.push_back(Pair("abstain", ValueFromAmount(p.nAbstain)));
    o.push_back(Pair("cast", ValueFromAmount(p.nYes + p.nNo + p.nAbstain)));
    o.push_back(Pair("quorum", ValueFromAmount(MulBps(p.nBase, params.nFundQuorumBps))));
    o.push_back(Pair("quorum_met", p.QuorumMet(params)));
    const CAmount nDecided = p.nYes + p.nNo;
    o.push_back(Pair("approval_bps", nDecided > 0 ? (int64_t)(arith_uint256((uint64_t)p.nYes) * 10000 / arith_uint256((uint64_t)nDecided)).GetLow64() : 0));
    o.push_back(Pair("passed", nHeight > p.VoteEnd(params) && p.Passed(params)));
    o.push_back(Pair("vetoes", p.nVetoes));
    o.push_back(Pair("veto_needed", p.VetoesNeeded(params)));
    o.push_back(Pair("executed_height", p.nExecutedHeight));
    return o;
}

UniValue FundPayloadToJSON(const CFundPayload& payload)
{
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("op", payload.OpName()));
    switch (payload.nOp) {
    case FUND_OP_PROPOSE:
        o.push_back(Pair("amount", ValueFromAmount(payload.nAmount)));
        o.push_back(Pair("payee", ScriptAddress(payload.payee)));
        o.push_back(Pair("document_hash", payload.documentHash.GetHex()));
        o.push_back(Pair("title", payload.strTitle));
        break;
    case FUND_OP_BALLOT:
        o.push_back(Pair("proposal", payload.proposal.GetHex()));
        o.push_back(Pair("choice", payload.nChoice == FUND_YES ? "yes" : payload.nChoice == FUND_NO ? "no" : "abstain"));
        break;
    case FUND_OP_EXECUTE:
        o.push_back(Pair("proposal", payload.proposal.GetHex()));
        o.push_back(Pair("amount", ValueFromAmount(payload.nAmount)));
        break;
    case FUND_OP_VETO:
        o.push_back(Pair("proposal", payload.proposal.GetHex()));
        break;
    case FUND_OP_DONATE:
        o.push_back(Pair("target", payload.nTarget == FUND_TARGET_POOL ? "pool" : "fund"));
        break;
    }
    return o;
}
