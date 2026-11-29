// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Mineable assets (RavenProject/Ravencoin issue #1120), part of the assets_v2 deployment
// (DEPLOYMENT_ASSETS_V2, bit 14). See docs/proposals/mineable-assets.md. Not scheduled on main net or testnet.

#ifndef RAVEN_ASSETS_MINEABLE_H
#define RAVEN_ASSETS_MINEABLE_H

#include <amount.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <serialize.h>
#include <uint256.h>

#include <map>
#include <set>
#include <string>
#include <vector>

class CBlock;
class CBlockIndex;
class CCoinsViewCache;
class UniValue;

/** Marker at the start of the OP_RETURN payload of a mineable asset registration */
static const std::string MINEABLE_REGISTRATION_MAGIC = "RVNM";

/** Bounds from issue #1120 */
static const int MINEABLE_MIN_INTERVAL = 1;
static const int MINEABLE_MAX_INTERVAL = 10080;
/** Registration cost: 1 RVN per issuance block, at least 500 RVN (issue #1120) */
static const CAmount MINEABLE_COST_PER_ISSUANCE_BLOCK = 1 * COIN;
static const CAmount MINEABLE_MIN_COST = 500 * COIN;
/** Most mineable assets one coinbase may claim (consensus). Above it the miner chooses. */
static const unsigned int MINEABLE_MAX_CLAIMS_PER_BLOCK = 16;
/** Registry undo data is kept for this many blocks below the tip */
static const int MINEABLE_UNDO_DEPTH = 1440;

/** The parameters an issuer registers. Amounts are in base units (like every asset amount). */
class CMineableAsset
{
public:
    std::string strName;   //!< "&" + root name; the issuer must hold the root's owner token
    CAmount nTotal;        //!< most that will ever be mined
    CAmount nPerBlock;     //!< amount created in each claimed issuance block; nTotal % nPerBlock == 0
    int32_t nInterval;     //!< an issuance block every nInterval blocks
    int8_t nUnits;         //!< decimals, 0-8
    CAmount nFundAmount;   //!< part of nPerBlock that goes to the owner token's address, < nPerBlock

    CMineableAsset() { SetNull(); }

    void SetNull()
    {
        strName = "";
        nTotal = 0;
        nPerBlock = 0;
        nInterval = 0;
        nUnits = 0;
        nFundAmount = 0;
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(strName);
        READWRITE(nTotal);
        READWRITE(nPerBlock);
        READWRITE(nInterval);
        READWRITE(nUnits);
        READWRITE(nFundAmount);
    }

    /** Context-free parameter checks */
    bool IsValid(std::string& strError) const;
    int64_t IssuanceBlocks() const { return nPerBlock > 0 ? nTotal / nPerBlock : 0; }
    CAmount RegistrationCost() const;
    /** OP_RETURN script that carries this registration */
    CScript RegistrationScript() const;
};

/** A registered schedule and its state */
class CMineableSchedule
{
public:
    CMineableAsset asset;
    CScript fundScript;          //!< script (without asset data) of the output holding the owner token now
    COutPoint ownerOutpoint;     //!< that output
    int32_t nStartHeight;        //!< height of the block with the registration
    uint256 registrationBlock;   //!< hash of that block
    CAmount nMinted;             //!< units created so far (claimed issuance blocks * nPerBlock)
    int64_t nClaimedBlocks;      //!< issuance blocks claimed so far

    CMineableSchedule() : nStartHeight(0), nMinted(0), nClaimedBlocks(0) {}

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(asset);
        READWRITE(*(CScriptBase*)(&fundScript));
        READWRITE(ownerOutpoint);
        READWRITE(nStartHeight);
        READWRITE(registrationBlock);
        READWRITE(nMinted);
        READWRITE(nClaimedBlocks);
    }

    /** Is block nHeight an issuance block for this schedule? */
    bool IsDue(int nHeight) const;
    /** Last issuance height */
    int LastHeight() const;
    /** Units scheduled up to and including nHeight (what would exist if every issuance block claimed) */
    CAmount MaxMinedAt(int nHeight) const;
    /** Units given up so far: due issuances up to nHeight that were not claimed. Lost for good. */
    CAmount SkippedAt(int nHeight) const { return MaxMinedAt(nHeight) - nMinted; }
    /** Units still to be scheduled after nHeight */
    CAmount RemainingAt(int nHeight) const { return asset.nTotal - MaxMinedAt(nHeight); }
};

/** One due issuance, as a coinbase claims it */
struct CMineableClaim
{
    std::string strName;
    CAmount nMinerAmount;   //!< to any address the miner chooses
    CAmount nFundAmount;    //!< to fundScript (0: no fund output)
    CScript fundScript;     //!< base script of the owner token's output
};

/** Asset data that makes a base script carry nAmount of strName (append to a P2PKH script) */
CScript MineableTransferSuffix(const std::string& strName, CAmount nAmount);

/** Registry state before one block, to restore it when the block is disconnected */
class CMineableBlockUndo
{
public:
    struct Entry {
        std::string strName;
        bool fExisted;               //!< false: the block registered it; erase on undo
        CMineableSchedule schedule;  //!< state before the block (if fExisted)

        ADD_SERIALIZE_METHODS;
        template <typename Stream, typename Operation>
        inline void SerializationOp(Stream& s, Operation ser_action)
        {
            READWRITE(strName);
            READWRITE(fExisted);
            READWRITE(schedule);
        }
    };
    std::vector<Entry> vEntries;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(vEntries);
    }
};

/** Registered schedules. The node keeps one (mineableRegistry) for the tip, in memory and in the asset DB. */
class CMineableRegistry
{
public:
    std::map<std::string, CMineableSchedule> mapSchedules;
    uint256 hashBestBlock; //!< last block applied; null if none (empty registry)

    bool Get(const std::string& strName, CMineableSchedule& schedule) const;
    /** Issuances due at nHeight, by name */
    std::vector<CMineableClaim> DueClaims(int nHeight) const;
    /**
     * Apply a connected block (already validated, assets_v2 active for it). Uses only the block's data:
     * coinbase claims add to the minted supply, registrations add schedules, and a transaction spending
     * an owner token moves that schedule's fund script to the token's new output.
     */
    void ApplyBlock(const CBlock& block, int nHeight, const uint256& hash, CMineableBlockUndo& undo);
    void ApplyUndo(const CMineableBlockUndo& undo, const uint256& hashPrev);
};

extern CMineableRegistry mineableRegistry;

/** Parse a registration out of a transaction. Returns false if the transaction carries none. */
bool MineableRegistrationFromTx(const CTransaction& tx, CMineableAsset& asset);

/** Is assets_v2 active for the block after pindexPrev? */
bool IsAssetsV2ActiveAfter(const CBlockIndex* pindexPrev);

/**
 * Consensus checks for a registration transaction (call once assets_v2 is active). registry is the state
 * before the block (or the tip's, for the mempool); setRegisteredInBlock holds names registered earlier in
 * the same block (may be null). On success fills schedule's asset, fund script and owner outpoint.
 */
bool CheckMineableRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, const CMineableRegistry& registry,
                               const std::set<std::string>* setRegisteredInBlock, CMineableSchedule& schedule,
                               std::string& strError);

/**
 * Consensus checks for asset outputs in a coinbase at nHeight, against registry (the state before the
 * block). With fActive false any asset output is refused. A due issuance may be claimed (all of it:
 * nPerBlock, with nFundAmount to the fund script) or skipped; skipped units are never issued. At most
 * MINEABLE_MAX_CLAIMS_PER_BLOCK assets per coinbase.
 */
bool CheckCoinbaseMineableOutputs(const CTransaction& coinbase, int nHeight, bool fActive,
                                  const CMineableRegistry& registry, std::string& strError);

/** Is this a transfer of a mineable ("&") asset? */
bool IsMineableTransferScript(const CScript& script);

/**
 * The outputs a coinbase paying minerScript adds to claim the issuances due at nHeight. Picks at most
 * MINEABLE_MAX_CLAIMS_PER_BLOCK, rotating the starting point by height when more are due.
 */
std::vector<CTxOut> MineableClaimOutputs(const CMineableRegistry& registry, const CScript& minerScript, int nHeight);

/** Registry persistence (asset DB). Call with cs_main held. */
bool MineableConnectBlock(const CBlock& block, const CBlockIndex* pindex);
bool MineableDisconnectBlock(const CBlockIndex* pindex);
/** Load at startup and bring the registry to the active tip (replaying or undoing blocks if needed) */
bool MineableLoad();
/** The registry as it was after pindex (an ancestor of its best block within the undo depth). */
bool MineableRegistryAt(const CBlockIndex* pindex, CMineableRegistry& registry);

UniValue MineableScheduleToJSON(const CMineableSchedule& schedule, int nTipHeight);

#endif // RAVEN_ASSETS_MINEABLE_H
