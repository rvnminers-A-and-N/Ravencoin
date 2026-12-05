// Copyright (c) 2019-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "llmq/chainlocks.h"
#include "streams.h"

#include "chain.h"
#include "chainparams.h"
#include "evo/deterministicmns.h"
#include "evo/specialtx.h"
#include "hash.h"
#include "masternode/activemasternode.h"
#include "netmessagemaker.h"
#include "protocol.h"
#include "scheduler.h"
#include "univalue.h"
#include "util.h"
#include "validation.h"

std::unique_ptr<CChainLocksHandler> chainLocksHandler;

uint256 ChainLockSignHash(int32_t nHeight, const uint256& blockHash, const uint256& baseBlockHash)
{
    CHashWriter hw(SER_GETHASH, 0);
    hw << std::string("clsig") << nHeight << blockHash << baseBlockHash;
    return hw.GetHash();
}

size_t CChainLockSig::CountSigners() const
{
    size_t n = 0;
    for (bool b : signers) n += b;
    return n;
}

std::string CChainLockSig::ToString() const
{
    return strprintf("CChainLockSig(nHeight=%d, blockHash=%s, baseBlockHash=%s, signers=%d/%d)", nHeight,
        blockHash.ToString(), baseBlockHash.ToString(), CountSigners(), signers.size());
}

bool VerifyChainLockSig(const CChainLockSig& clsig, const std::vector<CDeterministicMN>& set, int nMinSigners, std::string& strReason)
{
    if (set.empty() || set.size() < (size_t)nMinSigners) {
        strReason = "set-too-small";
        return false;
    }
    if (clsig.signers.size() != set.size()) {
        strReason = "bad-bitmap-size";
        return false;
    }
    std::vector<CBLSPublicKey> keys;
    for (size_t i = 0; i < set.size(); i++) {
        if (clsig.signers[i]) keys.push_back(set[i].state.pubKeyOperator);
    }
    if (!ChainLockQuorumReached(keys.size(), set.size())) {
        strReason = "too-few-signers";
        return false;
    }
    if (!clsig.sig.VerifySameMessage(keys, ChainLockSignHash(clsig.nHeight, clsig.blockHash, clsig.baseBlockHash), BLSDomain::CHAINLOCK)) {
        strReason = "bad-sig";
        return false;
    }
    return true;
}

namespace {
const CBlockIndex* LookupBlock(const uint256& hash)
{
    AssertLockHeld(cs_main);
    BlockMap::const_iterator mi = mapBlockIndex.find(hash);
    return mi == mapBlockIndex.end() ? nullptr : mi->second;
}

/**
 * Check the parts of a CLSIG or share that depend on the block index: the base block is known and at the base height of
 * the period, and the block (if known) is at nHeight on top of the base. Returns a misbehaviour score, -1 if the base
 * is unknown (retry later), 0 if fine.
 */
int CheckLockContext(int32_t nHeight, const uint256& blockHash, const uint256& baseBlockHash, std::string& strReason)
{
    AssertLockHeld(cs_main);
    int nBaseHeight = ChainLockBaseHeight(nHeight);
    if (nBaseHeight < 0) {
        strReason = "bad-height";
        return 10;
    }
    const CBlockIndex* pbase = LookupBlock(baseBlockHash);
    if (!pbase) {
        strReason = "unknown-base";
        return -1;
    }
    if (pbase->nHeight != nBaseHeight) {
        strReason = "bad-base-height";
        return 10;
    }
    const CBlockIndex* pblock = LookupBlock(blockHash);
    if (pblock && (pblock->nHeight != nHeight || pblock->GetAncestor(nBaseHeight) != pbase)) {
        strReason = "bad-base";
        return 10;
    }
    return 0;
}
} // namespace

CChainLocksHandler::CChainLocksHandler()
{
    fEnforce = gArgs.GetBoolArg("-chainlocks", DEFAULT_CHAINLOCKS);
    if (!fEnforce) LogPrintf("ChainLocks: not enforced (-chainlocks=0), this node follows work only\n");
}

void CChainLocksHandler::Start(CScheduler& scheduler)
{
    scheduler.scheduleEvery(std::bind(&CChainLocksHandler::Tick, this), 200);
}

void CChainLocksHandler::UpdatedBlockTip(const CBlockIndex* pindexNew, const CBlockIndex* pindexFork, bool fInitialDownload)
{
    LOCK(cs_main);
    fTipChanged = true;
}

void CChainLocksHandler::LearnFromChain()
{
    std::vector<unsigned char> vch;
    int nHeight = -1;
    {
        LOCK(cs_main);
        if (!deterministicMNManager) return;
        deterministicMNManager->GetLastCbChainLock(vch, nHeight);
        if (nHeight <= nLearnedCbHeight || nHeight <= bestChainLock.nHeight || vch.empty()) return;
        nLearnedCbHeight = nHeight;
    }
    CChainLockSig clsig;
    try {
        CDataStream ss(vch, SER_NETWORK, PROTOCOL_VERSION);
        ss >> clsig;
    } catch (const std::exception&) {
        return;
    }
    std::string strReason;
    int nDoS = 0;
    if (ProcessNewChainLock(clsig, -1, strReason, nDoS))
        LogPrint(BCLog::CHAINLOCKS, "ChainLocks: learned %s from the chain\n", clsig.ToString());
}

void CChainLocksHandler::Tick()
{
    LearnFromChain();
    TrySignTip();
    RetryPending();
    EnforceIfNeeded();
    bool fReset;
    {
        LOCK(cs_main);
        if (nSuspendedHeight >= 0 && BestLockUsable()) {
            LogPrintf("ChainLocks: the ChainLock at height %d applies again; the suspension ends\n", bestChainLock.nHeight);
            nSuspendedHeight = -1;
            nSuspendedTime = 0;
        }
        fReset = fResetCandidates;
        fResetCandidates = false;
    }
    if (fReset) ResetChainLockCandidates(GetParams());
    LOCK(cs_main);
    const CBlockIndex* tip = chainActive.Tip();
    if (tip) {
        int nMin = tip->nHeight - 2 * CHAINLOCK_PERIOD;
        for (auto it = shares.begin(); it != shares.end();) {
            if (std::get<0>(it->first) < nMin) it = shares.erase(it); else ++it;
        }
        while (!signedHeights.empty() && signedHeights.begin()->first < nMin) signedHeights.erase(signedHeights.begin());
    }
    if (seenShares.size() > 50000) seenShares.clear();
    if (seenChainLocks.size() > 10000) seenChainLocks.clear();
}

namespace {
/** cs_main: is pindex or an ancestor off the active chain marked invalid? */
bool BlockOrAncestorFailed(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    for (const CBlockIndex* p = pindex; p && !chainActive.Contains(p); p = p->pprev) {
        if (p->nStatus & BLOCK_FAILED_MASK) return true;
    }
    return false;
}
} // namespace

bool CChainLocksHandler::BestLockUsable() const
{
    AssertLockHeld(cs_main);
    if (bestChainLock.IsNull()) return false;
    const CBlockIndex* pindex = LookupBlock(bestChainLock.blockHash);
    // KE-23 rule 1: a lock is only applied to a block this node has and does not find invalid
    return pindex && (pindex->nStatus & BLOCK_HAVE_DATA) && !BlockOrAncestorFailed(pindex);
}

bool CChainLocksHandler::IsLockedChainBlock(const CBlockIndex* pindex) const
{
    AssertLockHeld(cs_main);
    if (bestChainLock.IsNull()) return false;
    const CBlockIndex* pblock = LookupBlock(bestChainLock.blockHash);
    return pblock && pblock->nHeight >= pindex->nHeight && pblock->GetAncestor(pindex->nHeight) == pindex;
}

void CChainLocksHandler::BlockInvalidated(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    if (!IsLockedChainBlock(pindex)) return;
    // KE-23 rule 2: the locked chain is invalid under our rules. Stop applying the lock and ignore locks at its
    // height and below until a lock on the chain we now follow arrives.
    LogPrintf("ChainLocks: block %s at height %d is invalid and the ChainLock at height %d (%s) builds on it; "
        "locks at height %d and below are suspended until a lock on the chain this node follows arrives\n",
        pindex->GetBlockHash().ToString(), pindex->nHeight, bestChainLock.nHeight, bestChainLock.blockHash.ToString(),
        bestChainLock.nHeight);
    nSuspendedHeight = bestChainLock.nHeight;
    nSuspendedTime = GetTime();
    lastInvalidLock = bestChainLock;
    // The lock stays as the best one but is not applied while its block is invalid (rule 1); a lock on the chain
    // this node follows replaces it even at a lower height. reconsiderblock makes it apply again.
    fEnforcePending = false;
    fResetCandidates = true;
}

bool CChainLocksHandler::BestLockFailed() const
{
    AssertLockHeld(cs_main);
    if (bestChainLock.IsNull()) return false;
    const CBlockIndex* pindex = LookupBlock(bestChainLock.blockHash);
    return pindex && BlockOrAncestorFailed(pindex);
}

bool CChainLocksHandler::HasConflictingChainLock(const CBlockIndex* pindex) const
{
    AssertLockHeld(cs_main);
    if (!fEnforce || !BestLockUsable() || pindex->nHeight < bestChainLock.nHeight) return false;
    return pindex->GetAncestor(bestChainLock.nHeight)->GetBlockHash() != bestChainLock.blockHash;
}

bool CChainLocksHandler::IsConflictingBlock(const CBlockIndex* pindex) const
{
    AssertLockHeld(cs_main);
    if (!fEnforce || pindex->nHeight != bestChainLock.nHeight || !BestLockUsable()) return false;
    return pindex->GetBlockHash() != bestChainLock.blockHash;
}

void CChainLocksHandler::AcceptedBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    if (!bestChainLock.IsNull() && pindex->GetBlockHash() == bestChainLock.blockHash) fEnforcePending = true;
}

void CChainLocksHandler::EnforceIfNeeded()
{
    int nHeight;
    uint256 hash;
    {
        LOCK(cs_main);
        if (!fEnforce || !BestLockUsable()) return;
        // Also when the active chain conflicts with the lock without a new lock or block, e.g. after reconsiderblock
        bool fConflict = chainActive.Height() >= bestChainLock.nHeight &&
                         chainActive[bestChainLock.nHeight]->GetBlockHash() != bestChainLock.blockHash;
        if (!fEnforcePending && !fConflict) return;
        fEnforcePending = false;
        nHeight = bestChainLock.nHeight;
        hash = bestChainLock.blockHash;
    }
    if (!EnforceChainLock(GetParams(), nHeight, hash)) {
        LogPrintf("%s: failed to enforce the ChainLock at height %d\n", __func__, nHeight);
    }
}

void CChainLocksHandler::TrySignTip()
{
    if (!activeMasternode || !activeMasternode->IsConfigured()) return;
    CChainLockSigShare share;
    {
        LOCK(cs_main);
        if (!fTipChanged) return;
        fTipChanged = false;
        if (IsInitialBlockDownload() || !deterministicMNManager || !deterministicMNManager->IsReady()) return;
        const CBlockIndex* tip = chainActive.Tip();
        if (!tip || tip->nHeight < 2 || !IsNativeMasternodesActive(tip, GetParams().GetConsensus())) return;
        // Sign only a block our own validation connected, and only once it is two deep.
        int32_t nHeight = tip->nHeight - 2;
        int nBaseHeight = ChainLockBaseHeight(nHeight);
        if (nBaseHeight < 0 || signedHeights.count(nHeight)) return;
        if (!bestChainLock.IsNull() && bestChainLock.nHeight >= nHeight) return;
        const CBlockIndex* pindex = chainActive[nHeight];
        const CBlockIndex* pbase = chainActive[nBaseHeight];
        std::vector<CDeterministicMN> set;
        if (!deterministicMNManager->GetSigningSet(pbase->GetBlockHash(), set)) return;
        int nIndex = -1;
        for (size_t i = 0; i < set.size(); i++) {
            if (set[i].state.pubKeyOperator == activeMasternode->GetOperatorPublicKey()) {
                nIndex = i;
                break;
            }
        }
        if (nIndex < 0) return;
        share.nHeight = nHeight;
        share.blockHash = pindex->GetBlockHash();
        share.baseBlockHash = pbase->GetBlockHash();
        share.nSignerIndex = (uint16_t)nIndex;
        share.sig = activeMasternode->GetOperatorKey().Sign(ChainLockSignHash(nHeight, share.blockHash, share.baseBlockHash), BLSDomain::CHAINLOCK);
        signedHeights[nHeight] = share.blockHash;
        LogPrint(BCLog::CHAINLOCKS, "%s: signing block %s at height %d as member %d of %d\n", __func__,
            share.blockHash.ToString(), nHeight, nIndex, set.size());
    }
    ProcessShare(share, -1);
}

int CChainLocksHandler::ProcessShare(const CChainLockSigShare& share, NodeId from)
{
    uint256 hash = share.GetHash();
    std::vector<CDeterministicMN> set;
    {
        LOCK(cs_main);
        if (seenShares.count(hash)) return 0;
        const CBlockIndex* tip = chainActive.Tip();
        if (!tip || share.nHeight > tip->nHeight + 1 || share.nHeight < tip->nHeight - 2 * CHAINLOCK_PERIOD) return 0;
        if (!bestChainLock.IsNull() && share.nHeight <= bestChainLock.nHeight) {
            seenShares.insert(hash);
            return 0;
        }
        std::string strReason;
        int nDoS = CheckLockContext(share.nHeight, share.blockHash, share.baseBlockHash, strReason);
        if (nDoS != 0) return std::max(nDoS, 0);
        if (!deterministicMNManager || !deterministicMNManager->GetSigningSet(share.baseBlockHash, set)) return 0;
        if (share.nSignerIndex >= set.size()) return 10;
    }
    if (!share.sig.Verify(set[share.nSignerIndex].state.pubKeyOperator, ChainLockSignHash(share.nHeight, share.blockHash, share.baseBlockHash), BLSDomain::CHAINLOCK)) {
        LOCK(cs_main);
        seenShares.insert(hash);
        return 10;
    }
    CChainLockSig clsig;
    {
        LOCK(cs_main);
        if (!seenShares.insert(hash).second) return 0;
        auto& m = shares[std::make_tuple(share.nHeight, share.blockHash, share.baseBlockHash)];
        if (m.count(share.nSignerIndex)) return 0;
        m[share.nSignerIndex] = share.sig;
        if (ChainLockQuorumReached(m.size(), set.size()) && (int)set.size() >= GetParams().GetConsensus().nChainLockMinSigners &&
            (bestChainLock.IsNull() || bestChainLock.nHeight < share.nHeight)) {
            clsig.nHeight = share.nHeight;
            clsig.blockHash = share.blockHash;
            clsig.baseBlockHash = share.baseBlockHash;
            clsig.signers.assign(set.size(), false);
            std::vector<CBLSSignature> sigs;
            for (const auto& p : m) {
                clsig.signers[p.first] = true;
                sigs.push_back(p.second);
            }
            clsig.sig = CBLSSignature::Aggregate(sigs);
        }
    }
    Relay(NetMsgType::CLSIGSHARE, hash, nullptr, &share, from);
    if (!clsig.IsNull()) {
        std::string strReason;
        int nDoS = 0;
        if (ProcessNewChainLock(clsig, -1, strReason, nDoS)) {
            LogPrint(BCLog::CHAINLOCKS, "%s: aggregated %s\n", __func__, clsig.ToString());
        }
    }
    return 0;
}

bool CChainLocksHandler::ProcessNewChainLock(const CChainLockSig& clsig, NodeId from, std::string& strReason, int& nDoS)
{
    nDoS = 0;
    uint256 hash = clsig.GetHash();
    std::vector<CDeterministicMN> set;
    {
        LOCK(cs_main);
        if (seenChainLocks.count(hash)) {
            strReason = "already-seen";
            return false;
        }
        if (!bestChainLock.IsNull() && clsig.nHeight <= bestChainLock.nHeight && !BestLockFailed()) {
            strReason = "not-newer";
            return false;
        }
        int n = CheckLockContext(clsig.nHeight, clsig.blockHash, clsig.baseBlockHash, strReason);
        if (n < 0) {
            KeepPending(clsig);
            return false;
        }
        if (n > 0) {
            nDoS = n;
            return false;
        }
        if (!deterministicMNManager || !deterministicMNManager->GetSigningSet(clsig.baseBlockHash, set)) {
            strReason = "unknown-set";
            return false;
        }
    }
    if (!VerifyChainLockSig(clsig, set, GetParams().GetConsensus().nChainLockMinSigners, strReason)) {
        nDoS = 10;
        LOCK(cs_main);
        seenChainLocks.insert(hash);
        return false;
    }
    {
        LOCK(cs_main);
        if (!bestChainLock.IsNull() && clsig.nHeight <= bestChainLock.nHeight && !BestLockFailed()) {
            strReason = "not-newer";
            return false;
        }
        const CBlockIndex* pblock = LookupBlock(clsig.blockHash);
        const CBlockIndex* pbest = bestChainLock.IsNull() ? nullptr : LookupBlock(bestChainLock.blockHash);
        if (!pblock && pbest) {
            // Whether it conflicts with our lock is only known with the block: wait for it
            strReason = "unknown-block";
            KeepPending(clsig);
            return false;
        }
        seenChainLocks.insert(hash);
        if (pblock && BlockOrAncestorFailed(pblock)) {
            // KE-23 rule 1: validity comes first. Recorded and logged, never enforced.
            LogPrintf("ChainLocks: %s is for a block this node finds invalid; recorded, not enforced (peer=%d)\n",
                clsig.ToString(), from);
            lastInvalidLock = clsig;
            strReason = "invalid-block";
            return false;
        }
        if (nSuspendedHeight >= 0) {
            if (!pblock || !chainActive.Contains(pblock)) {
                strReason = "suspended";
                return false;
            }
            LogPrintf("ChainLocks: %s is on the chain this node follows; the suspension from height %d ends\n",
                clsig.ToString(), nSuspendedHeight);
            nSuspendedHeight = -1;
            nSuspendedTime = 0;
        }
        if (pblock && pbest && !BestLockFailed() && pblock->GetAncestor(pbest->nHeight) != pbest) {
            // More than 60% of a set signed two conflicting chains: never reorg an older lock.
            LogPrintf("%s: CLSIG %s conflicts with the older lock %s, ignored (peer=%d)\n", __func__,
                clsig.ToString(), bestChainLock.ToString(), from);
            strReason = "conflicts-with-lock";
            return false;
        }
        bestChainLock = clsig;
        fEnforcePending = true;
        LogPrint(BCLog::CHAINLOCKS, "%s: new best %s (peer=%d)\n", __func__, clsig.ToString(), from);
    }
    Relay(NetMsgType::CLSIG, hash, &clsig, nullptr, from);
    return true;
}

void CChainLocksHandler::KeepPending(const CChainLockSig& clsig)
{
    AssertLockHeld(cs_main);
    if (pendingChainLock.IsNull() || clsig.nHeight > pendingChainLock.nHeight) pendingChainLock = clsig;
}

void CChainLocksHandler::RetryPending()
{
    CChainLockSig clsig;
    {
        LOCK(cs_main);
        if (pendingChainLock.IsNull()) return;
        if (!bestChainLock.IsNull() && pendingChainLock.nHeight <= bestChainLock.nHeight) {
            pendingChainLock = CChainLockSig();
            return;
        }
        if (!LookupBlock(pendingChainLock.baseBlockHash) || (!bestChainLock.IsNull() && !LookupBlock(pendingChainLock.blockHash))) return;
        clsig = pendingChainLock;
        pendingChainLock = CChainLockSig();
    }
    std::string strReason;
    int nDoS = 0;
    ProcessNewChainLock(clsig, -1, strReason, nDoS);
}

void CChainLocksHandler::Relay(const std::string& strCommand, const uint256& hash, const CChainLockSig* clsig, const CChainLockSigShare* share, NodeId from)
{
    if (!g_connman) return;
    g_connman->ForEachNode([&](CNode* pnode) {
        if (pnode->GetId() == from || !pnode->fSuccessfullyConnected || pnode->fDisconnect) return;
        CNetMsgMaker msgMaker(pnode->GetSendVersion());
        if (clsig) g_connman->PushMessage(pnode, msgMaker.Make(NetMsgType::CLSIG, *clsig));
        if (share) g_connman->PushMessage(pnode, msgMaker.Make(NetMsgType::CLSIGSHARE, *share));
    });
}

void CChainLocksHandler::PushBestChainLock(CNode* pnode, CConnman* connman)
{
    CChainLockSig clsig = GetBestChainLock();
    if (clsig.IsNull()) return;
    connman->PushMessage(pnode, CNetMsgMaker(pnode->GetSendVersion()).Make(NetMsgType::CLSIG, clsig));
}

int CChainLocksHandler::ProcessMessage(CNode* pfrom, const std::string& strCommand, CDataStream& vRecv)
{
    if (strCommand == NetMsgType::CLSIG) {
        CChainLockSig clsig;
        vRecv >> clsig;
        std::string strReason;
        int nDoS = 0;
        if (!ProcessNewChainLock(clsig, pfrom->GetId(), strReason, nDoS) && nDoS > 0) {
            LogPrint(BCLog::CHAINLOCKS, "%s: invalid CLSIG from peer=%d: %s\n", __func__, pfrom->GetId(), strReason);
        }
        return nDoS;
    }
    if (strCommand == NetMsgType::CLSIGSHARE) {
        CChainLockSigShare share;
        vRecv >> share;
        return ProcessShare(share, pfrom->GetId());
    }
    return 0;
}

CChainLockSig CChainLocksHandler::GetBestChainLock() const
{
    LOCK(cs_main);
    return bestChainLock;
}

void CChainLocksHandler::GetStatus(UniValue& obj) const
{
    LOCK(cs_main);
    obj.setObject();
    obj.push_back(Pair("height", bestChainLock.nHeight));
    if (!bestChainLock.IsNull()) {
        obj.push_back(Pair("blockhash", bestChainLock.blockHash.ToString()));
        obj.push_back(Pair("basehash", bestChainLock.baseBlockHash.ToString()));
        obj.push_back(Pair("signers", (int)bestChainLock.CountSigners()));
        obj.push_back(Pair("setsize", (int)bestChainLock.signers.size()));
        obj.push_back(Pair("known_block", LookupBlock(bestChainLock.blockHash) != nullptr));
        obj.push_back(Pair("enforced", fEnforce && BestLockUsable()));
    }
    obj.push_back(Pair("chainlocks_enabled", fEnforce));
    if (nSuspendedHeight >= 0) {
        UniValue sus(UniValue::VOBJ);
        sus.push_back(Pair("height", nSuspendedHeight));
        sus.push_back(Pair("time", nSuspendedTime));
        obj.push_back(Pair("suspended", sus));
    }
    if (!lastInvalidLock.IsNull()) {
        UniValue inv(UniValue::VOBJ);
        inv.push_back(Pair("height", lastInvalidLock.nHeight));
        inv.push_back(Pair("blockhash", lastInvalidLock.blockHash.ToString()));
        obj.push_back(Pair("last_invalid", inv));
    }
}
