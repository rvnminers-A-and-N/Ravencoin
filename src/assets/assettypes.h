// Copyright (c) 2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVENCOIN_NEWASSET_H
#define RAVENCOIN_NEWASSET_H

#include <algorithm>
#include <cstring>
#include <ios>
#include <string>
#include <sstream>
#include <list>
#include <unordered_map>
#include "amount.h"
#include "script/standard.h"
#include "primitives/transaction.h"

#define MAX_UNIT 8
#define MIN_UNIT 0

class CAssetsCache;

enum class AssetType
{
    ROOT = 0,
    SUB = 1,
    UNIQUE = 2,
    MSGCHANNEL = 3,
    QUALIFIER = 4,
    SUB_QUALIFIER = 5,
    RESTRICTED = 6,
    VOTE = 7,
    REISSUE = 8,
    OWNER = 9,
    NULL_ADD_QUALIFIER = 10,
    INVALID = 11,
    MINEABLE = 12 // "&" + root or sub-asset name, created by a mineable registration (assets_v2, issue #1120)
};

enum class QualifierType
{
    REMOVE_QUALIFIER = 0,
    ADD_QUALIFIER = 1
};

enum class RestrictedType
{
    UNFREEZE_ADDRESS = 0,
    FREEZE_ADDRESS= 1,
    GLOBAL_UNFREEZE = 2,
    GLOBAL_FREEZE = 3
};

int IntFromAssetType(AssetType type);
AssetType AssetTypeFromInt(int nType);

//! What an assets_v2 update does
enum class AssetUpdateOperation : int8_t
{
    REISSUE = 1,
    METADATA = 2,
    REMINT = 3
};

const char IPFS_SHA2_256 = 0x12;
const char TXID_NOTIFIER = 0x54;
const char IPFS_SHA2_256_LEN = 0x20;

template <typename Stream, typename Operation>
bool ReadWriteAssetHash(Stream &s, Operation ser_action, std::string &strIPFSHash)
{
    // assuming 34-byte IPFS SHA2-256 decoded hash (0x12, 0x20, 32 more bytes)
    if (ser_action.ForRead())
    {
        strIPFSHash = "";
        if (!s.empty() and s.size() >= 33) {
            char _sha2_256;
            ::Unserialize(s, _sha2_256);
            std::basic_string<char> hash;
            ::Unserialize(s, hash);

            std::ostringstream os;

            // If it is an ipfs hash, we put the Q and the m 'Qm' at the front
            if (_sha2_256 == IPFS_SHA2_256)
                os << IPFS_SHA2_256 << IPFS_SHA2_256_LEN;

            os << hash.substr(0, 32); // Get the 32 bytes of data
            strIPFSHash = os.str();
            return true;
        }
    }
    else
    {
        if (strIPFSHash.length() == 34) {
            ::Serialize(s, IPFS_SHA2_256);
            ::Serialize(s, strIPFSHash.substr(2));
            return true;
        } else if (strIPFSHash.length() == 32) {
            ::Serialize(s, TXID_NOTIFIER);
            ::Serialize(s, strIPFSHash);
            return true;
        }
    }
    return false;
};

class CNewAsset
{
public:
    std::string strName; // MAX 31 Bytes
    CAmount nAmount;     // 8 Bytes
    int8_t units;        // 1 Byte
    int8_t nReissuable;  // 1 Byte
    int8_t nHasIPFS;     // 1 Byte
    std::string strIPFSHash; // MAX 40 Bytes

    // assets_v2 (docs/proposals/assets-v2-metadata.md). The legacy issue data and the legacy database record don't
    // have these fields; an asset that only ever saw legacy forms keeps the values of SetNull().
    int8_t nIssueVersion;    // 1 or 2, never changes
    int8_t nRecordVersion;   // 1 until the first version 2 form (issue or update), then 2
    int8_t nMetadataMutable; // only with nRecordVersion 2, see IsMetadataMutable()
    int8_t nRemintable;      // only with nRecordVersion 2, see IsRemintable()
    std::string strPermanentIPFSHash;
    CAmount nBurnedTotal;     // sent to the burn-mint address, ever
    CAmount nCurrentlyBurned; // of that, not reminted

    // Tolls (version 3 issue data, docs/proposals/tolls.md). An asset has toll data if it was issued with a toll; the
    // amount may later be 0, which is no toll for good.
    CAmount nTollAmount;         // coin per whole unit
    std::string strTollHolder;   // base script (raw bytes); empty: no toll data
    int8_t nTollAmountMutable;
    int8_t nTollHolderMutable;

    // assets_v3 (docs/proposals/assets-v3.md). Only records with any of these non-zero use database version 04
    int8_t nConsumable;          // CS: units sent to the consume address are consumed
    CAmount nConsumedTotal;      // consumed, ever
    int32_t nExpiryHeight;       // EX: a unique can't move from this height on; 0: never. Set when the issue is connected
    int32_t nExpiryBlocks;       // EX: the duration in the issue data (Q flag bit 6); not stored in the record
    uint16_t nTollBps;           // PT: percentage toll in basis points, 0: fixed toll only
    int8_t nTollBpsMutable;
    CAmount nTollMin;            // PT-10: flat minimum of a percentage toll per transaction, 0: none
    int32_t nGenerationHeight;   // RI: height of the issue of an expired unique's name again (0: first issue)

    CNewAsset()
    {
        SetNull();
    }

    CNewAsset(const std::string& strName, const CAmount& nAmount, const int& units, const int& nReissuable, const int& nHasIPFS, const std::string& strIPFSHash);
    CNewAsset(const std::string& strName, const CAmount& nAmount);

    CNewAsset(const CNewAsset& asset) = default;
    CNewAsset& operator=(const CNewAsset& asset) = default;

    void SetNull()
    {
        strName= "";
        nAmount = 0;
        units = int8_t(MAX_UNIT);
        nReissuable = int8_t(0);
        nHasIPFS = int8_t(0);
        strIPFSHash = "";
        nIssueVersion = int8_t(1);
        nRecordVersion = int8_t(1);
        nMetadataMutable = int8_t(0);
        nRemintable = int8_t(0);
        strPermanentIPFSHash = "";
        nBurnedTotal = 0;
        nCurrentlyBurned = 0;
        nTollAmount = 0;
        strTollHolder = "";
        nTollAmountMutable = 0;
        nTollHolderMutable = 0;
        nConsumable = 0;
        nConsumedTotal = 0;
        nExpiryHeight = 0;
        nExpiryBlocks = 0;
        nTollBps = 0;
        nTollBpsMutable = 0;
        nTollMin = 0;
        nGenerationHeight = 0;
    }

    //! Anything of assets_v3 in the record (database version 04)?
    bool HasV3Data() const
    {
        return nConsumable != 0 || nConsumedTotal != 0 || nExpiryHeight != 0 || nTollBps != 0 || nTollBpsMutable != 0 ||
               nTollMin != 0 || nGenerationHeight != 0;
    }
    //! Is the unique expired for a block at height nHeight (EX)?
    bool IsExpiredAt(int nHeight) const { return nExpiryHeight > 0 && nHeight >= nExpiryHeight; }
    //! May its name be issued again in a block at height nHeight (RI-1: expired, and the grace period is over)?
    bool IsPastGraceAt(int nHeight, int nGraceBlocks) const
    {
        return nExpiryHeight > 0 && (int64_t)nHeight >= (int64_t)nExpiryHeight + nGraceBlocks;
    }

    //! Was the asset issued with a toll (version 3)? Its terms may since have dropped to no toll
    bool HasTollData() const { return !strTollHolder.empty(); }
    //! Does a transfer of it pay a toll?
    bool HasActiveToll() const { return HasTollData() && nTollAmount > 0; }

    //! The effective flags: a version 1 record has them only through reissuable, nothing is stored for them
    bool IsReissuable() const { return nReissuable != 0; }
    bool IsMetadataMutable() const { return nRecordVersion == 1 ? IsReissuable() : nMetadataMutable != 0; }
    bool IsRemintable() const { return nRecordVersion == 1 ? IsReissuable() : nRemintable != 0; }
    //! The metadata hash, empty if there is none
    std::string GetMetadataHash() const { return nHasIPFS ? strIPFSHash : std::string(); }
    //! Is there anything the legacy record has no room for?
    bool HasV2Data() const { return nIssueVersion != 1 || nRecordVersion != 1 || nBurnedTotal != 0 || HasTollData() || HasV3Data(); }

    bool IsNull() const;
    std::string ToString();

    void ConstructTransaction(CScript& script) const;
    void ConstructOwnerTransaction(CScript& script) const;

    // The legacy form (letter q). The version 2 issue data (letter Q) is EncodeIssueV2() in assetsv2.h
    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(strName);
        READWRITE(nAmount);
        READWRITE(units);
        READWRITE(nReissuable);
        READWRITE(nHasIPFS);
        if (nHasIPFS == 1) {
            ReadWriteAssetHash(s, ser_action, strIPFSHash);
        }
    }
};

/**
 * The database form of an asset. An asset without assets_v2 data has the legacy form, byte for byte. Otherwise it is
 * the bytes below, then every field. The first nine read as a string length above MAX_SIZE, so that a release that
 * doesn't know this form refuses the record instead of reading part of it. The last one is the version.
 */
static const unsigned char ASSET_RECORD_V2[9] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x02};
//! The same with version 3: the toll fields follow the others. Only assets with toll data are written so
static const unsigned char ASSET_RECORD_TOLL_VERSION = 0x03;
//! Version 4 (assets_v3, DB-1): the toll fields always, then the assets_v3 fields. Only assets with assets_v3 data
static const unsigned char ASSET_RECORD_V3_VERSION = 0x04;

template <typename Stream>
void WriteFullAssetRecord(Stream& s, const CNewAsset& asset)
{
    s.write((const char*)ASSET_RECORD_V2, sizeof(ASSET_RECORD_V2) - 1);
    const unsigned char version = asset.HasV3Data() ? ASSET_RECORD_V3_VERSION : asset.HasTollData() ? ASSET_RECORD_TOLL_VERSION : ASSET_RECORD_V2[8];
    s.write((const char*)&version, 1);
    ::Serialize(s, asset.strName);
    ::Serialize(s, asset.nAmount);
    ::Serialize(s, asset.units);
    ::Serialize(s, asset.nReissuable);
    ::Serialize(s, asset.nHasIPFS);
    ::Serialize(s, asset.strIPFSHash);
    ::Serialize(s, asset.nIssueVersion);
    ::Serialize(s, asset.nRecordVersion);
    ::Serialize(s, asset.nMetadataMutable);
    ::Serialize(s, asset.nRemintable);
    ::Serialize(s, asset.strPermanentIPFSHash);
    ::Serialize(s, asset.nBurnedTotal);
    ::Serialize(s, asset.nCurrentlyBurned);
    if (asset.HasTollData() || asset.HasV3Data()) {
        ::Serialize(s, asset.nTollAmount);
        ::Serialize(s, asset.strTollHolder);
        ::Serialize(s, asset.nTollAmountMutable);
        ::Serialize(s, asset.nTollHolderMutable);
    }
    if (asset.HasV3Data()) {
        ::Serialize(s, asset.nConsumable);
        ::Serialize(s, asset.nConsumedTotal);
        ::Serialize(s, asset.nExpiryHeight);
        ::Serialize(s, asset.nTollBps);
        ::Serialize(s, asset.nTollBpsMutable);
        ::Serialize(s, asset.nTollMin);
        ::Serialize(s, asset.nGenerationHeight);
    }
}

template <typename Stream>
void WriteAssetRecord(Stream& s, const CNewAsset& asset)
{
    if (asset.HasV2Data())
        WriteFullAssetRecord(s, asset);
    else
        ::Serialize(s, asset);
}

template <typename Stream>
void ReadAssetRecord(Stream& s, CNewAsset& asset)
{
    asset.SetNull();
    unsigned char first;
    ::Unserialize(s, first);
    if (first != ASSET_RECORD_V2[0]) {
        // Legacy: first is the length of the name
        if (first >= 253)
            throw std::ios_base::failure("asset record: name too long");
        asset.strName.resize(first);
        if (first > 0)
            s.read(&asset.strName[0], first);
        ::Unserialize(s, asset.nAmount);
        ::Unserialize(s, asset.units);
        ::Unserialize(s, asset.nReissuable);
        ::Unserialize(s, asset.nHasIPFS);
        if (asset.nHasIPFS == 1)
            ReadWriteAssetHash(s, CSerActionUnserialize(), asset.strIPFSHash);
        return;
    }
    unsigned char rest[sizeof(ASSET_RECORD_V2) - 1];
    s.read((char*)rest, sizeof(rest));
    const bool fV3 = rest[sizeof(rest) - 1] == ASSET_RECORD_V3_VERSION;
    const bool fToll = rest[sizeof(rest) - 1] == ASSET_RECORD_TOLL_VERSION || fV3;
    if (memcmp(rest, ASSET_RECORD_V2 + 1, sizeof(rest) - 1) != 0 || (rest[sizeof(rest) - 1] != ASSET_RECORD_V2[8] && !fToll))
        throw std::ios_base::failure("asset record: unknown version");
    ::Unserialize(s, asset.strName);
    ::Unserialize(s, asset.nAmount);
    ::Unserialize(s, asset.units);
    ::Unserialize(s, asset.nReissuable);
    ::Unserialize(s, asset.nHasIPFS);
    ::Unserialize(s, asset.strIPFSHash);
    ::Unserialize(s, asset.nIssueVersion);
    ::Unserialize(s, asset.nRecordVersion);
    ::Unserialize(s, asset.nMetadataMutable);
    ::Unserialize(s, asset.nRemintable);
    ::Unserialize(s, asset.strPermanentIPFSHash);
    ::Unserialize(s, asset.nBurnedTotal);
    ::Unserialize(s, asset.nCurrentlyBurned);
    if (fToll) {
        ::Unserialize(s, asset.nTollAmount);
        ::Unserialize(s, asset.strTollHolder);
        ::Unserialize(s, asset.nTollAmountMutable);
        ::Unserialize(s, asset.nTollHolderMutable);
        if (asset.strTollHolder.empty() && !fV3)
            throw std::ios_base::failure("asset record: toll without holder");
    }
    if (fV3) {
        ::Unserialize(s, asset.nConsumable);
        ::Unserialize(s, asset.nConsumedTotal);
        ::Unserialize(s, asset.nExpiryHeight);
        ::Unserialize(s, asset.nTollBps);
        ::Unserialize(s, asset.nTollBpsMutable);
        ::Unserialize(s, asset.nTollMin);
        ::Unserialize(s, asset.nGenerationHeight);
    }
}

template <typename Stream>
inline void ReadWriteAssetRecord(Stream& s, CSerActionSerialize, const CNewAsset& asset) { WriteAssetRecord(s, asset); }
template <typename Stream>
inline void ReadWriteAssetRecord(Stream& s, CSerActionUnserialize, CNewAsset& asset) { ReadAssetRecord(s, asset); }
//! The same with the full form for every asset
template <typename Stream>
inline void ReadWriteFullAssetRecord(Stream& s, CSerActionSerialize, const CNewAsset& asset) { WriteFullAssetRecord(s, asset); }
template <typename Stream>
inline void ReadWriteFullAssetRecord(Stream& s, CSerActionUnserialize, CNewAsset& asset) { ReadAssetRecord(s, asset); }

class AssetComparator
{
public:
    bool operator()(const CNewAsset& s1, const CNewAsset& s2) const
    {
        return s1.strName < s2.strName;
    }
};

class CDatabasedAssetData
{
public:
    CNewAsset asset;
    int nHeight;
    uint256 blockHash;

    CDatabasedAssetData(const CNewAsset& asset, const int& nHeight, const uint256& blockHash);
    CDatabasedAssetData();

    void SetNull()
    {
        asset.SetNull();
        nHeight = -1;
        blockHash = uint256();
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        ReadWriteAssetRecord(s, ser_action, asset);
        READWRITE(nHeight);
        READWRITE(blockHash);
    }
};

//! assets_v3 lock suffix of transfer data (NB-1): "NB", then u32 not_before
static const unsigned char ASSET_LOCK_TAG[2] = {0x4e, 0x42};
static const size_t ASSET_LOCK_SUFFIX_SIZE = 6;
//! assets_v3 renewal suffix (RN-1): "RN", then u32 duration in blocks. Same size and place as the lock
static const unsigned char ASSET_RENEW_TAG[2] = {0x52, 0x4e};
//! assets_v3 explicit consumption suffix (CS-13): "CS", u8 length, then the reason (at most 28 bytes)
static const unsigned char ASSET_CONSUME_TAG[2] = {0x43, 0x53};
static const size_t MAX_CONSUME_REASON_SIZE = 28; // with the OP_DROP the parsers leave, 32 bytes: below the 33 at which legacy readers take a hash field

/**
 * The hash field of transfer data. As ReadWriteAssetHash, and also the CIDv1 field of H-1 (assets_v3, CID-1): type 01,
 * length 36, then 01 <codec 55|70> <multihash 12|1e> 20 <32 bytes>. Other fields of type 01 read as before.
 */
template <typename Stream, typename Operation>
bool ReadWriteTransferHash(Stream &s, Operation ser_action, std::string &strHash)
{
    if (ser_action.ForRead()) {
        if (!s.empty() && s.size() >= 38) {
            const char* p = &s[0];
            if (p[0] == 0x01 && p[1] == 0x24 && p[2] == 0x01 && (p[3] == 0x55 || p[3] == 0x70) &&
                (p[4] == 0x12 || p[4] == 0x1e) && p[5] == 0x20) {
                char skip[2];
                s.read(skip, 2);
                strHash.resize(36);
                s.read(&strHash[0], 36);
                return true;
            }
        }
        return ReadWriteAssetHash(s, ser_action, strHash);
    }
    if (strHash.size() == 36) {
        const char head[2] = {0x01, 0x24};
        s.write(head, 2);
        s.write(strHash.data(), 36);
        return true;
    }
    return ReadWriteAssetHash(s, ser_action, strHash);
}

class CAssetTransfer
{
public:
    std::string strName;
    CAmount nAmount;
    std::string message;
    int64_t nExpireTime;
    int32_t nNotBefore; // assets_v3 (NB): the coin can't be spent below this height; 0: no lock
    int32_t nRenewBlocks; // assets_v3 (RN): renews the expiring unique by this many blocks; 0: no renewal
    bool fConsume;        // assets_v3 (CS-13): explicit consumption, with strConsumeReason
    std::string strConsumeReason;

    CAssetTransfer()
    {
        SetNull();
    }

    void SetNull()
    {
        nAmount = 0;
        strName = "";
        message = "";
        nExpireTime = 0;
        nNotBefore = 0;
        nRenewBlocks = 0;
        fConsume = false;
        strConsumeReason = "";
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(strName);
        READWRITE(nAmount);
        bool validIPFS = ReadWriteTransferHash(s, ser_action, message);
        if (validIPFS) {
            if (ser_action.ForRead()) {
                if (!s.empty() && s.size() >= sizeof(int64_t)) {
                    ::Unserialize(s, nExpireTime);
                }
            } else {
                if (nExpireTime != 0) {
                    ::Serialize(s, nExpireTime);
                }
            }
        }
        // NB-1: exactly six bytes left, "NB" and the height (the script parsers leave its OP_DROP in the stream too).
        // The legacy reading stops before them
        // RN-1: the renewal takes the same six bytes with "RN". CS-13: "CS", a length and the reason, nothing after it
        if (ser_action.ForRead()) {
            const bool fSixBytes = s.size() == ASSET_LOCK_SUFFIX_SIZE || (s.size() == ASSET_LOCK_SUFFIX_SIZE + 1 && (unsigned char)s[ASSET_LOCK_SUFFIX_SIZE] == 0x75);
            if (fSixBytes && !((unsigned char)s[0] == ASSET_CONSUME_TAG[0] && (unsigned char)s[1] == ASSET_CONSUME_TAG[1])) {
                unsigned char tag[2];
                s.read((char*)tag, 2);
                uint32_t nHeight;
                ::Unserialize(s, nHeight);
                if (tag[0] == ASSET_LOCK_TAG[0] && tag[1] == ASSET_LOCK_TAG[1] && nHeight >= 1 && nHeight <= 0x7fffffff)
                    nNotBefore = (int32_t)nHeight;
                else if (tag[0] == ASSET_RENEW_TAG[0] && tag[1] == ASSET_RENEW_TAG[1] && nHeight >= 1 && nHeight <= 0x7fffffff)
                    nRenewBlocks = (int32_t)nHeight;
            } else if (s.size() >= 3 && (unsigned char)s[0] == ASSET_CONSUME_TAG[0] && (unsigned char)s[1] == ASSET_CONSUME_TAG[1]) {
                const size_t nLen = (unsigned char)s[2];
                if (nLen <= MAX_CONSUME_REASON_SIZE &&
                    (s.size() == 3 + nLen || (s.size() == 4 + nLen && (unsigned char)s[3 + nLen] == 0x75))) {
                    char head[3];
                    s.read(head, 3);
                    strConsumeReason.resize(nLen);
                    if (nLen)
                        s.read(&strConsumeReason[0], nLen);
                    fConsume = true;
                }
            }
        } else if (nNotBefore > 0) {
            s.write((const char*)ASSET_LOCK_TAG, 2);
            ::Serialize(s, (uint32_t)nNotBefore);
        } else if (nRenewBlocks > 0) {
            s.write((const char*)ASSET_RENEW_TAG, 2);
            ::Serialize(s, (uint32_t)nRenewBlocks);
        } else if (fConsume) {
            s.write((const char*)ASSET_CONSUME_TAG, 2);
            const unsigned char nLen = (unsigned char)std::min(strConsumeReason.size(), MAX_CONSUME_REASON_SIZE);
            s.write((const char*)&nLen, 1);
            s.write(strConsumeReason.data(), nLen);
        }
    }

    CAssetTransfer(const std::string& strAssetName, const CAmount& nAmount, const std::string& message = "", const int64_t& nExpireTime = 0);
    bool IsValid(std::string& strError) const;
    void ConstructTransaction(CScript& script) const;
    bool ContextualCheckAgainstVerifyString(CAssetsCache *assetCache, const std::string& address, std::string& strError) const;
};

class CReissueAsset
{
public:
    std::string strName;
    CAmount nAmount;
    int8_t nUnits;
    int8_t nReissuable;
    std::string strIPFSHash;

    // assets_v2 update (letter R). nVersion 1 is the legacy reissue, which has none of the fields below
    int8_t nVersion;
    int8_t nOperation; // AssetUpdateOperation
    int8_t nMetadataMutable;
    int8_t nRemintable;
    std::string strPermanentIPFSHash;

    // Tolls: fToll is version 3 data (nVersion stays 2), with the new toll terms
    bool fToll;
    CAmount nTollAmount;
    std::string strTollHolder;
    int8_t nTollAmountMutable;
    int8_t nTollHolderMutable;

    // assets_v3: the new value of consumable (R flag bit 5, CS-2) and the percentage toll (PT, version 3 data)
    int8_t nConsumable;
    uint16_t nTollBps;
    int8_t nTollBpsMutable;
    CAmount nTollMin; // PT-10

    CReissueAsset()
    {
        SetNull();
    }

    void SetNull()
    {
        nAmount = 0;
        strName = "";
        nUnits = 0;
        nReissuable = 1;
        strIPFSHash = "";
        nVersion = 1;
        nOperation = 0;
        nMetadataMutable = 0;
        nRemintable = 0;
        strPermanentIPFSHash = "";
        fToll = false;
        nTollAmount = 0;
        strTollHolder = "";
        nTollAmountMutable = 0;
        nTollHolderMutable = 0;
        nConsumable = 0;
        nTollBps = 0;
        nTollBpsMutable = 0;
        nTollMin = 0;
    }

    // The legacy form (letter r). The version 2 update data (letter R) is EncodeUpdateV2() in assetsv2.h
    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(strName);
        READWRITE(nAmount);
        READWRITE(nUnits);
        READWRITE(nReissuable);
        ReadWriteAssetHash(s, ser_action, strIPFSHash);
    }

    CReissueAsset(const std::string& strAssetName, const CAmount& nAmount, const int& nUnits, const int& nReissuable, const std::string& strIPFSHash);
    void ConstructTransaction(CScript& script) const;
    bool IsNull() const;
};

class CNullAssetTxData {
public:
    std::string asset_name;
    int8_t flag; // on/off but could be used to determine multiple options later on

    CNullAssetTxData()
    {
        SetNull();
    }

    void SetNull()
    {
        flag = -1;
        asset_name = "";
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(asset_name);
        READWRITE(flag);
    }

    CNullAssetTxData(const std::string& strAssetname, const int8_t& nFlag);
    bool IsValid(std::string& strError, CAssetsCache& assetCache, bool fForceCheckPrimaryAssetExists) const;
    void ConstructTransaction(CScript& script) const;
    void ConstructGlobalRestrictionTransaction(CScript &script) const;
};

/** The maximum number of asset names that a P2AH preimage may commit to */
#define MAX_ASSET_AUTH_NAMES 15

/**
 * Pay-to-asset-hash (P2AH) preimage.
 *
 * Commits to an m-of-n set of owner ("ASSET!") and unique ("ROOT#TAG") asset names. A P2AH
 * output's script contains Hash160 of the serialization of this object. To spend a P2AH output,
 * the spending transaction reveals this preimage in the input's scriptSig and must transfer
 * (move through inputs and outputs) at least nRequired of the named assets.
 *
 * Serialized: nRequired (1 byte), then the names as a vector of strings (counts are CompactSize,
 * always one byte at these limits). A first byte of 0x10 or more can't be valid (at most 15 names)
 * and is reserved for later forms.
 */
class CAssetAuthPreimage
{
public:
    uint8_t nRequired;                          // m: how many of the named owner assets must move
    std::vector<std::string> vOwnerAssetNames;  // n: owner asset names, sorted ascending and unique

    CAssetAuthPreimage()
    {
        SetNull();
    }

    CAssetAuthPreimage(const uint8_t& nRequired, const std::vector<std::string>& vOwnerAssetNames);

    void SetNull()
    {
        nRequired = 0;
        vOwnerAssetNames.clear();
    }

    bool IsNull() const
    {
        return nRequired == 0 && vOwnerAssetNames.empty();
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nRequired);
        READWRITE(vOwnerAssetNames);
    }

    bool IsValid(std::string& strError) const;
    /** Hash160 of the serialization of this preimage. Only call on valid preimages */
    uint160 GetHash() const;
    /** Construct the 25 byte P2AH base scriptPubKey that commits to this preimage */
    void ConstructTransaction(CScript& script) const;
};

class CNullAssetTxVerifierString {

public:
    std::string verifier_string;

    CNullAssetTxVerifierString()
    {
        SetNull();
    }

    void SetNull()
    {
        verifier_string ="";
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(verifier_string);
    }

    CNullAssetTxVerifierString(const std::string& verifier);
    void ConstructTransaction(CScript& script) const;
};

/** THESE ARE ONLY TO BE USED WHEN ADDING THINGS TO THE CACHE DURING CONNECT AND DISCONNECT BLOCK */
struct CAssetCacheNewAsset
{
    CNewAsset asset;
    std::string address;
    uint256 blockHash;
    int blockHeight;

    CAssetCacheNewAsset(const CNewAsset& asset, const std::string& address, const int& blockHeight, const uint256& blockHash)
    {
        this->asset = asset;
        this->address = address;
        this->blockHash = blockHash;
        this->blockHeight = blockHeight;
    }

    bool operator<(const CAssetCacheNewAsset& rhs) const
    {
        return asset.strName < rhs.asset.strName;
    }
};

struct CAssetCacheReissueAsset
{
    CReissueAsset reissue;
    std::string address;
    COutPoint out;
    uint256 blockHash;
    int blockHeight;


    CAssetCacheReissueAsset(const CReissueAsset& reissue, const std::string& address, const COutPoint& out, const int& blockHeight, const uint256& blockHash)
    {
        this->reissue = reissue;
        this->address = address;
        this->out = out;
        this->blockHash = blockHash;
        this->blockHeight = blockHeight;
    }

    bool operator<(const CAssetCacheReissueAsset& rhs) const
    {
        return out < rhs.out;
    }

};

struct CAssetCacheNewTransfer
{
    CAssetTransfer transfer;
    std::string address;
    COutPoint out;

    CAssetCacheNewTransfer(const CAssetTransfer& transfer, const std::string& address, const COutPoint& out)
    {
        this->transfer = transfer;
        this->address = address;
        this->out = out;
    }

    bool operator<(const CAssetCacheNewTransfer& rhs ) const
    {
        return out < rhs.out;
    }
};

struct CAssetCacheNewOwner
{
    std::string assetName;
    std::string address;

    CAssetCacheNewOwner(const std::string& assetName, const std::string& address)
    {
        this->assetName = assetName;
        this->address = address;
    }

    bool operator<(const CAssetCacheNewOwner& rhs) const
    {

        return assetName < rhs.assetName;
    }
};

struct CAssetCacheUndoAssetAmount
{
    std::string assetName;
    std::string address;
    CAmount nAmount;

    CAssetCacheUndoAssetAmount(const std::string& assetName, const std::string& address, const CAmount& nAmount)
    {
        this->assetName = assetName;
        this->address = address;
        this->nAmount = nAmount;
    }
};

struct CAssetCacheSpendAsset
{
    std::string assetName;
    std::string address;
    CAmount nAmount;

    CAssetCacheSpendAsset(const std::string& assetName, const std::string& address, const CAmount& nAmount)
    {
        this->assetName = assetName;
        this->address = address;
        this->nAmount = nAmount;
    }
};

struct CAssetCacheQualifierAddress {
    std::string assetName;
    std::string address;
    QualifierType type;

    CAssetCacheQualifierAddress(const std::string &assetName, const std::string &address, const QualifierType &type) {
        this->assetName = assetName;
        this->address = address;
        this->type = type;
    }

    bool operator<(const CAssetCacheQualifierAddress &rhs) const {
        return assetName < rhs.assetName || (assetName == rhs.assetName && address < rhs.address);
    }

    uint256 GetHash();
};

struct CAssetCacheRootQualifierChecker {
    std::string rootAssetName;
    std::string address;

    CAssetCacheRootQualifierChecker(const std::string &assetName, const std::string &address) {
        this->rootAssetName = assetName;
        this->address = address;
    }

    bool operator<(const CAssetCacheRootQualifierChecker &rhs) const {
        return rootAssetName < rhs.rootAssetName || (rootAssetName == rhs.rootAssetName && address < rhs.address);
    }

    uint256 GetHash();
};

struct CAssetCacheRestrictedAddress
{
    std::string assetName;
    std::string address;
    RestrictedType type;

    CAssetCacheRestrictedAddress(const std::string& assetName, const std::string& address, const RestrictedType& type)
    {
        this->assetName = assetName;
        this->address = address;
        this->type = type;
    }

    bool operator<(const CAssetCacheRestrictedAddress& rhs) const
    {
        return assetName < rhs.assetName || (assetName == rhs.assetName && address < rhs.address);
    }

    uint256 GetHash();
};

struct CAssetCacheRestrictedGlobal
{
    std::string assetName;
    RestrictedType type;

    CAssetCacheRestrictedGlobal(const std::string& assetName, const RestrictedType& type)
    {
        this->assetName = assetName;
        this->type = type;
    }

    bool operator<(const CAssetCacheRestrictedGlobal& rhs) const
    {
        return assetName < rhs.assetName;
    }
};

struct CAssetCacheRestrictedVerifiers
{
    std::string assetName;
    std::string verifier;
    bool fUndoingRessiue;

    CAssetCacheRestrictedVerifiers(const std::string& assetName, const std::string& verifier)
    {
        this->assetName = assetName;
        this->verifier = verifier;
        fUndoingRessiue = false;
    }

    bool operator<(const CAssetCacheRestrictedVerifiers& rhs) const
    {
        return assetName < rhs.assetName;
    }
};

// Least Recently Used Cache
template<typename cache_key_t, typename cache_value_t>
class CLRUCache
{
public:
    typedef typename std::pair<cache_key_t, cache_value_t> key_value_pair_t;
    typedef typename std::list<key_value_pair_t>::iterator list_iterator_t;

    CLRUCache(size_t max_size) : maxSize(max_size)
    {
    }
    CLRUCache()
    {
        SetNull();
    }

    void Put(const cache_key_t& key, const cache_value_t& value)
    {
        auto it = cacheItemsMap.find(key);
        cacheItemsList.push_front(key_value_pair_t(key, value));
        if (it != cacheItemsMap.end())
        {
            cacheItemsList.erase(it->second);
            cacheItemsMap.erase(it);
        }
        cacheItemsMap[key] = cacheItemsList.begin();

        if (cacheItemsMap.size() > maxSize)
        {
            auto last = cacheItemsList.end();
            last--;
            cacheItemsMap.erase(last->first);
            cacheItemsList.pop_back();
        }
    }

    void Erase(const cache_key_t& key)
    {
        auto it = cacheItemsMap.find(key);
        if (it != cacheItemsMap.end())
        {
            cacheItemsList.erase(it->second);
            cacheItemsMap.erase(it);
        }
    }

    const cache_value_t& Get(const cache_key_t& key)
    {
        auto it = cacheItemsMap.find(key);
        if (it == cacheItemsMap.end())
        {
            throw std::range_error("There is no such key in cache");
        }
        else
        {
            cacheItemsList.splice(cacheItemsList.begin(), cacheItemsList, it->second);
            return it->second->second;
        }
    }

    bool Exists(const cache_key_t& key) const
    {
        return cacheItemsMap.find(key) != cacheItemsMap.end();
    }

    size_t Size() const
    {
        return cacheItemsMap.size();
    }


    void Clear()
    {
        cacheItemsMap.clear();
        cacheItemsList.clear();
    }

    void SetNull()
    {
        maxSize = 0;
        Clear();
    }

    size_t MaxSize() const
    {
        return maxSize;
    }


    void SetSize(const size_t size)
    {
        maxSize = size;
    }

   const std::unordered_map<cache_key_t, list_iterator_t>& GetItemsMap()
    {
        return cacheItemsMap;
    };

    const std::list<key_value_pair_t>& GetItemsList()
    {
        return cacheItemsList;
    };


    CLRUCache(const CLRUCache& cache)
    {
        this->cacheItemsList = cache.cacheItemsList;
        this->cacheItemsMap = cache.cacheItemsMap;
        this->maxSize = cache.maxSize;
    }

private:
    std::list<key_value_pair_t> cacheItemsList;
    std::unordered_map<cache_key_t, list_iterator_t> cacheItemsMap;
    size_t maxSize;
};

#endif //RAVENCOIN_NEWASSET_H
