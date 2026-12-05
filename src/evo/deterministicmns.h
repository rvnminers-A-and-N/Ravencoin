// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_EVO_DETERMINISTICMNS_H
#define RAVEN_EVO_DETERMINISTICMNS_H

// The deterministic masternode list (DIP3 shape): every node derives the same list for every block from the special
// transactions in the chain. The list of the active tip is kept in memory; every connected block stores an undo
// record in the evo database (evodb), and the list at every period base block is stored whole (a snapshot), because
// that list chooses the ChainLock signing set of the next period.

#include "bls/bls.h"
#include "dbwrapper.h"
#include "netaddress.h"
#include "primitives/transaction.h"
#include "pubkey.h"
#include "script/script.h"
#include "serialize.h"
#include "sync.h"
#include "uint256.h"

#include <map>
#include <memory>
#include <set>
#include <vector>

class CBlock;
class CBlockIndex;
class CChainParams;
class CCoinsViewCache;
class CValidationState;
class UniValue;
namespace Consensus { struct Params; }

class CDeterministicMNState
{
public:
    int nRegisteredHeight{-1};
    int nLastServiceHeight{-1};     //!< registration or last ProUpServTx
    int nRevokedHeight{-1};         //!< ProUpRevTx; -1 if not revoked
    uint16_t nRevocationReason{0};
    int nDroppedHeight{-1};         //!< out of signing sets until a ProUpServTx; -1 if not dropped
    int nMissedPeriods{0};          //!< locked periods in a row in the signing set without signing (coinbase locks)
    CKeyID keyIDOwner;
    CBLSPublicKey pubKeyOperator;
    CKeyID keyIDVoting;
    CService addr;
    CScript scriptPayout;
    CScript scriptOperatorPayout;

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nRegisteredHeight);
        READWRITE(nLastServiceHeight);
        READWRITE(nRevokedHeight);
        READWRITE(nRevocationReason);
        READWRITE(nDroppedHeight);
        READWRITE(nMissedPeriods);
        READWRITE(keyIDOwner);
        READWRITE(pubKeyOperator);
        READWRITE(keyIDVoting);
        READWRITE(addr);
        READWRITE(*(CScriptBase*)(&scriptPayout));
        READWRITE(*(CScriptBase*)(&scriptOperatorPayout));
    }
};

class CDeterministicMN
{
public:
    uint256 proTxHash;
    COutPoint collateralOutpoint;
    uint16_t nOperatorReward{0};
    CDeterministicMNState state;

    /** May this masternode sign ChainLocks? Not if revoked or dropped. */
    bool IsValidForSigning() const { return state.nRevokedHeight < 0 && state.nDroppedHeight < 0; }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(proTxHash);
        READWRITE(collateralOutpoint);
        READWRITE(nOperatorReward);
        READWRITE(state);
    }

    void ToJson(UniValue& obj) const;

    friend bool operator==(const CDeterministicMN& a, const CDeterministicMN& b)
    {
        return ::SerializeHash(a) == ::SerializeHash(b);
    }
};

class CDeterministicMNList
{
public:
    uint256 blockHash;
    int nHeight{-1};
    std::map<uint256, CDeterministicMN> mnMap;
    //! the newest ChainLock found in a coinbase so far (-1: none), its block and its encoding
    int nLastCbClHeight{-1};
    uint256 lastCbClBlockHash;
    std::vector<unsigned char> vchLastCbChainLock;
    //! the newest period whose lock reached the chain; missed periods are counted once per period
    int nLastLockedPeriod{-1};

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(blockHash);
        READWRITE(nHeight);
        READWRITE(mnMap);
        READWRITE(nLastCbClHeight);
        READWRITE(lastCbClBlockHash);
        READWRITE(vchLastCbChainLock);
        READWRITE(nLastLockedPeriod);
    }

    size_t size() const { return mnMap.size(); }
    const CDeterministicMN* Get(const uint256& proTxHash) const;
    const CDeterministicMN* GetByCollateral(const COutPoint& outpoint) const;
    const CDeterministicMN* GetByOwner(const CKeyID& keyID) const;
    const CDeterministicMN* GetByOperatorKey(const CBLSPublicKey& key) const;
    const CDeterministicMN* GetByService(const CService& addr) const;

    /** Masternodes that may sign, in proTxHash order. */
    std::vector<const CDeterministicMN*> ValidForSigning() const;
};

/** Undo record of one block: the list entries before the block (absent entries were added by it). */
class CDeterministicMNListUndo
{
public:
    uint256 prevBlockHash;
    std::vector<uint256> vAdded;
    std::vector<CDeterministicMN> vChanged;     //!< old values of changed or removed entries
    //! the list's coinbase lock fields before the block
    int nPrevLastCbClHeight{-1};
    uint256 prevLastCbClBlockHash;
    std::vector<unsigned char> vchPrevLastCbChainLock;
    int nPrevLastLockedPeriod{-1};

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(prevBlockHash);
        READWRITE(vAdded);
        READWRITE(vChanged);
        READWRITE(nPrevLastCbClHeight);
        READWRITE(prevLastCbClBlockHash);
        READWRITE(vchPrevLastCbChainLock);
        READWRITE(nPrevLastLockedPeriod);
    }

    bool IsEmpty() const { return vAdded.empty() && vChanged.empty(); }
};

/** Compute the undo record that turns newList back into oldList. */
CDeterministicMNListUndo MakeListUndo(const CDeterministicMNList& oldList, const CDeterministicMNList& newList);
/** Apply an undo record to list (list becomes the list of undo.prevBlockHash at height nHeight - 1). */
void ApplyListUndo(CDeterministicMNList& list, const CDeterministicMNListUndo& undo);

/** ChainLock periods: the same on all networks. */
static const int CHAINLOCK_PERIOD = 24;
/** The base block that chooses a period's signing set is this many blocks before the period starts. */
static const int CHAINLOCK_BASE_DEPTH = 8;
/** At most this many masternodes sign in a period. */
static const int CHAINLOCK_MAX_SIGNERS = 400;

inline int ChainLockPeriod(int nHeight) { return nHeight / CHAINLOCK_PERIOD; }
/** Height of the base block of the period holding nHeight, or -1 if that period has none (the first period). */
inline int ChainLockBaseHeight(int nHeight)
{
    int p = ChainLockPeriod(nHeight);
    return p < 1 ? -1 : p * CHAINLOCK_PERIOD - CHAINLOCK_BASE_DEPTH;
}
/** Is nHeight the height of a period base block (whose list is stored as a snapshot)? */
inline bool IsChainLockBaseHeight(int nHeight) { return nHeight >= CHAINLOCK_PERIOD - CHAINLOCK_BASE_DEPTH && (nHeight + CHAINLOCK_BASE_DEPTH) % CHAINLOCK_PERIOD == 0; }

/**
 * The signing set chosen by a base block's list: the first min(400, n) masternodes that may sign, ordered by
 * SHA256(proRegTxHash || baseBlockHash) taken as a 256-bit number.
 */
std::vector<CDeterministicMN> ComputeSigningSet(const CDeterministicMNList& baseList, const uint256& baseBlockHash);

/** The evo database (masternode list undo records and snapshots). */
class CEvoDB : public CDBWrapper
{
public:
    CEvoDB(size_t nCacheSize, bool fMemory, bool fWipe);
};

/**
 * Applies the special transactions of one block to the list of its parent. Created by ConnectBlock; when the
 * parent is not the list tip (only VerifyDB at level 4 does that) it does nothing.
 */
class CEvoBlockProcessor
{
public:
    CEvoBlockProcessor(const CBlockIndex* pindex, const Consensus::Params& params);
    bool Active() const { return fActive; }
    /** Process one transaction of the block (in block order, with the view before the transaction). */
    bool ProcessTransaction(const CTransaction& tx, const CCoinsViewCache& view, CValidationState& state);
    /** Finish the block (the coinbase is processed here); then the result can be handed to the manager. */
    bool Finish(const CBlock& block, CValidationState& state);
    const CDeterministicMNList& GetList() const { return newList; }

private:
    const CBlockIndex* pindex;
    const Consensus::Params& params;
    bool fActive{false};
    bool fDeploymentActive{false};
    CDeterministicMNList newList;
};

class CDeterministicMNManager
{
public:
    explicit CDeterministicMNManager(CEvoDB& db);

    /** After the chain state is loaded: bring the evo database to the active tip (undo or replay blocks). */
    bool Init(const CChainParams& chainparams);
    bool IsReady() const { return fReady; }

    /** The list of the active tip (cs_main). */
    CDeterministicMNList GetListAtTip() const;
    /** Is the list tip this block? */
    bool IsTip(const uint256& blockHash) const;
    /** The newest coinbase ChainLock of the tip list (encoding and height; height -1 if none). cs_main. */
    void GetLastCbChainLock(std::vector<unsigned char>& vch, int& nHeight) const;
    /** The list at a period base block (a stored snapshot), or false. */
    bool GetSnapshot(const uint256& blockHash, CDeterministicMNList& list) const;
    /** The signing set chosen by a base block (cached), or false if its list is unknown. */
    bool GetSigningSet(const uint256& baseBlockHash, std::vector<CDeterministicMN>& set);

    /** ConnectBlock's result for a block about to be connected (cs_main). */
    void SetPending(const uint256& blockHash, const CDeterministicMNList& list);
    /** ConnectTip connected pindex: store its undo record (and snapshot) and make its list the tip. */
    bool ConnectBlock(const CBlockIndex* pindex);
    /** DisconnectTip disconnected pindex: undo it. */
    bool DisconnectBlock(const CBlockIndex* pindex);

private:
    bool WriteBlock(const CBlockIndex* pindex, const CDeterministicMNList& oldList, const CDeterministicMNList& newList);
    bool ReplayBlock(const CBlockIndex* pindex, const CChainParams& chainparams);

    CEvoDB& db;
    bool fReady{false};
    CDeterministicMNList tipList;
    uint256 pendingHash;
    CDeterministicMNList pendingList;
    std::map<uint256, std::vector<CDeterministicMN>> signingSetCache;
};

extern std::unique_ptr<CEvoDB> evoDb;
extern std::unique_ptr<CDeterministicMNManager> deterministicMNManager;

#endif // RAVEN_EVO_DETERMINISTICMNS_H
