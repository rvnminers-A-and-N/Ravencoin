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

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

class CBlock;
class CBlockIndex;
class CCoinControl;
class CNewAsset;
class CReserveKey;
class CWallet;
class CWalletTx;
class CCoinsViewCache;
class UniValue;

/**
 * Registration payload, version 1 (docs/proposals/mineable-assets-format.md). Same bytes on Ravencoin and
 * Evrmore. Integers are little-endian:
 *   0  4  magic "MNBL"
 *   4  1  version (1)
 *   5  1  flags (bit 0: hash present; the rest 0)
 *   6  8  total
 *  14  8  per_block
 *  22  8  fund_amount
 *  30  2  nth_block
 *  32  1  units
 *  33  1  name length n
 *  34  n  name, with the leading "&"
 *  then, if flag bit 0: 1 byte type (0x12 IPFS, 0x54 txid), 0x20, 32 bytes, as in other asset scripts
 */
static const std::string MINEABLE_REGISTRATION_MAGIC = "MNBL";
static const uint8_t MINEABLE_PAYLOAD_VERSION = 1;
static const uint8_t MINEABLE_FLAG_HASH = 0x01;
static const size_t MINEABLE_PAYLOAD_FIXED_SIZE = 34;
static const size_t MINEABLE_PAYLOAD_HASH_SIZE = 34;

/** Bounds from issue #1120 */
static const int MINEABLE_MIN_INTERVAL = 1;
static const int MINEABLE_MAX_INTERVAL = 10080;
/** Registration cost: 1 RVN per scheduled payout, at least 500 RVN (issue #1120) */
static const CAmount MINEABLE_COST_PER_PAYOUT = 1 * COIN;
static const CAmount MINEABLE_MIN_COST = 500 * COIN;
/** Total quantity (issue #1120): 1 to 21 billion units; the upper bound is what any asset may have */
static const CAmount MINEABLE_MIN_TOTAL = 1 * COIN;
static const CAmount MINEABLE_MAX_TOTAL = MAX_MONEY;
/** Default nth_block (issue #1120) */
static const int MINEABLE_DEFAULT_INTERVAL = 10;
/** Most mineable assets one coinbase may claim (consensus). Above it the miner chooses. */
static const unsigned int MINEABLE_MAX_CLAIMS_PER_BLOCK = 16;
/**
 * Claim rule (consensus). Scheduled payouts that nobody claims roll over and never expire (the accrual model of
 * upstream PR #1292, Tylerlhess). A claim pays exactly min(backlog, this many) payouts, where the backlog is the
 * payouts matured minus the payouts claimed. The rule itself is CMineableSchedule::ClaimablePayouts.
 */
static const int64_t MINEABLE_MAX_PAYOUTS_PER_CLAIM = 10;

/** The parameters an issuer registers. Amounts are in base units (like every asset amount). */
class CMineableAsset
{
public:
    std::string strName;   //!< "&" + root or sub-asset name; the issuer must hold the owner tokens
    CAmount nTotal;        //!< most that will ever be mined
    CAmount nPerBlock;     //!< amount of one payout; nTotal % nPerBlock == 0
    int32_t nInterval;     //!< a payout matures every nInterval blocks
    int8_t nUnits;         //!< decimals, 0-8
    CAmount nFundAmount;   //!< part of nPerBlock that goes to the owner token's address, < nPerBlock
    std::string strHash;   //!< optional IPFS multihash (34 bytes, 0x12 0x20 ...) or txid (32 bytes), as in CNewAsset

    CMineableAsset() { SetNull(); }

    void SetNull()
    {
        strName = "";
        nTotal = 0;
        nPerBlock = 0;
        nInterval = 0;
        nUnits = 0;
        nFundAmount = 0;
        strHash = "";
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
        READWRITE(strHash);
    }

    /** Context-free parameter checks */
    bool IsValid(std::string& strError) const;
    int64_t Payouts() const { return nPerBlock > 0 ? nTotal / nPerBlock : 0; }
    CAmount RegistrationCost() const;
    /** The registration payload (see MINEABLE_REGISTRATION_MAGIC) */
    std::vector<unsigned char> EncodePayload() const;
    /** Strict inverse of EncodePayload: false for anything EncodePayload does not produce */
    bool DecodePayload(const std::vector<unsigned char>& data);
    /** OP_RETURN script that carries this registration */
    CScript RegistrationScript() const;
    /** The asset as it is added to the asset database (amount 0, not reissuable) */
    CNewAsset ToNewAsset() const;
};

/** A registered schedule and its state */
class CMineableSchedule
{
public:
    CMineableAsset asset;
    CScript fundScript;          //!< where the fund share goes: the destination of the output holding the owner token,
                                 //!< or of the last one that was a destination (MineableDestination)
    COutPoint ownerOutpoint;     //!< the output holding the owner token
    int32_t nStartHeight;        //!< height of the block with the registration
    uint256 registrationBlock;   //!< hash of that block
    int64_t nClaimed;            //!< payouts claimed so far; the minted supply is nClaimed * nPerBlock

    CMineableSchedule() : nStartHeight(0), nClaimed(0) {}

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(asset);
        READWRITE(*(CScriptBase*)(&fundScript));
        READWRITE(ownerOutpoint);
        READWRITE(nStartHeight);
        READWRITE(registrationBlock);
        READWRITE(nClaimed);
    }

    /** Height at which the last payout matures (64-bit: a schedule may be longer than any chain) */
    int64_t LastHeight() const;
    /** First height after nHeight at which a payout matures, or -1 */
    int64_t NextHeight(int nHeight) const;
    /** Payouts matured up to and including nHeight */
    int64_t MaturedPayouts(int nHeight) const;
    /** Payouts a claim in block nHeight could be for, with the state before that block: matured and not claimed */
    int64_t Backlog(int nHeight) const { return MaturedPayouts(nHeight) - nClaimed; }
    /** The claim rule: how many payouts a claim in block nHeight pays, with the state before it. 0: none possible. */
    int64_t ClaimablePayouts(int nHeight) const { return std::min(Backlog(nHeight), MINEABLE_MAX_PAYOUTS_PER_CLAIM); }
    /** Units created so far */
    CAmount Minted() const { return nClaimed * asset.nPerBlock; }
    /** Units still to be created */
    CAmount Remaining() const { return asset.nTotal - Minted(); }
    /** Every payout claimed */
    bool IsComplete() const { return nClaimed >= asset.Payouts(); }
};

/** One asset's claim, as a coinbase makes it */
struct CMineableClaim
{
    std::string strName;
    int64_t nPayouts;       //!< payouts the claim is for
    int64_t nBacklog;       //!< payouts matured and not claimed; nPayouts or more
    CAmount nMinerAmount;   //!< to any address the miner chooses
    CAmount nFundAmount;    //!< to fundScript (0: no fund output)
    CScript fundScript;     //!< base script of the owner token's output
    int8_t nUnits;
};

/** The owner token whose address receives the fund share: the one named like the mineable asset ("&A/B": "A/B!") */
std::string MineableFundToken(const std::string& strName);
/** Every owner token a registration must spend: the fund token and, for a sub-asset, the root's too */
std::vector<std::string> MineableRequiredTokens(const std::string& strName);

/**
 * The scripts payouts and fund shares may go to, in one place (consensus): the destination part of an output script
 * (with or without asset data after it), or an empty script if that form is not allowed. P2PKH and P2SH (assets on
 * P2SH, the same deployment). Pay-to-asset-hash, or any other form asset data may follow, would be added here; the
 * names of the allowed forms, for getblocktemplate, are next to it.
 */
CScript MineableDestination(const CScript& script);
static const std::vector<std::string> MINEABLE_DESTINATION_TYPES{"pubkeyhash", "scripthash", "assetauth"};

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
    /** Every claim possible in block nHeight, by name */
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

/** The line of a schedule in the state digest of the tests (U-6) */
std::string MineableDigestLine(const CMineableSchedule& schedule);

/**
 * Is this output script a registration? "Attempt" means OP_RETURN followed by a push that starts with the
 * magic; only the exact canonical script (minimal push, strict payload) is well formed.
 */
bool IsMineableRegistrationAttempt(const CScript& script);
bool MineableRegistrationFromScript(const CScript& script, CMineableAsset& asset);

/**
 * Parse a registration out of a transaction. Returns false if no output is a registration attempt. If one
 * is malformed, or there is more than one, returns true with a null asset.
 */
bool MineableRegistrationFromTx(const CTransaction& tx, CMineableAsset& asset);

/**
 * Consensus checks for a registration transaction (call once assets_v2 is active). registry is the state
 * before the block (or the tip's, for the mempool); setRegisteredInBlock holds names registered earlier in
 * the same block (may be null). On success fills schedule's asset, fund script and owner outpoint.
 */
bool CheckMineableRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, const CMineableRegistry& registry,
                               const std::set<std::string>* setRegisteredInBlock, CMineableSchedule& schedule,
                               std::string& strError);

/**
 * Consensus checks for asset outputs in a coinbase at nHeight, against registry (the state before the
 * block). With fActive false any asset output is refused. A claim pays exactly ClaimablePayouts()
 * payouts: that many times nPerBlock, of it that many times nFundAmount to the fund script. Claims are optional;
 * what is not claimed stays in the backlog. At most one claim per asset, and at most
 * MINEABLE_MAX_CLAIMS_PER_BLOCK assets per coinbase.
 */
bool CheckCoinbaseMineableOutputs(const CTransaction& coinbase, int nHeight, bool fActive,
                                  const CMineableRegistry& registry, std::string& strError);

/** The address that a (valid) registration records for its asset: where the fund token goes in the transaction */
std::string MineableRegistrationAddress(const CTransaction& tx, const std::string& strName);

/** Is this a transfer of a mineable ("&") asset? */
bool IsMineableTransferScript(const CScript& script, bool fAssetsV2);

/**
 * The claims this node makes at nHeight: everything claimable, or MINEABLE_MAX_CLAIMS_PER_BLOCK of it with a
 * starting point that rotates by height when more is.
 */
std::vector<CMineableClaim> SelectMineableClaims(const CMineableRegistry& registry, int nHeight);

/** Upper bound on the bytes and sigops any valid set of claims at nHeight adds to a coinbase (P2PKH outputs) */
void MineableClaimReserve(const CMineableRegistry& registry, int nHeight, size_t& nBytes, unsigned int& nSigOps);

/**
 * The outputs a coinbase paying minerScript adds to make the claims possible at nHeight. Picks at most
 * MINEABLE_MAX_CLAIMS_PER_BLOCK, rotating the starting point by height when there are more.
 */
std::vector<CTxOut> MineableClaimOutputs(const CMineableRegistry& registry, const CScript& minerScript, int nHeight);

/** Registry persistence (asset DB). Call with cs_main held. */
bool MineableConnectBlock(const CBlock& block, const CBlockIndex* pindex);
bool MineableDisconnectBlock(const CBlockIndex* pindex);
/**
 * Load at startup and bring the registry to the active tip (replaying or undoing blocks if needed). False if the chain
 * state has to be rebuilt, also because a version without assets_v2 connected blocks with registrations.
 */
bool MineableLoad();
/** The registry as it was after pindex (an ancestor of its best block within the undo depth). */
bool MineableRegistryAt(const CBlockIndex* pindex, CMineableRegistry& registry);

UniValue MineableScheduleToJSON(const CMineableSchedule& schedule, int nTipHeight);
/** The parameters of a registration, for decoded scripts */
UniValue MineableAssetToJSON(const CMineableAsset& asset);

#ifdef ENABLE_WALLET
/** Build and sign a registration: owner tokens back to where they are, the burn, the payload */
bool CreateMineableTransaction(CWallet* pwallet, const CCoinControl& coinControl, const CMineableAsset& asset,
                               std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey,
                               CAmount& nFeeRequired);
#endif

#endif // RAVEN_ASSETS_MINEABLE_H
