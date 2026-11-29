// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// PROTOTYPE for review: mineable assets (RavenProject/Ravencoin issue #1120), behind
// DEPLOYMENT_MINEABLE_ASSETS. See docs/proposals/mineable-assets.md. Not for main net.

#ifndef RAVEN_ASSETS_MINEABLE_H
#define RAVEN_ASSETS_MINEABLE_H

#include <amount.h>
#include <script/script.h>
#include <serialize.h>
#include <uint256.h>

#include <map>
#include <string>
#include <vector>

class CAssetsCache;
class CBlockIndex;
class CCoinsViewCache;
class CMutableTransaction;
class CTransaction;
class UniValue;

/** Marker at the start of the OP_RETURN payload of a mineable asset registration */
static const std::string MINEABLE_REGISTRATION_MAGIC = "RVNM";

/** Bounds from issue #1120 */
static const int MINEABLE_MIN_INTERVAL = 1;
static const int MINEABLE_MAX_INTERVAL = 10080;
/** Registration cost: 1 RVN per issuance block, at least 500 RVN (issue #1120) */
static const CAmount MINEABLE_COST_PER_ISSUANCE_BLOCK = 1 * COIN;
static const CAmount MINEABLE_MIN_COST = 500 * COIN;

/** The parameters an issuer registers. Amounts are in base units (like every asset amount). */
class CMineableAsset
{
public:
    std::string strName;   //!< "&" + root name; the issuer must hold the root's owner token
    CAmount nTotal;        //!< total that will ever be mined
    CAmount nPerBlock;     //!< amount created in each issuance block; nTotal % nPerBlock == 0
    int32_t nInterval;     //!< an issuance block every nInterval blocks
    int8_t nUnits;         //!< decimals, 0-8
    CAmount nFundAmount;   //!< part of nPerBlock that goes to the issuer's fund address, < nPerBlock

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

/** A registered schedule */
class CMineableSchedule
{
public:
    CMineableAsset asset;
    CScript fundScript;          //!< script of the address that received the owner token in the registration
    int32_t nStartHeight;        //!< height of the block with the registration
    uint256 registrationBlock;   //!< hash of that block

    CMineableSchedule() : nStartHeight(0) {}

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(asset);
        READWRITE(*(CScriptBase*)(&fundScript));
        READWRITE(nStartHeight);
        READWRITE(registrationBlock);
    }

    /** Is block nHeight an issuance block for this schedule? */
    bool IsDue(int nHeight) const;
    /** Last issuance height */
    int LastHeight() const;
    /** Highest amount mined up to and including nHeight if every issuance block claimed it */
    CAmount MaxMinedAt(int nHeight) const;
};

/** Parse a registration out of a transaction. Returns false if the transaction carries none. */
bool MineableRegistrationFromTx(const CTransaction& tx, CMineableAsset& asset);

/** Is DEPLOYMENT_MINEABLE_ASSETS active for the block after pindexPrev? */
bool IsMineableActiveAfter(const CBlockIndex* pindexPrev);
/** Same, for the block after the tip */
bool AreMineableAssetsDeployed();

/**
 * Consensus checks for a registration transaction (call once the deployment is active).
 * On success fills schedule (except nStartHeight and registrationBlock). blockHash is the block being
 * connected (null for the mempool); a schedule already registered by that same block is accepted, so
 * that re-checking a connected block (-checklevel=4) works.
 */
bool CheckMineableRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, CAssetsCache* assetCache,
                               const uint256& blockHash, CMineableSchedule& schedule, std::string& strError);

/**
 * Consensus checks for mineable asset outputs in a coinbase at nHeight. With fActive false any mineable
 * asset output is refused. A due issuance may be claimed (all of it: nPerBlock, with nFundAmount to the
 * fund script) or skipped; skipped units are not issued later.
 */
bool CheckCoinbaseMineableOutputs(const CTransaction& coinbase, int nHeight, bool fActive, std::string& strError);

/** Add the outputs of every issuance due at nHeight to a coinbase paying the miner at minerScript */
void AppendMineableOutputs(CMutableTransaction& coinbase, const CScript& minerScript, int nHeight);

/** Registered schedules, kept in memory and in the asset database */
class CMineableRegistry
{
public:
    std::map<std::string, CMineableSchedule> mapSchedules;

    bool Load();
    bool Add(const CMineableSchedule& schedule);
    bool Remove(const std::string& strName);
    bool Get(const std::string& strName, CMineableSchedule& schedule) const;
};

extern CMineableRegistry mineableRegistry;

UniValue MineableScheduleToJSON(const CMineableSchedule& schedule, int nTipHeight);

#endif // RAVEN_ASSETS_MINEABLE_H
