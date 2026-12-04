// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_ASSETS_VAULT_H
#define RAVEN_ASSETS_VAULT_H

/**
 * Vault assets (^NAME), deployment vault_assets: fungible assets with a coin face value held in a consensus escrow,
 * melt and unmelt, remint at face value, interest or demurrage from a reserve, and binding holder votes.
 * docs/proposals/vault-assets.md has the rules by number (VA, VN, VP, VE, VR, VI, VO, VV, VS, VL). The idea is Hans
 * Schmidt's (Evrmore, "Vault Assets", 2022); the formats and rules are those of the joint text.
 *
 * The same bytes, rules and RPCs on Ravencoin and Evrmore.
 */

#include <amount.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <serialize.h>
#include <uint256.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

class CAssetsCache;
class CBlock;
class CBlockIndex;
class CCoinsViewCache;
class CNewAsset;
class Coin;
class UniValue;

//! Payload magic "VLT", version 1
static const unsigned char VAULT_MAGIC[3] = {0x56, 0x4c, 0x54};
static const uint8_t VAULT_PAYLOAD_VERSION = 1;
static const size_t VAULT_MAX_PAYLOAD = 255;

enum VaultOp : uint8_t {
    VAULT_OP_MINT = 1,
    VAULT_OP_TOPUP = 2,
    VAULT_OP_MELT = 3,
    VAULT_OP_UNMELT = 4,
    VAULT_OP_REMINT = 5,
    VAULT_OP_RESERVE = 6,
    VAULT_OP_WITHDRAW = 7,
    VAULT_OP_EXECUTE = 8
};

//! Flag bits (MINT, and the new values in REMINT)
static const uint8_t VAULT_FLAG_REMINTABLE = 0x01;
static const uint8_t VAULT_FLAG_UNMELT_BY_VOTE = 0x02;
static const uint8_t VAULT_FLAG_ZERO_REMINT_BY_VOTE = 0x04;
static const uint8_t VAULT_FLAG_TERMS_BY_VOTE = 0x08;
static const uint8_t VAULT_FLAG_METADATA_MUTABLE = 0x10;
static const uint8_t VAULT_FLAG_HAS_METADATA = 0x20; //!< format only
static const uint8_t VAULT_STORED_FLAGS = 0x1f;
//! Flags that may only go from 1 to 0; the others (unmelt_by_vote) only from 0 to 1
static const uint8_t VAULT_FLAGS_DOWN_ONLY = VAULT_FLAG_REMINTABLE | VAULT_FLAG_ZERO_REMINT_BY_VOTE | VAULT_FLAG_TERMS_BY_VOTE | VAULT_FLAG_METADATA_MUTABLE;

enum VaultActionType : uint8_t {
    VAULT_ACTION_UNMELT = 1,
    VAULT_ACTION_ZERO_REMINT = 2,
    VAULT_ACTION_TERMS = 3,
    VAULT_ACTION_WITHDRAW = 4
};

//! Bounds (VP-4) and vote constants (VV)
static const uint32_t VAULT_MIN_PERIOD = 60;
static const uint32_t VAULT_MAX_PERIOD = 525600;
static const uint32_t VAULT_DEFAULT_PERIOD = 1440;
static const int64_t VAULT_RATE_SCALE = 1000000000;   //!< rate is in parts per 10^9 of the fund per period
static const int32_t VAULT_MAX_RATE = 100000000;      //!< 10% per period
static const uint16_t VAULT_MAX_BP = 10000;            //!< quorum and threshold are in 1/10000
static const uint16_t VAULT_MIN_THRESHOLD = 5001;
static const uint16_t VAULT_DEFAULT_QUORUM = 5000;
static const int VAULT_VOTE_DELAY = 60;               //!< blocks between snapshot and first ballot (AV format)
static const int VAULT_MAX_VOTE_WINDOW = 525600;
static const int VAULT_EXECUTE_EXPIRY = 525600;

//! Burns (VD-10)
static const CAmount VAULT_REMINT_BURN = 100 * COIN;
static const CAmount VAULT_METADATA_BURN = 1 * COIN;

/** Interest terms. Positive = interest (reserve to fund), negative = demurrage (fund to reserve). */
struct CVaultTerms {
    uint32_t nPeriod = 0;
    int32_t nRate = 0;   //!< parts per 10^9 of the fund, per period
    CAmount nFixed = 0;  //!< base units per period
    CScript interestScript; //!< where reserve withdrawals go; empty when rate and fixed are 0

    bool IsZero() const { return nRate == 0 && nFixed == 0; }
    bool IsPositive() const { return nRate > 0 || nFixed > 0; }
    bool IsNegative() const { return nRate < 0 || nFixed < 0; }
    //! VP-4 bounds; strError gets "bad-vault-payload" and a description
    bool IsValid(std::string& strError) const;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nPeriod);
        READWRITE(nRate);
        READWRITE(nFixed);
        READWRITE(*(CScriptBase*)(&interestScript));
    }
    bool operator==(const CVaultTerms& o) const { return nPeriod == o.nPeriod && nRate == o.nRate && nFixed == o.nFixed && interestScript == o.interestScript; }
};

/** What a vote may decide (9.1) */
struct CVaultAction {
    uint8_t nType = 0;
    CAmount nAmount = 0; //!< types 1, 2, 4
    CVaultTerms terms;   //!< type 3

    void Encode(std::vector<unsigned char>& out) const;
    //! Reads one action at p, advances p. False if malformed
    bool Decode(const unsigned char*& p, const unsigned char* end);
    std::string TypeName() const;
};

/** One vault operation: the data of the payload output (section 4) */
class CVaultPayload
{
public:
    uint8_t nOp = 0;
    std::string strName;
    uint8_t nFlags = 0;
    uint8_t nUnits = 0;
    CAmount nAmount = 0;
    CAmount nFund = 0;
    CAmount nReserve = 0;
    CAmount nDeposit = 0;
    CAmount nPayout = 0;
    CVaultTerms terms;
    uint16_t nQuorumMin = 0;
    uint16_t nThresholdMin = 0;
    std::string strMetadataHash; //!< as CNewAsset keeps it (34, 32 or 36 bytes)
    uint256 proposal;            //!< EXECUTE
    CVaultAction action;         //!< EXECUTE

    std::vector<unsigned char> Encode() const;
    //! Strict decoding (VP-1, VP-4): strReject is "bad-vault-payload" if it fails
    bool Decode(const std::vector<unsigned char>& data, std::string& strReject);
    CScript GetScript() const;
    //! The value the payload output must carry (VP-3)
    CAmount Deposit() const;
    //! Coin taken out of escrow (VE-2)
    CAmount Release() const;
    //! Units created and destroyed (section 8)
    CAmount Created() const;
    CAmount Melted() const;
    bool NeedsOwner() const;
    std::string OpName() const;
};

//! The name's base ("^A/B" -> "A/B") and owner token ("A/B!")
std::string VaultBaseName(const std::string& strName);
std::string VaultOwnerToken(const std::string& strName);
bool IsVaultName(const std::string& strName);

//! Does the output start with OP_RETURN and a push that starts with the magic?
bool IsVaultPayloadScript(const CScript& script);
bool VaultPayloadFromScript(const CScript& script, CVaultPayload& payload, std::string& strReject);
/**
 * The transaction's payload. Returns the output index, -1 if there is none, -2 if one is malformed or there are several
 * (strReject says which). No context.
 */
int FindVaultPayload(const CTransaction& tx, CVaultPayload& payload, std::string& strReject);
//! The release the transaction claims, for the value rule (VE-2); 0 without a well-formed payload. No context.
CAmount VaultClaimedRelease(const CTransaction& tx);
//! Does the transaction carry anything vault rules look at: a payload, an AV payload, a vault name in an output?
bool IsVaultRelevantTx(const CTransaction& tx);
//! The same, or an input that spends vault units (validation must look at every such transaction)
bool IsVaultRelevantTx(const CTransaction& tx, const std::vector<Coin>& vSpent);
//! Any output with a vault name or a payload (refused before activation, VA-3/VA-4)
bool TxHasVaultForm(const CTransaction& tx);

//! SHA256 of "VLT" 01 08 str(name) action, the document hash of a binding proposal (9.4)
uint256 VaultActionHash(const std::string& strName, const CVaultAction& action);

//! floor(a * b / c), or the ceiling, exactly (a, b >= 0, c > 0). The result may exceed 64 bits: then -1
CAmount VaultMulDiv(CAmount a, CAmount b, CAmount c, bool fRoundUp);

/** The state of one vault (section 10) */
class CVaultState
{
public:
    std::string strName;
    uint8_t nFlags = 0;
    uint8_t nUnits = 0;
    CAmount nTotal = 0;
    CAmount nMelted = 0;
    CAmount nFund = 0;
    CAmount nReserve = 0;
    CVaultTerms terms;
    int32_t nStart = 0;
    int64_t nSettled = 0;
    uint16_t nQuorumMin = 0;
    uint16_t nThresholdMin = 0;
    int32_t nMintHeight = 0;
    uint256 mintTx;
    std::string strMetadataHash;

    // The binding proposal (9.2), the last one
    uint32_t nEpoch = 0;
    uint256 proposal;
    int32_t nProposalHeight = 0;
    int32_t nSnapshotHeight = 0;
    int32_t nEndHeight = 0;
    uint16_t nQuorum = 0;
    uint16_t nThreshold = 0;
    uint256 actionHash;
    CAmount nYes = 0;
    CAmount nNo = 0;
    CAmount nAbstain = 0;
    bool fExecuted = false;
    uint32_t nSnapEpoch = 0;
    CAmount nSnapCirculating = 0;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        int8_t nFormat = 1;
        READWRITE(nFormat);
        if (nFormat != 1)
            throw std::ios_base::failure("vault state: unknown format");
        READWRITE(strName);
        READWRITE(nFlags);
        READWRITE(nUnits);
        READWRITE(nTotal);
        READWRITE(nMelted);
        READWRITE(nFund);
        READWRITE(nReserve);
        READWRITE(terms);
        READWRITE(nStart);
        READWRITE(nSettled);
        READWRITE(nQuorumMin);
        READWRITE(nThresholdMin);
        READWRITE(nMintHeight);
        READWRITE(mintTx);
        READWRITE(strMetadataHash);
        READWRITE(nEpoch);
        READWRITE(proposal);
        READWRITE(nProposalHeight);
        READWRITE(nSnapshotHeight);
        READWRITE(nEndHeight);
        READWRITE(nQuorum);
        READWRITE(nThreshold);
        READWRITE(actionHash);
        READWRITE(nYes);
        READWRITE(nNo);
        READWRITE(nAbstain);
        READWRITE(fExecuted);
        READWRITE(nSnapEpoch);
        READWRITE(nSnapCirculating);
    }

    CAmount Circulating() const { return nTotal - nMelted; }
    //! Section 6
    CAmount FaceDown(CAmount nUnitsAmount) const;
    CAmount FaceUp(CAmount nUnitsAmount) const;
    //! Periods whose boundary is at or before nHeight (section 7)
    int64_t Due(int nHeight) const;
    //! One period: true if it moved coin
    bool Step();
    //! Section 7: apply every period due at nHeight. Returns the periods that moved coin
    int64_t Settle(int nHeight);
    //! What one period would move now (positive: into the fund)
    CAmount NextChange() const;
    //! Is the proposal still taking ballots or waiting (nHeight <= E)?
    bool HasOpenProposal(int nHeight) const { return !proposal.IsNull() && nHeight <= nEndHeight; }
    CAmount SnapshotCirculating() const { return nSnapEpoch == nEpoch && nEpoch != 0 ? nSnapCirculating : Circulating(); }
    //! VV-4: keep C as it was after block S before the first change above S
    void BeforeCirculatingChange(int nHeight);
    //! VV-7 with the eligible supply given
    bool ProposalPassed(CAmount nEligible) const;
    bool HasFlag(uint8_t f) const { return (nFlags & f) != 0; }
};

/** A holder's entry for one vault (VV-4, VV-5) */
struct CVaultHolder {
    CAmount nBalance = 0;
    uint32_t nSnapEpoch = 0;
    CAmount nSnapBalance = 0;
    uint32_t nBallotEpoch = 0;
    uint16_t nChoice = 0;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nBalance);
        READWRITE(nSnapEpoch);
        READWRITE(nSnapBalance);
        READWRITE(nBallotEpoch);
        READWRITE(nChoice);
    }
    CAmount Weight(uint32_t nEpoch) const { return nSnapEpoch == nEpoch ? nSnapBalance : nBalance; }
    bool IsEmpty() const { return nBalance == 0 && nSnapEpoch == 0 && nBallotEpoch == 0; }
};

typedef std::pair<std::string, CScript> CVaultHolderKey;

/** Prior entries of one block (VS-1), in the order of first change */
class CVaultBlockUndo
{
public:
    struct Entry {
        uint8_t nKind = 0; //!< 0 vault, 1 holder
        std::string strName;
        CScript holder;
        bool fExisted = false;
        CVaultState vault;
        CVaultHolder entry;

        ADD_SERIALIZE_METHODS;
        template <typename Stream, typename Operation>
        inline void SerializationOp(Stream& s, Operation ser_action)
        {
            READWRITE(nKind);
            READWRITE(strName);
            READWRITE(*(CScriptBase*)(&holder));
            READWRITE(fExisted);
            if (nKind == 0)
                READWRITE(vault);
            else
                READWRITE(entry);
        }
    };
    std::vector<Entry> vEntries;

    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        int8_t nFormat = 1;
        READWRITE(nFormat);
        if (nFormat != 1)
            throw std::ios_base::failure("vault undo: unknown format");
        READWRITE(vEntries);
    }
};

/** All vaults, kept in memory and in the asset database for the tip (vaultRegistry) */
class CVaultRegistry
{
public:
    std::map<std::string, CVaultState> mapVaults;
    std::map<CVaultHolderKey, CVaultHolder> mapHolders;
    std::map<uint256, std::string> mapProposals; //!< last proposal of each vault -> vault
    uint256 hashBestBlock;

    bool GetVault(const std::string& strName, CVaultState& state) const;
    CVaultHolder GetHolder(const std::string& strName, const CScript& holder) const;
    void SetVault(const CVaultState& state);
    void SetHolder(const std::string& strName, const CScript& holder, const CVaultHolder& entry);
    void ApplyUndo(const CVaultBlockUndo& undo, const uint256& hashPrev);
    CAmount EscrowTotal() const;
    bool IsEmpty() const { return mapVaults.empty(); }
};

extern CVaultRegistry vaultRegistry;

/** Changes of a block or a transaction on top of a registry; records the prior entries for undo */
class CVaultView
{
public:
    explicit CVaultView(const CVaultRegistry* pbase) : base(pbase) {}
    bool GetVault(const std::string& strName, CVaultState& state) const;
    void SetVault(const CVaultState& state);
    CVaultHolder GetHolder(const std::string& strName, const CScript& holder) const;
    void SetHolder(const std::string& strName, const CScript& holder, const CVaultHolder& entry);
    bool FindProposal(const uint256& txid, std::string& strName) const;
    //! Write the changes into reg; the prior entries go into undo in the order of first change
    void Commit(CVaultRegistry& reg, CVaultBlockUndo& undo) const;
    bool IsEmpty() const { return vaults.empty() && holders.empty(); }

private:
    const CVaultRegistry* base;
    std::map<std::string, CVaultState> vaults;
    std::map<CVaultHolderKey, CVaultHolder> holders;
    std::vector<std::pair<uint8_t, CVaultHolderKey>> vOrder;
};

/** What one transaction did, for the caller's asset record (MINT, REMINT, action 2) */
struct CVaultTxEffects {
    bool fPayload = false;
    CVaultPayload payload;
    bool fMint = false;
    bool fRecordChanged = false;
    std::string strOwnerAddress; //!< where the owner token went (MINT)
    CAmount nRelease = 0;
};

//! The holder of a script: its K, S or A base, empty if none
CScript VaultHolderOf(const CScript& script);

/**
 * Checks one transaction against the vault state in view and applies it there (sections 8 and 9). vSpent are the
 * coins its inputs spend, in order. pindexPrev and nHeight: the block's parent and height (the tip and the next height
 * for the mempool). assets may be null (replay of a block that was validated): then the checks against the asset
 * database are skipped. strReject is the reason if it returns false.
 */
bool VaultProcessTx(const CTransaction& tx, const std::vector<Coin>& vSpent, const CBlockIndex* pindexPrev, int nHeight,
                    int nAssetsV2Height, const CAssetsCache* assets, CVaultView& view, CVaultTxEffects& fx, std::string& strReject);

//! The address the transaction sends the vault's owner token to ("" if none)
std::string VaultOwnerOutputAddress(const CTransaction& tx, const std::string& strName);

//! The asset record of a vault as getassetdata shows it
CNewAsset VaultAssetRecord(const CVaultState& state);

//! Registry upkeep, like the mineable registry: tip changes, the state at an ancestor, start
bool VaultConnectBlock(const CBlock& block, const CBlockIndex* pindex);
bool VaultDisconnectBlock(const CBlockIndex* pindex);
bool VaultRegistryAt(const CBlockIndex* pindex, CVaultRegistry& registry);
bool VaultLoad();

//! Digest lines (VS-3)
void VaultDigestLines(const CVaultRegistry& registry, std::vector<std::string>& lines);

//! JSON for RPCs
UniValue VaultToJSON(const CVaultState& state, int nTipHeight, const CVaultRegistry& registry);
UniValue VaultPayloadToJSON(const CVaultPayload& payload);
//! The state settled to nHeight (VI-1)
CVaultState VaultSettledAt(const CVaultState& state, int nHeight);
/**
 * What melting nAmount units of a vault would pay in block nHeight (settled to it, face value rounded down), as offers
 * and HTLCs show it. pFaceOne: one whole unit; pVoteEnd: the end height of an open proposal, else -1. False if strName
 * is not a vault. The caller holds cs_main.
 */
bool VaultMeltValue(const std::string& strName, CAmount nAmount, int nHeight, CAmount& nValue, CAmount* pFaceOne = nullptr, int* pVoteEnd = nullptr);
//! Eligible supply and the C snapshot of the vault's proposal (VV-6)
CAmount VaultEligibleSupply(const CVaultState& state, const CVaultRegistry& registry);

#endif // RAVEN_ASSETS_VAULT_H
