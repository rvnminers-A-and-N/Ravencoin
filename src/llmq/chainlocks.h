// Copyright (c) 2019-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_LLMQ_CHAINLOCKS_H
#define RAVEN_LLMQ_CHAINLOCKS_H

// ChainLocks without DKG: a ChainLock (CLSIG) is the aggregate of plain BLS signatures of more than 60% of a
// deterministic signing set, with a bitmap of who signed. Masternodes sign the block two below their own valid tip;
// any node aggregates the signature shares (CLSIGSHARE) into a CLSIG. A node with a valid CLSIG for block B at height
// H connects no other block at H (it may still reorg above H by work).

#include "bls/bls.h"
#include "net.h"
#include "serialize.h"
#include "sync.h"
#include "uint256.h"
#include "validationinterface.h"

#include <map>
#include <set>
#include <string>
#include <vector>

class CBlockIndex;
class CChainParams;
class CDeterministicMN;
class CScheduler;
class UniValue;

/** More than 60% of the signing set must sign. */
inline bool ChainLockQuorumReached(size_t nSigners, size_t nSetSize) { return nSetSize > 0 && nSigners * 5 > nSetSize * 3; }

/** The message every signer of a ChainLock signs. */
uint256 ChainLockSignHash(int32_t nHeight, const uint256& blockHash, const uint256& baseBlockHash);

/** A ChainLock: height, block, the set's base block, who signed (one bit per set member) and the aggregate signature. */
class CChainLockSig
{
public:
    int32_t nHeight{-1};
    uint256 blockHash;
    uint256 baseBlockHash;
    std::vector<bool> signers;
    CBLSSignature sig;

    template <typename Stream>
    void Serialize(Stream& s) const
    {
        s << nHeight << blockHash << baseBlockHash;
        WriteCompactSize(s, signers.size());
        std::vector<unsigned char> bytes((signers.size() + 7) / 8, 0);
        for (size_t i = 0; i < signers.size(); i++) if (signers[i]) bytes[i / 8] |= (1 << (i % 8));
        s.write((const char*)bytes.data(), bytes.size());
        s << sig;
    }

    template <typename Stream>
    void Unserialize(Stream& s)
    {
        s >> nHeight >> blockHash >> baseBlockHash;
        uint64_t n = ReadCompactSize(s);
        if (n > 400) throw std::ios_base::failure("CLSIG signer bitmap too large");
        std::vector<unsigned char> bytes((n + 7) / 8, 0);
        s.read((char*)bytes.data(), bytes.size());
        signers.assign(n, false);
        for (size_t i = 0; i < n; i++) signers[i] = (bytes[i / 8] >> (i % 8)) & 1;
        if (n % 8 && (bytes.back() >> (n % 8))) throw std::ios_base::failure("CLSIG signer bitmap padding not zero");
        s >> sig;
    }

    bool IsNull() const { return nHeight < 0; }
    size_t CountSigners() const;
    uint256 GetHash() const { return SerializeHash(*this); }
    std::string ToString() const;
};

/** One masternode's signature share of a ChainLock. */
class CChainLockSigShare
{
public:
    int32_t nHeight{-1};
    uint256 blockHash;
    uint256 baseBlockHash;
    uint16_t nSignerIndex{0};   //!< position in the signing set
    CBLSSignature sig;

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nHeight);
        READWRITE(blockHash);
        READWRITE(baseBlockHash);
        READWRITE(nSignerIndex);
        READWRITE(sig);
    }

    uint256 GetHash() const { return SerializeHash(*this); }
};

/**
 * Check a CLSIG against a signing set: the bitmap covers the set, more than 60% signed, and the aggregate signature
 * verifies against the sum of the signers' operator keys. nMinSigners is the smallest set that may lock.
 */
bool VerifyChainLockSig(const CChainLockSig& clsig, const std::vector<CDeterministicMN>& set, int nMinSigners, std::string& strReason);

/** -chainlocks default: enforce ChainLocks */
static const bool DEFAULT_CHAINLOCKS = true;

class CChainLocksHandler : public CValidationInterface
{
public:
    CChainLocksHandler();

    void Start(CScheduler& scheduler);

    /** P2P: clsig and clsigshare. Returns a misbehaviour score for the peer. */
    int ProcessMessage(CNode* pfrom, const std::string& strCommand, CDataStream& vRecv);
    /** P2P: a new peer gets our best CLSIG. */
    void PushBestChainLock(CNode* pnode, CConnman* connman);

    /**
     * Process a CLSIG (from a peer, from a block or aggregated here). Returns false with a reason if it is not
     * accepted; nDoS is set for invalid ones.
     */
    bool ProcessNewChainLock(const CChainLockSig& clsig, NodeId from, std::string& strReason, int& nDoS);
    /** Process a signature share; aggregates once more than 60% of the set signed. */
    int ProcessShare(const CChainLockSigShare& share, NodeId from);

    /** Validation (cs_main): does pindex's chain go through another block at the enforced lock's height? */
    bool HasConflictingChainLock(const CBlockIndex* pindex) const;
    /** Validation (cs_main): is pindex itself the block at the enforced lock's height that is not the locked one? */
    bool IsConflictingBlock(const CBlockIndex* pindex) const;
    /** Validation: a block was accepted; a lock waiting for it may now be enforced. */
    void AcceptedBlock(const CBlockIndex* pindex);
    /**
     * Validation (cs_main): pindex was found invalid or invalidated. If the best lock's block is pindex or descends
     * from it, locking is suspended at that height and below until a lock on the chain we follow arrives (KE-23 rule 2).
     */
    void BlockInvalidated(const CBlockIndex* pindex);
    /** cs_main: is pindex the locked block or one of its ancestors? */
    bool IsLockedChainBlock(const CBlockIndex* pindex) const;
    /** cs_main: is the best lock's block (or an ancestor of it) marked invalid here? */
    bool BestLockFailed() const;
    bool IsEnforcing() const { return fEnforce; }

    /** The best CLSIG (null if none) and its state, for RPC. */
    void GetStatus(UniValue& obj) const;
    CChainLockSig GetBestChainLock() const;

    void UpdatedBlockTip(const CBlockIndex* pindexNew, const CBlockIndex* pindexFork, bool fInitialDownload) override;

private:
    void Tick();
    void TrySignTip();
    void EnforceIfNeeded();
    void KeepPending(const CChainLockSig& clsig);
    void RetryPending();
    void Relay(const std::string& strCommand, const uint256& hash, const CChainLockSig* clsig, const CChainLockSigShare* share, NodeId from);
    /** cs_main: the block of the best lock is known with data and not failed. */
    bool BestLockUsable() const;

    // All state is guarded by cs_main.
    CChainLockSig bestChainLock;
    //! a CLSIG that could not be checked yet (unknown base block, or unknown block while we hold a lock)
    CChainLockSig pendingChainLock;
    bool fEnforcePending{false};
    //! false with -chainlocks=0: follow work only (locks are still checked and relayed)
    bool fEnforce{DEFAULT_CHAINLOCKS};
    //! KE-23 rule 2: locks at this height and below are ignored until a lock on our chain arrives (-1: none)
    int nSuspendedHeight{-1};
    int64_t nSuspendedTime{0};
    //! the last lock found to be for an invalid block (recorded, never enforced)
    CChainLockSig lastInvalidLock;
    //! candidates must be re-added after a lock was lifted
    bool fResetCandidates{false};
    bool fTipChanged{false};
    //! the newest coinbase ChainLock height already offered to ProcessNewChainLock
    int nLearnedCbHeight{-1};
    void LearnFromChain();
    std::set<uint256> seenChainLocks;
    std::set<uint256> seenShares;
    //! (height, block, base) -> signer index -> signature
    std::map<std::tuple<int32_t, uint256, uint256>, std::map<uint16_t, CBLSSignature>> shares;
    //! heights this masternode signed, and the block it signed
    std::map<int32_t, uint256> signedHeights;
};

extern std::unique_ptr<CChainLocksHandler> chainLocksHandler;

/** validation.cpp: disconnect active blocks that conflict with a lock at (nHeight, hash), then activate the best chain. */
bool EnforceChainLock(const CChainParams& chainparams, int nHeight, const uint256& hash);
/** validation.cpp: re-add every valid block as a tip candidate (after a lock is lifted) and activate the best chain. */
bool ResetChainLockCandidates(const CChainParams& chainparams);

#endif // RAVEN_LLMQ_CHAINLOCKS_H
