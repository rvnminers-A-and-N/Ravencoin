// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "evo/cbchainlock.h"

#include "chain.h"
#include "chainparams.h"
#include "consensus/validation.h"
#include "evo/deterministicmns.h"
#include "llmq/chainlocks.h"
#include "primitives/block.h"
#include "streams.h"
#include "util.h"
#include "validation.h"
#include "version.h"

#include <string.h>

CScript MakeCoinbaseChainLockScript(const CChainLockSig& clsig)
{
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << clsig;
    std::vector<unsigned char> data(CBCHAINLOCK_MAGIC, CBCHAINLOCK_MAGIC + 4);
    data.insert(data.end(), ss.begin(), ss.end());
    return CScript() << OP_RETURN << data;
}

int FindCoinbaseChainLock(const CBlock& block, CChainLockSig& clsig)
{
    if (block.vtx.empty()) return 0;
    int nFound = 0;
    for (const auto& out : block.vtx[0]->vout) {
        const CScript& s = out.scriptPubKey;
        CScript::const_iterator pc = s.begin();
        opcodetype op;
        std::vector<unsigned char> data;
        if (!s.GetOp(pc, op) || op != OP_RETURN) continue;
        if (!s.GetOp(pc, op, data) || data.size() < 4 || memcmp(data.data(), CBCHAINLOCK_MAGIC, 4) != 0) continue;
        if (++nFound > 1) return -1;
        try {
            CDataStream ss(std::vector<unsigned char>(data.begin() + 4, data.end()), SER_NETWORK, PROTOCOL_VERSION);
            ss >> clsig;
            if (!ss.empty() || pc != s.end()) return -1;
        } catch (const std::exception&) {
            return -1;
        }
    }
    return nFound;
}

bool CoinbaseChainLockFits(const CChainLockSig& clsig, const CBlockIndex* pindexPrev, const CDeterministicMNList& list)
{
    AssertLockHeld(cs_main);
    if (clsig.IsNull() || clsig.nHeight <= list.nLastCbClHeight) return false;
    int nHeight = pindexPrev->nHeight + 1;
    if (clsig.nHeight >= nHeight || nHeight - clsig.nHeight > CBCHAINLOCK_MAX_DEPTH) return false;
    const CBlockIndex* pblock = pindexPrev->GetAncestor(clsig.nHeight);
    return pblock && pblock->GetBlockHash() == clsig.blockHash;
}

bool ProcessCoinbaseChainLock(const CBlock& block, const CBlockIndex* pindex, const Consensus::Params& params,
                              CDeterministicMNList& list, CValidationState& state, bool fCheck)
{
    AssertLockHeld(cs_main);
    CChainLockSig clsig;
    int nFound = FindCoinbaseChainLock(block, clsig);
    if (nFound == 0) return true;
    if (nFound < 0) {
        if (!fCheck) return true;
        return state.DoS(100, false, REJECT_INVALID, "bad-cbclsig-encoding");
    }
    std::vector<CDeterministicMN> set;
    if (fCheck) {
        if (!CoinbaseChainLockFits(clsig, pindex->pprev, list))
            return state.DoS(100, false, REJECT_INVALID, "bad-cbclsig-height");
        int nBase = ChainLockBaseHeight(clsig.nHeight);
        const CBlockIndex* pbase = nBase >= 0 ? pindex->pprev->GetAncestor(nBase) : nullptr;
        if (!pbase || pbase->GetBlockHash() != clsig.baseBlockHash)
            return state.DoS(100, false, REJECT_INVALID, "bad-cbclsig-base");
        if (!deterministicMNManager->GetSigningSet(clsig.baseBlockHash, set))
            return state.DoS(100, false, REJECT_INVALID, "bad-cbclsig-set");
        std::string strReason;
        if (!VerifyChainLockSig(clsig, set, params.nChainLockMinSigners, strReason))
            return state.DoS(100, false, REJECT_INVALID, "bad-cbclsig-sig", false, strReason);
    } else if (!deterministicMNManager->GetSigningSet(clsig.baseBlockHash, set) || set.size() != clsig.signers.size()) {
        return error("%s: no signing set for the coinbase ChainLock of block %d", __func__, pindex->nHeight);
    }

    list.nLastCbClHeight = clsig.nHeight;
    list.lastCbClBlockHash = clsig.blockHash;
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << clsig;
    list.vchLastCbChainLock.assign(ss.begin(), ss.end());

    // Count each locked period once, by the first lock of it that reaches the chain
    int nPeriod = ChainLockPeriod(clsig.nHeight);
    if (nPeriod <= list.nLastLockedPeriod) return true;
    list.nLastLockedPeriod = nPeriod;
    for (size_t i = 0; i < set.size(); i++) {
        auto it = list.mnMap.find(set[i].proTxHash);
        if (it == list.mnMap.end()) continue;
        CDeterministicMNState& st = it->second.state;
        if (clsig.signers[i]) {
            st.nMissedPeriods = 0;
        } else if (st.nDroppedHeight < 0) {
            st.nMissedPeriods++;
            if (st.nMissedPeriods >= MAX_MISSED_LOCKED_PERIODS) {
                st.nDroppedHeight = pindex->nHeight;
                LogPrint(BCLog::MASTERNODE, "%s: masternode %s dropped at height %d after %d locked periods without signing\n",
                    __func__, it->first.ToString(), pindex->nHeight, st.nMissedPeriods);
            }
        }
    }
    return true;
}
