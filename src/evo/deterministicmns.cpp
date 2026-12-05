// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "evo/deterministicmns.h"
#include "evo/cbchainlock.h"

#include "arith_uint256.h"
#include "base58.h"
#include "chain.h"
#include "chainparams.h"
#include "coins.h"
#include "consensus/validation.h"
#include "crypto/sha256.h"
#include "evo/specialtx.h"
#include "script/standard.h"
#include "univalue.h"
#include "util.h"
#include "utilstrencodings.h"
#include "validation.h"

#include <algorithm>

std::unique_ptr<CEvoDB> evoDb;
std::unique_ptr<CDeterministicMNManager> deterministicMNManager;

namespace {
const char DB_EVO_BEST = 'B';
const char DB_EVO_TIPLIST = 'L';
const char DB_EVO_UNDO = 'U';
const char DB_EVO_SNAPSHOT = 'S';
//! Snapshots older than this many periods are deleted (CLSIGs only refer to recent periods).
const int SNAPSHOT_KEEP_PERIODS = 200;

std::string PayoutString(const CScript& script)
{
    CTxDestination dest;
    if (ExtractDestination(script, dest)) return EncodeDestination(dest);
    return HexStr(script.begin(), script.end());
}
} // namespace

void CDeterministicMN::ToJson(UniValue& obj) const
{
    obj.clear();
    obj.setObject();
    obj.push_back(Pair("proTxHash", proTxHash.ToString()));
    obj.push_back(Pair("collateralHash", collateralOutpoint.hash.ToString()));
    obj.push_back(Pair("collateralIndex", (int)collateralOutpoint.n));
    obj.push_back(Pair("operatorReward", (double)nOperatorReward / 100));
    UniValue st(UniValue::VOBJ);
    st.push_back(Pair("registeredHeight", state.nRegisteredHeight));
    st.push_back(Pair("lastServiceHeight", state.nLastServiceHeight));
    st.push_back(Pair("revokedHeight", state.nRevokedHeight));
    st.push_back(Pair("revocationReason", (int)state.nRevocationReason));
    st.push_back(Pair("droppedHeight", state.nDroppedHeight));
    st.push_back(Pair("missedPeriods", state.nMissedPeriods));
    st.push_back(Pair("ownerAddress", EncodeDestination(state.keyIDOwner)));
    st.push_back(Pair("votingAddress", EncodeDestination(state.keyIDVoting)));
    st.push_back(Pair("pubKeyOperator", state.pubKeyOperator.ToString()));
    st.push_back(Pair("service", state.addr.ToString()));
    st.push_back(Pair("payoutAddress", PayoutString(state.scriptPayout)));
    if (!state.scriptOperatorPayout.empty()) st.push_back(Pair("operatorPayoutAddress", PayoutString(state.scriptOperatorPayout)));
    obj.push_back(Pair("state", st));
    obj.push_back(Pair("validForSigning", IsValidForSigning()));
}

const CDeterministicMN* CDeterministicMNList::Get(const uint256& proTxHash) const
{
    auto it = mnMap.find(proTxHash);
    return it == mnMap.end() ? nullptr : &it->second;
}

const CDeterministicMN* CDeterministicMNList::GetByCollateral(const COutPoint& outpoint) const
{
    for (const auto& p : mnMap) if (p.second.collateralOutpoint == outpoint) return &p.second;
    return nullptr;
}

const CDeterministicMN* CDeterministicMNList::GetByOwner(const CKeyID& keyID) const
{
    for (const auto& p : mnMap) if (p.second.state.keyIDOwner == keyID) return &p.second;
    return nullptr;
}

const CDeterministicMN* CDeterministicMNList::GetByOperatorKey(const CBLSPublicKey& key) const
{
    for (const auto& p : mnMap) if (p.second.state.pubKeyOperator == key) return &p.second;
    return nullptr;
}

const CDeterministicMN* CDeterministicMNList::GetByService(const CService& addr) const
{
    for (const auto& p : mnMap) if (p.second.state.addr == addr) return &p.second;
    return nullptr;
}

std::vector<const CDeterministicMN*> CDeterministicMNList::ValidForSigning() const
{
    std::vector<const CDeterministicMN*> ret;
    for (const auto& p : mnMap) if (p.second.IsValidForSigning()) ret.push_back(&p.second);
    return ret;
}

CDeterministicMNListUndo MakeListUndo(const CDeterministicMNList& oldList, const CDeterministicMNList& newList)
{
    CDeterministicMNListUndo undo;
    undo.prevBlockHash = oldList.blockHash;
    undo.nPrevLastCbClHeight = oldList.nLastCbClHeight;
    undo.prevLastCbClBlockHash = oldList.lastCbClBlockHash;
    undo.vchPrevLastCbChainLock = oldList.vchLastCbChainLock;
    undo.nPrevLastLockedPeriod = oldList.nLastLockedPeriod;
    for (const auto& p : newList.mnMap) {
        if (!oldList.mnMap.count(p.first)) undo.vAdded.push_back(p.first);
    }
    for (const auto& p : oldList.mnMap) {
        auto it = newList.mnMap.find(p.first);
        if (it == newList.mnMap.end() || !(it->second == p.second)) undo.vChanged.push_back(p.second);
    }
    return undo;
}

void ApplyListUndo(CDeterministicMNList& list, const CDeterministicMNListUndo& undo)
{
    for (const auto& h : undo.vAdded) list.mnMap.erase(h);
    for (const auto& mn : undo.vChanged) list.mnMap[mn.proTxHash] = mn;
    list.blockHash = undo.prevBlockHash;
    list.nHeight -= 1;
    list.nLastCbClHeight = undo.nPrevLastCbClHeight;
    list.lastCbClBlockHash = undo.prevLastCbClBlockHash;
    list.vchLastCbChainLock = undo.vchPrevLastCbChainLock;
    list.nLastLockedPeriod = undo.nPrevLastLockedPeriod;
}

std::vector<CDeterministicMN> ComputeSigningSet(const CDeterministicMNList& baseList, const uint256& baseBlockHash)
{
    std::vector<std::pair<arith_uint256, const CDeterministicMN*>> scored;
    for (const CDeterministicMN* mn : baseList.ValidForSigning()) {
        uint256 score;
        CSHA256().Write(mn->proTxHash.begin(), 32).Write(baseBlockHash.begin(), 32).Finalize(score.begin());
        scored.emplace_back(UintToArith256(score), mn);
    }
    std::sort(scored.begin(), scored.end(), [](const std::pair<arith_uint256, const CDeterministicMN*>& a,
                                               const std::pair<arith_uint256, const CDeterministicMN*>& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second->proTxHash < b.second->proTxHash;
    });
    std::vector<CDeterministicMN> ret;
    for (size_t i = 0; i < scored.size() && i < (size_t)CHAINLOCK_MAX_SIGNERS; i++) ret.push_back(*scored[i].second);
    return ret;
}

CEvoDB::CEvoDB(size_t nCacheSize, bool fMemory, bool fWipe) :
    CDBWrapper(GetDataDir() / "evodb", nCacheSize, fMemory, fWipe)
{
}

// Block processor

CEvoBlockProcessor::CEvoBlockProcessor(const CBlockIndex* pindexIn, const Consensus::Params& paramsIn) :
    pindex(pindexIn), params(paramsIn)
{
    AssertLockHeld(cs_main);
    if (!pindex->pprev) return;
    fDeploymentActive = IsNativeMasternodesActive(pindex->pprev, params);
    if (!deterministicMNManager || !deterministicMNManager->IsReady()) return;
    if (!deterministicMNManager->IsTip(pindex->pprev->GetBlockHash())) return;
    fActive = true;
    newList = deterministicMNManager->GetListAtTip();
    newList.nHeight = pindex->nHeight;
}

bool CEvoBlockProcessor::ProcessTransaction(const CTransaction& tx, const CCoinsViewCache& view, CValidationState& state)
{
    // Before the deployment is active the type means nothing: such transactions are ordinary ones (soft fork)
    uint16_t nType = fDeploymentActive ? tx.GetSpecialType() : (uint16_t)TRANSACTION_NORMAL;
    if (nType != TRANSACTION_NORMAL && tx.IsCoinBase()) return state.DoS(100, false, REJECT_INVALID, "bad-txns-type");
    if (!fActive) return true;

    if (!tx.IsCoinBase() && !newList.mnMap.empty()) {
        for (const auto& in : tx.vin) {
            const CDeterministicMN* mn = newList.GetByCollateral(in.prevout);
            if (mn) {
                LogPrint(BCLog::MASTERNODE, "%s: masternode %s removed, collateral %s spent in %s\n", __func__,
                    mn->proTxHash.ToString(), in.prevout.ToString(), tx.GetHash().ToString());
                newList.mnMap.erase(mn->proTxHash);
            }
        }
    }
    if (nType != TRANSACTION_NORMAL) {
        if (!CheckAndApplySpecialTx(tx, pindex->nHeight, &view, params, newList, state)) return false;
    }
    return true;
}

bool CEvoBlockProcessor::Finish(const CBlock& block, CValidationState& state)
{
    if (!fActive) return true;
    newList.blockHash = block.GetHash();
    // the optional ChainLock in the coinbase (an ordinary OP_RETURN before the deployment is active)
    if (!fDeploymentActive) return true;
    return ProcessCoinbaseChainLock(block, pindex, params, newList, state, true);
}

void CDeterministicMNManager::GetLastCbChainLock(std::vector<unsigned char>& vch, int& nHeight) const
{
    AssertLockHeld(cs_main);
    vch = tipList.vchLastCbChainLock;
    nHeight = fReady ? tipList.nLastCbClHeight : -1;
}

// Manager

CDeterministicMNManager::CDeterministicMNManager(CEvoDB& dbIn) : db(dbIn) {}

CDeterministicMNList CDeterministicMNManager::GetListAtTip() const
{
    AssertLockHeld(cs_main);
    return tipList;
}

bool CDeterministicMNManager::IsTip(const uint256& blockHash) const
{
    AssertLockHeld(cs_main);
    return fReady && tipList.blockHash == blockHash;
}

bool CDeterministicMNManager::GetSnapshot(const uint256& blockHash, CDeterministicMNList& list) const
{
    AssertLockHeld(cs_main);
    if (fReady && tipList.blockHash == blockHash) {
        list = tipList;
        return true;
    }
    return db.Read(std::make_pair(DB_EVO_SNAPSHOT, blockHash), list);
}

bool CDeterministicMNManager::GetSigningSet(const uint256& baseBlockHash, std::vector<CDeterministicMN>& set)
{
    AssertLockHeld(cs_main);
    auto it = signingSetCache.find(baseBlockHash);
    if (it != signingSetCache.end()) {
        set = it->second;
        return true;
    }
    CDeterministicMNList list;
    if (!GetSnapshot(baseBlockHash, list)) return false;
    set = ComputeSigningSet(list, baseBlockHash);
    if (signingSetCache.size() > 64) signingSetCache.clear();
    signingSetCache[baseBlockHash] = set;
    return true;
}

void CDeterministicMNManager::SetPending(const uint256& blockHash, const CDeterministicMNList& list)
{
    AssertLockHeld(cs_main);
    pendingHash = blockHash;
    pendingList = list;
}

bool CDeterministicMNManager::WriteBlock(const CBlockIndex* pindex, const CDeterministicMNList& oldList, const CDeterministicMNList& newList)
{
    CDBBatch batch(db);
    batch.Write(std::make_pair(DB_EVO_UNDO, pindex->GetBlockHash()), MakeListUndo(oldList, newList));
    if (IsChainLockBaseHeight(pindex->nHeight)) {
        batch.Write(std::make_pair(DB_EVO_SNAPSHOT, pindex->GetBlockHash()), newList);
        int nOld = pindex->nHeight - SNAPSHOT_KEEP_PERIODS * CHAINLOCK_PERIOD;
        if (nOld >= 0) batch.Erase(std::make_pair(DB_EVO_SNAPSHOT, pindex->GetAncestor(nOld)->GetBlockHash()));
    }
    batch.Write(DB_EVO_TIPLIST, newList);
    batch.Write(DB_EVO_BEST, newList.blockHash);
    return db.WriteBatch(batch);
}

bool CDeterministicMNManager::ConnectBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    if (!fReady) return true;
    CDeterministicMNList newList;
    if (pindex->pprev == nullptr) {
        newList.blockHash = pindex->GetBlockHash();
        newList.nHeight = 0;
    } else {
        if (pendingHash != pindex->GetBlockHash() || tipList.blockHash != pindex->pprev->GetBlockHash()) {
            return error("%s: masternode list out of step at block %s", __func__, pindex->GetBlockHash().ToString());
        }
        newList = pendingList;
    }
    pendingHash.SetNull();
    pendingList = CDeterministicMNList();
    if (!WriteBlock(pindex, tipList, newList)) return error("%s: failed to write the evo database", __func__);
    if (newList.size() != tipList.size()) {
        LogPrint(BCLog::MASTERNODE, "%s: block %d, %d masternodes\n", __func__, pindex->nHeight, newList.size());
    }
    tipList = std::move(newList);
    return true;
}

bool CDeterministicMNManager::DisconnectBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    if (!fReady) return true;
    if (tipList.blockHash != pindex->GetBlockHash()) {
        return error("%s: masternode list is not at block %s", __func__, pindex->GetBlockHash().ToString());
    }
    CDeterministicMNListUndo undo;
    if (!db.Read(std::make_pair(DB_EVO_UNDO, pindex->GetBlockHash()), undo)) {
        return error("%s: no masternode list undo data for block %s", __func__, pindex->GetBlockHash().ToString());
    }
    ApplyListUndo(tipList, undo);
    CDBBatch batch(db);
    batch.Write(DB_EVO_TIPLIST, tipList);
    batch.Write(DB_EVO_BEST, tipList.blockHash);
    return db.WriteBatch(batch);
}

bool CDeterministicMNManager::ReplayBlock(const CBlockIndex* pindex, const CChainParams& chainparams)
{
    // Blocks of the active chain were validated before: apply their special transactions without checks.
    CBlock block;
    if (!ReadBlockFromDisk(block, pindex, chainparams.GetConsensus())) return error("%s: failed to read block %d", __func__, pindex->nHeight);
    CDeterministicMNList newList = tipList;
    newList.nHeight = pindex->nHeight;
    newList.blockHash = pindex->GetBlockHash();
    const bool fDeploymentActive = pindex->pprev && IsNativeMasternodesActive(pindex->pprev, chainparams.GetConsensus());
    for (const auto& ptx : block.vtx) {
        const CTransaction& tx = *ptx;
        if (!tx.IsCoinBase()) {
            for (const auto& in : tx.vin) {
                const CDeterministicMN* mn = newList.GetByCollateral(in.prevout);
                if (mn) newList.mnMap.erase(mn->proTxHash);
            }
        }
        if (fDeploymentActive && tx.GetSpecialType() != TRANSACTION_NORMAL && !tx.IsCoinBase()) {
            CValidationState state;
            if (!CheckAndApplySpecialTx(tx, pindex->nHeight, nullptr, chainparams.GetConsensus(), newList, state)) {
                return error("%s: block %d: %s", __func__, pindex->nHeight, FormatStateMessage(state));
            }
        }
    }
    if (fDeploymentActive) {
        CValidationState state;
        if (!ProcessCoinbaseChainLock(block, pindex, chainparams.GetConsensus(), newList, state, false)) return false;
    }
    if (!WriteBlock(pindex, tipList, newList)) return false;
    tipList = std::move(newList);
    return true;
}

bool CDeterministicMNManager::Init(const CChainParams& chainparams)
{
    LOCK(cs_main);
    signingSetCache.clear();
    const CBlockIndex* tip = chainActive.Tip();
    uint256 best;
    if (!db.Read(DB_EVO_BEST, best) || !db.Read(DB_EVO_TIPLIST, tipList)) {
        best.SetNull();
        tipList = CDeterministicMNList();
    }

    if (tip == nullptr) {
        // -reindex: the genesis block is connected later
        tipList = CDeterministicMNList();
        fReady = true;
        return true;
    }

    if (best.IsNull()) {
        // A new evo database on an existing chain: the list is empty until the deployment is active.
        const Consensus::Params& params = chainparams.GetConsensus();
        int nStart;
        if (!IsNativeMasternodesActive(tip, params)) {
            nStart = tip->nHeight + 1;
        } else {
            int lo = 0, hi = tip->nHeight; // first height whose block is under the active rules
            while (lo < hi) {
                int mid = (lo + hi) / 2;
                const CBlockIndex* prev = mid == 0 ? nullptr : chainActive[mid - 1];
                if (prev && IsNativeMasternodesActive(prev, params)) hi = mid; else lo = mid + 1;
            }
            nStart = std::max(1, lo);
        }
        tipList = CDeterministicMNList();
        tipList.blockHash = chainActive[nStart - 1]->GetBlockHash();
        tipList.nHeight = nStart - 1;
        CDBBatch batch(db);
        batch.Write(DB_EVO_TIPLIST, tipList);
        batch.Write(DB_EVO_BEST, tipList.blockHash);
        if (!db.WriteBatch(batch)) return error("%s: failed to write the evo database", __func__);
        best = tipList.blockHash;
        LogPrintf("Masternode list: new evo database, starting at height %d\n", tipList.nHeight);
    }

    // Undo blocks the chain state no longer has (the evo database can be ahead after a crash or a rewind).
    while (true) {
        BlockMap::iterator mi = mapBlockIndex.find(tipList.blockHash);
        if (mi != mapBlockIndex.end() && chainActive.Contains(mi->second)) break;
        CDeterministicMNListUndo undo;
        if (!db.Read(std::make_pair(DB_EVO_UNDO, tipList.blockHash), undo)) {
            return error("%s: the evo database is not on the active chain and has no undo data; restart with -reindex-chainstate", __func__);
        }
        LogPrintf("Masternode list: undoing block %s\n", tipList.blockHash.ToString());
        ApplyListUndo(tipList, undo);
    }

    // Replay blocks the evo database has not seen.
    BlockMap::iterator mi = mapBlockIndex.find(tipList.blockHash);
    int nFrom = mi->second->nHeight + 1;
    if (nFrom <= tip->nHeight) LogPrintf("Masternode list: replaying blocks %d to %d\n", nFrom, tip->nHeight);
    for (int h = nFrom; h <= tip->nHeight; h++) {
        if (!ReplayBlock(chainActive[h], chainparams)) return false;
    }
    CDBBatch batch(db);
    batch.Write(DB_EVO_TIPLIST, tipList);
    batch.Write(DB_EVO_BEST, tipList.blockHash);
    if (!db.WriteBatch(batch)) return error("%s: failed to write the evo database", __func__);
    fReady = true;
    LogPrintf("Masternode list: %d masternodes at height %d\n", tipList.size(), tipList.nHeight);
    return true;
}
