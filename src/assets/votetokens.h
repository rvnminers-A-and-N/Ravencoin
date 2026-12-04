// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Vote tokens BASE^PART (whitepaper section 9, RIP-6), deployment vote_tokens (bit 17), on top of assets_v2.
// See doc/vote-tokens.md. Not scheduled on main net or testnet.
//
// The holder of BASE! registers a vote on a source asset with a snapshot height S and an end height E. Every coin of
// the source that existed after block S is a claim right of its holder: when it is spent in a block in (S, E] its
// amount is credited to the holder. A transaction with an input of the holder that creates more BASE^PART than it
// spends turns rights into tokens (a claim). Tokens move like any asset and are cast by sending them to the tally
// address of an option, which nobody can spend. After E nothing moves; from E + 61 each block removes up to 1,000
// of the vote's coins and rights rows, with undo.

#ifndef RAVEN_ASSETS_VOTETOKENS_H
#define RAVEN_ASSETS_VOTETOKENS_H

#include <amount.h>
#include <coins.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <serialize.h>
#include <uint256.h>

#include <map>
#include <set>
#include <string>
#include <vector>

class CAssetsCache;
class CBlock;
class CBlockIndex;
class CBlockUndo;
class CCoinControl;
class CCoinsViewCache;
class CReserveKey;
class CWallet;
class CWalletTx;
class UniValue;

/** Payload magic "VTKN" and the layout (doc/vote-tokens.md 4) */
static const std::string VOTE_TOKEN_MAGIC = "VTKN";
static const uint8_t VOTE_TOKEN_PAYLOAD_VERSION = 1;
static const uint8_t VOTE_TOKEN_FLAG_HASH = 0x01;
static const uint8_t VOTE_TOKEN_FLAG_LINK = 0x02;
static const size_t VOTE_TOKEN_FIXED_SIZE = 28;
static const size_t VOTE_TOKEN_MAX_PAYLOAD = 158;
static const int VOTE_TOKEN_MAX_OPTIONS = 15;

/** Consensus parameters (open decisions D-3 to D-6 with their defaults) */
static const CAmount VOTE_TOKEN_BURN_AMOUNT = 100 * COIN;
static const int VOTE_TOKEN_MAX_OPEN_PER_SOURCE = 4;
static const int VOTE_TOKEN_MIN_WINDOW = 60;
static const int VOTE_TOKEN_MAX_WINDOW = 525600;
static const int VOTE_TOKEN_MAX_LEAD = 525600;       //!< S - P at most
static const int VOTE_TOKEN_PRUNE_DELAY = 60;        //!< pruning starts at E + 61
static const int VOTE_TOKEN_PRUNE_PER_BLOCK = 1000;  //!< coins plus rights rows per block, over all votes
static const int VOTE_TOKEN_FINAL_DEPTH = 60;        //!< a count is final at E + 60 (as in phase 1)

/** The registration payload */
class CVoteTokenRegistration
{
public:
    uint8_t nVersion;
    uint8_t nFlags;
    uint8_t nOptions;
    uint8_t nUnits;
    uint32_t nRatioNum;
    uint32_t nRatioDen;
    uint32_t nSnapshot;     //!< 0: the block that contains the registration
    uint32_t nEnd;
    uint16_t nQuorum;       //!< 1/10000
    uint16_t nThreshold;    //!< 1/10000
    std::string strName;    //!< BASE^PART
    std::string strSource;  //!< BASE, $BASE, BASE# or &BASE
    std::string strHash;    //!< 34-byte IPFS (12 20 ...) or 32-byte txid, as CNewAsset keeps it; empty if none
    uint256 proposal;       //!< phase-1 proposal txid (flag bit 1)

    CVoteTokenRegistration() { SetNull(); }
    void SetNull();

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nVersion);
        READWRITE(nFlags);
        READWRITE(nOptions);
        READWRITE(nUnits);
        READWRITE(nRatioNum);
        READWRITE(nRatioDen);
        READWRITE(nSnapshot);
        READWRITE(nEnd);
        READWRITE(nQuorum);
        READWRITE(nThreshold);
        READWRITE(strName);
        READWRITE(strSource);
        READWRITE(strHash);
        READWRITE(proposal);
    }

    bool IsNull() const { return strName.empty(); }
    std::vector<unsigned char> EncodePayload() const;
    /** Strict inverse of EncodePayload (field ranges of VR-2 included) */
    bool DecodePayload(const std::vector<unsigned char>& data, std::string& strError);
    CScript RegistrationScript() const;
    /** Context-free checks of names and fields (VR-2, VN-1, VN-2 form); reason in strError */
    bool IsValid(std::string& strError) const;
};

/** BASE of a source (without $, & or the trailing #); empty if the source has none of the allowed forms */
std::string VoteTokenSourceBase(const std::string& strSource);
/** Does an asset of this name belong to the source? */
bool VoteTokenSourceMatches(const std::string& strSource, const std::string& strAssetName);
/** The tally address script of option nOption: P2PKH of HASH160("VOTETALLY" || str(name) || u8(option)) */
CScript VoteTokenTallyScript(const std::string& strName, int nOption);
/** floor_units(credited * num / den): what a holder's rights are worth, in base units of the vote token */
CAmount VoteTokenRightsValue(CAmount nCredited, uint32_t nNum, uint32_t nDen, int nUnits);
/** Holder of a coin: its base script (K, S or A), or empty. fCoinAssetsV2: the coin's era (IsAssetsV2Coin). */
CScript VoteTokenHolder(const Coin& coin, bool fCoinAssetsV2);

/** Is this script a registration attempt (OP_RETURN, a push that starts with the magic)? */
bool IsVoteTokenRegistrationAttempt(const CScript& script);
bool VoteTokenRegistrationFromScript(const CScript& script, CVoteTokenRegistration& reg);
/** false: no attempt in tx. true with a null reg: a malformed one, or more than one. */
bool VoteTokenRegistrationFromTx(const CTransaction& tx, CVoteTokenRegistration& reg);
/** Does any output carry a vote token (a "^" name)? Static: used for the signature rule (VC-8). */
bool TxHasVoteTokenOutput(const CTransaction& tx, bool fAssetsV2);

/** A vote and its state */
class CVoteRecord
{
public:
    CVoteTokenRegistration reg;
    int32_t nRegHeight;        //!< P
    int32_t nSnapshotHeight;   //!< S' (reg.nSnapshot or P)
    uint256 regBlock;
    uint256 regTxid;
    CAmount nMinted;           //!< vote tokens in existence (created by claims)
    CAmount nCredited;         //!< source units credited, over all holders
    CAmount nClaimed;          //!< vote token units claimed (equals nMinted)
    std::vector<CAmount> vTally;
    uint32_t nLiveCoins;       //!< coins in the index
    bool fPruned;              //!< everything removed (VT-7)

    CVoteRecord() : nRegHeight(0), nSnapshotHeight(0), nMinted(0), nCredited(0), nClaimed(0), nLiveCoins(0), fPruned(false) {}

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(reg);
        READWRITE(nRegHeight);
        READWRITE(nSnapshotHeight);
        READWRITE(regBlock);
        READWRITE(regTxid);
        READWRITE(nMinted);
        READWRITE(nCredited);
        READWRITE(nClaimed);
        READWRITE(vTally);
        READWRITE(nLiveCoins);
        READWRITE(fPruned);
    }

    int End() const { return (int)reg.nEnd; }
    bool IsOpen(int nHeight) const { return End() >= nHeight; }
    bool InCreditWindow(int nHeight) const { return nHeight > nSnapshotHeight && nHeight <= End(); }
    bool IsExpired(int nHeight) const { return nHeight > End(); }
    int PruneFrom() const { return End() + VOTE_TOKEN_PRUNE_DELAY + 1; }
};

class CVoteRight
{
public:
    CAmount nCredited;
    CAmount nClaimed;
    CVoteRight() : nCredited(0), nClaimed(0) {}
    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nCredited);
        READWRITE(nClaimed);
    }
    bool IsNull() const { return nCredited == 0 && nClaimed == 0; }
};

typedef std::pair<std::string, std::vector<unsigned char>> VoteRightKey; //!< (vote, holder script)
typedef std::pair<std::string, COutPoint> VoteCoinKey;                 //!< (vote, outpoint)

/** Prior state of everything a block touched, and the coins it removed from the UTXO set (VS-1) */
class CVoteBlockUndo
{
public:
    struct RecordEntry {
        std::string strName;
        bool fExisted;
        CVoteRecord record;
        ADD_SERIALIZE_METHODS;
        template <typename Stream, typename Operation>
        inline void SerializationOp(Stream& s, Operation ser_action) { READWRITE(strName); READWRITE(fExisted); READWRITE(record); }
    };
    struct RightEntry {
        std::string strName;
        std::vector<unsigned char> holder;
        bool fExisted;
        CVoteRight right;
        ADD_SERIALIZE_METHODS;
        template <typename Stream, typename Operation>
        inline void SerializationOp(Stream& s, Operation ser_action) { READWRITE(strName); READWRITE(holder); READWRITE(fExisted); READWRITE(right); }
    };
    struct CoinEntry {
        std::string strName;
        COutPoint outpoint;
        bool fExisted;
        Coin coin;
        ADD_SERIALIZE_METHODS;
        template <typename Stream, typename Operation>
        inline void SerializationOp(Stream& s, Operation ser_action)
        {
            READWRITE(strName);
            READWRITE(outpoint);
            READWRITE(fExisted);
            if (fExisted)
                READWRITE(coin); // a Coin that isn't there can't be written
        }
    };
    struct PrunedCoin {
        COutPoint outpoint;
        Coin coin;
        ADD_SERIALIZE_METHODS;
        template <typename Stream, typename Operation>
        inline void SerializationOp(Stream& s, Operation ser_action) { READWRITE(outpoint); READWRITE(coin); }
    };
    std::vector<RecordEntry> vRecords;
    std::vector<RightEntry> vRights;
    std::vector<CoinEntry> vCoins;
    std::vector<PrunedCoin> vPruned;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(vRecords);
        READWRITE(vRights);
        READWRITE(vCoins);
        READWRITE(vPruned);
    }
    bool IsEmpty() const { return vRecords.empty() && vRights.empty() && vCoins.empty() && vPruned.empty(); }
};

/** What validation knows that the replay from block and undo files doesn't (freezes, asset records) */
struct CVoteCheckContext {
    CAssetsCache* assetsCache;  //!< state before the transaction (block validation: parent plus earlier transactions)
    const CCoinsViewCache* view;
    int nAssetsV2Height;
};

/** All votes. The node keeps one (voteRegistry) for its tip, in memory and in the asset DB. */
class CVoteRegistry
{
public:
    std::map<std::string, CVoteRecord> mapVotes;
    std::map<VoteRightKey, CVoteRight> mapRights;
    std::map<VoteCoinKey, Coin> mapCoins;
    uint256 hashBestBlock;
    //! Derived, not stored: vote names by source, and how many votes are not pruned yet
    std::map<std::string, std::set<std::string>> mapBySource;
    size_t nUnpruned = 0;
    void RebuildIndex();

    bool Get(const std::string& strName, CVoteRecord& record) const;
    CVoteRight GetRight(const std::string& strName, const CScript& holder) const;
    /** Votes whose source this asset belongs to and that are in their credit window at nHeight */
    std::vector<std::string> VotesCreditingAt(const std::string& strAssetName, int nHeight) const;
    /** Votes on this source open at nHeight (E >= nHeight) */
    int OpenVotesOnSource(const std::string& strSource, int nHeight) const;
    /** Does a block at nHeight need processing (anything open, or anything to prune)? */
    bool HasWork(int nHeight) const;

    /**
     * Process one transaction of block nHeight (VC-1 to VC-7, VT-2, VR effects), mutating the registry and recording
     * prior values in undo. spent: the coins its inputs spend, in input order. With ctx, validity is checked too (block
     * validation and the mempool); without, the transaction is taken as valid (replay). False with strError on failure;
     * the caller then undoes. setTouchedHolders, if given, gets (vote, holder) pairs whose rights a claim drew from.
     */
    bool ProcessTx(const CTransaction& tx, const std::vector<Coin>& spent, int nHeight, const uint256& hashBlock, int nAssetsV2Height,
                   CVoteBlockUndo& undo, const CVoteCheckContext* ctx, std::string& strError,
                   std::set<VoteRightKey>* setTouchedHolders = nullptr);
    /** End of block nHeight: VT-7. The coins removed are in undo.vPruned (the caller spends them from the UTXO view). */
    void PruneAtEndOfBlock(int nHeight, CVoteBlockUndo& undo);
    /** Apply a whole block (taken as valid) using the spent coins from its undo data */
    bool ApplyBlock(const CBlock& block, const CBlockUndo& blockUndo, int nHeight, const uint256& hash, int nAssetsV2Height, CVoteBlockUndo& undo);
    void ApplyUndo(const CVoteBlockUndo& undo);

private:
    void TouchRecord(const std::string& strName, CVoteBlockUndo& undo);
    void TouchRight(const VoteRightKey& key, CVoteBlockUndo& undo);
    void TouchCoin(const VoteCoinKey& key, CVoteBlockUndo& undo);
    std::set<std::string> m_setRecordsTouched;
    std::set<VoteRightKey> m_setRightsTouched;
    std::set<VoteCoinKey> m_setCoinsTouched;
public:
    /** Forget which entries the current undo already has (call before a new block or mempool check) */
    void BeginUndo() { m_setRecordsTouched.clear(); m_setRightsTouched.clear(); m_setCoinsTouched.clear(); }
};

extern CVoteRegistry voteRegistry;

/** Lines of the state digest (VS-3) */
std::vector<std::string> VoteTokenDigestLines(const CVoteRegistry& registry);

/** Consensus check of a registration in tx at nHeight against the state before it (VR-1 to VR-9) */
bool CheckVoteTokenRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, int nHeight,
                                CAssetsCache* assetsCache, const CVoteRegistry& registry, const std::set<std::string>* setRegisteredInBlock,
                                CVoteTokenRegistration& reg, std::string& strError);
/** The asset record a registration creates */
class CNewAsset;
CNewAsset VoteTokenNewAsset(const CVoteTokenRegistration& reg);
/** Address the record names: where the owner token went */
std::string VoteTokenRegistrationAddress(const CTransaction& tx, const CVoteTokenRegistration& reg);

/**
 * Block validation (ConnectBlock): checks each transaction against a scratch copy of the registry's state before the
 * block. Begin once, then per transaction before its coins are spent, then End (which removes pruned coins from view).
 */
class CTxMemPool;

class CVoteBlockValidator
{
public:
    bool Begin(const CBlockIndex* pindex, int nAssetsV2Height, std::string& strError);
    bool CheckTx(const CTransaction& tx, const CCoinsViewCache& view, CAssetsCache* assetsCache, std::string& strError);
    void End(CCoinsViewCache& view);
    bool IsActive() const { return fActive; }
    /** The coins End removed (for the address index) */
    std::vector<CVoteBlockUndo::PrunedCoin> PrunedThisBlock() const;
    /** Undo of the work, to leave voteRegistry as it was */
    ~CVoteBlockValidator();
private:
    bool fActive = false;
    bool fUsingTip = false;
    CVoteRegistry copy;
    CVoteRegistry* registry = nullptr;
    CVoteBlockUndo undo;
    size_t nPrunedBefore = 0;
    int nHeight = 0;
    int nAssetsV2Height = -1;
    uint256 hashBlock;
};

/** DisconnectBlock: put back the coins the block's pruning removed */
bool VoteTokenRestorePrunedCoins(const CBlockIndex* pindex, CCoinsViewCache& view, std::vector<CVoteBlockUndo::PrunedCoin>* pRestored = nullptr);

/** Registry persistence (asset DB). Call with cs_main held. */
bool VoteTokenConnectBlock(const CBlock& block, const CBlockIndex* pindex);
bool VoteTokenDisconnectBlock(const CBlockIndex* pindex);
bool VoteTokenLoad();
bool VoteTokenRegistryAt(const CBlockIndex* pindex, CVoteRegistry& registry);

/** Mempool (VP-4, VP-5): holders whose rights tx would draw from against the tip; false with a reason if invalid */
typedef std::vector<std::pair<CTransactionRef, std::vector<Coin>>> VotePriorTxs;
bool CheckVoteTokenMempoolTx(const CTransaction& tx, const CCoinsViewCache& view, CAssetsCache* assetsCache, int nNextHeight,
                             int nAssetsV2Height, std::set<VoteRightKey>& setHolders, std::string& strError,
                             const VotePriorTxs* pPrior = nullptr);
/**
 * The unconfirmed ancestors of tx in pool, parents first, each with the coins it spends (VP-6): a claim may draw on the
 * credit that an unconfirmed parent gives, since a block has to take the parent first. Call with cs_main and pool.cs held.
 */
VotePriorTxs VoteTokenMempoolAncestors(const CTransaction& tx, const CTxMemPool& pool, CCoinsView* pbase);
/** Names of vote tokens moved or minted by tx (inputs or outputs) */
std::set<std::string> VoteTokensOfTx(const CTransaction& tx, const CCoinsViewCache* view, int nAssetsV2Height);

UniValue VoteRecordToJSON(const CVoteRecord& record, int nTipHeight);
UniValue VoteRegistrationToJSON(const CVoteTokenRegistration& reg);

/** Is a vote token of this name expired for a block at nHeight (false if it isn't one or unknown)? */
bool IsVoteTokenExpiredAt(const std::string& strName, int nHeight);

#ifdef ENABLE_WALLET
bool CreateVoteTokenRegistrationTransaction(CWallet* pwallet, const CCoinControl& coinControl, const CVoteTokenRegistration& reg,
                                            std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey,
                                            CAmount& nFeeRequired);
#endif

#endif // RAVEN_ASSETS_VOTETOKENS_H
