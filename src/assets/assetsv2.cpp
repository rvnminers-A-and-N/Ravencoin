// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/assetsv2.h"
#include "assets/tolls.h"
#include "assets/assetsv3.h"

#include "assets/assets.h"
#include "assets/mineable.h"
#include "base58.h"
#include "chainparams.h"
#include "crypto/sha256.h"
#include "script/standard.h"
#include "utilstrencodings.h"

#include <algorithm>
#include <limits>

namespace {

//! Bounded reader of Q and R data
class Reader
{
    const std::vector<unsigned char>& data;
    size_t pos = 0;

public:
    explicit Reader(const std::vector<unsigned char>& dataIn) : data(dataIn) {}

    bool Byte(unsigned char& out)
    {
        if (pos >= data.size())
            return false;
        out = data[pos++];
        return true;
    }

    bool Bytes(size_t n, std::string& out)
    {
        if (data.size() - pos < n)
            return false;
        out.assign(data.begin() + pos, data.begin() + pos + n);
        pos += n;
        return true;
    }

    bool Amount(CAmount& out)
    {
        std::string bytes;
        if (!Bytes(8, bytes))
            return false;
        uint64_t n = 0;
        for (int i = 7; i >= 0; i--)
            n = (n << 8) | (unsigned char)bytes[i];
        out = (CAmount)n;
        return true;
    }

    bool Name(std::string& out)
    {
        unsigned char n;
        if (!Byte(n) || n >= 253 || !Bytes(n, out))
            return false;
        for (char c : out)
            if ((unsigned char)c >= 0x80)
                return false;
        return true;
    }

    bool Hash(std::string& out)
    {
        unsigned char type, n;
        std::string value;
        if (!Byte(type) || !Byte(n) || !Bytes(n, value))
            return false;
        out = type == IPFS_SHA2_256 ? std::string(1, type) + std::string(1, n) + value : value;
        // Re-encoding catches everything that isn't one of the three fields
        return EncodeAssetHashField(out) == std::string(1, type) + std::string(1, n) + value;
    }

    //! A script as `str`: compact size below 253, then the bytes
    bool Script(std::string& out)
    {
        unsigned char n;
        return Byte(n) && n < 253 && Bytes(n, out);
    }

    bool U16(uint16_t& out)
    {
        std::string bytes;
        if (!Bytes(2, bytes))
            return false;
        out = (uint16_t)((unsigned char)bytes[0] | ((unsigned char)bytes[1] << 8));
        return true;
    }

    bool U32(uint32_t& out)
    {
        std::string bytes;
        if (!Bytes(4, bytes))
            return false;
        out = 0;
        for (int i = 3; i >= 0; i--)
            out = (out << 8) | (unsigned char)bytes[i];
        return true;
    }

    bool End() const { return pos == data.size(); }
};

void AppendName(std::vector<unsigned char>& out, const std::string& name)
{
    out.push_back((unsigned char)name.size());
    out.insert(out.end(), name.begin(), name.end());
}

void AppendAmount(std::vector<unsigned char>& out, CAmount amount)
{
    for (int i = 0; i < 8; i++)
        out.push_back((unsigned char)((uint64_t)amount >> (8 * i)));
}

void AppendHash(std::vector<unsigned char>& out, const std::string& hash)
{
    const std::string field = EncodeAssetHashField(hash);
    out.insert(out.end(), field.begin(), field.end());
}

unsigned char Flags(bool fReissuable, bool fMetadataMutable, bool fRemintable, const std::string& metadata, const std::string& permanent)
{
    return (fReissuable ? ASSET_V2_REISSUABLE : 0) | (fMetadataMutable ? ASSET_V2_METADATA_MUTABLE : 0) |
           (fRemintable ? ASSET_V2_REMINTABLE : 0) | (metadata.empty() ? 0 : ASSET_V2_HAS_METADATA) |
           (permanent.empty() ? 0 : ASSET_V2_HAS_PERMANENT);
}

//! The toll section of version 3 data (T-1, T-2): amount, holder, flags, and with assets_v3 the percentage (PT-1)
bool ReadTollSection(Reader& reader, CAmount& amount, std::string& holder, int8_t& fAmountMutable,
                     int8_t& fHolderMutable, uint16_t& nBps, int8_t& fBpsMutable, CAmount& nMin, std::string& strReject)
{
    unsigned char flags;
    strReject = "bad-asset-v2-payload";
    if (!reader.Amount(amount) || !reader.Script(holder) || !reader.Byte(flags) ||
        (flags & ~(TOLL_AMOUNT_MUTABLE | TOLL_HOLDER_MUTABLE | TOLL_PERCENTAGE | TOLL_BPS_MUTABLE | TOLL_HAS_MIN)))
        return false;
    nBps = 0;
    nMin = 0;
    if ((flags & TOLL_PERCENTAGE) && !reader.U16(nBps))
        return false;
    if ((flags & TOLL_HAS_MIN) && !reader.Amount(nMin))
        return false;
    if (!reader.End())
        return false;
    if ((flags & (TOLL_BPS_MUTABLE | TOLL_HAS_MIN)) && !(flags & TOLL_PERCENTAGE))
        return false; // malformed: bps_mutable or a minimum without a percentage (PT-1, PT-10)
    if ((flags & TOLL_PERCENTAGE) && (nBps < 1 || nBps > MAX_TOLL_BPS)) {
        strReject = "bad-asset-toll-bps";
        return false;
    }
    if ((flags & TOLL_HAS_MIN) && (nMin < 1 || nMin > MAX_TOLL_AMOUNT)) {
        strReject = "bad-asset-toll-min";
        return false;
    }
    fAmountMutable = (flags & TOLL_AMOUNT_MUTABLE) ? 1 : 0;
    fHolderMutable = (flags & TOLL_HOLDER_MUTABLE) ? 1 : 0;
    fBpsMutable = (flags & TOLL_BPS_MUTABLE) ? 1 : 0;
    strReject.clear();
    return true;
}

bool CheckTollSection(CAmount nMinAmount, CAmount amount, const std::string& holder, std::string& strReject)
{
    if (amount < nMinAmount || amount > MAX_MONEY) {
        strReject = "bad-asset-toll-amount";
        return false;
    }
    if (!IsTollHolderScript(holder)) {
        strReject = "bad-asset-toll-holder";
        return false;
    }
    return true;
}

void AppendTollSection(std::vector<unsigned char>& out, CAmount amount, const std::string& holder, bool fAmountMutable, bool fHolderMutable,
                       uint16_t nBps, bool fBpsMutable, CAmount nMin)
{
    AppendAmount(out, amount);
    out.push_back((unsigned char)holder.size());
    out.insert(out.end(), holder.begin(), holder.end());
    out.push_back((fAmountMutable ? TOLL_AMOUNT_MUTABLE : 0) | (fHolderMutable ? TOLL_HOLDER_MUTABLE : 0) |
                  (nBps ? TOLL_PERCENTAGE : 0) | (nBps && fBpsMutable ? TOLL_BPS_MUTABLE : 0) | (nBps && nMin > 0 ? TOLL_HAS_MIN : 0));
    if (nBps) {
        out.push_back((unsigned char)(nBps & 0xff));
        out.push_back((unsigned char)(nBps >> 8));
        if (nMin > 0)
            AppendAmount(out, nMin);
    }
}

void AppendU32(std::vector<unsigned char>& out, uint32_t n)
{
    for (int i = 0; i < 4; i++)
        out.push_back((unsigned char)(n >> (8 * i)));
}

//! Root, sub, unique or restricted
bool IsVersion2Name(const std::string& name, AssetType& type)
{
    return IsAssetNameValid(name, type) &&
           (type == AssetType::ROOT || type == AssetType::SUB || type == AssetType::UNIQUE || type == AssetType::RESTRICTED);
}

} // namespace

bool IsAssetHashV2(const std::string& hash)
{
    if (hash.size() == 32)
        return true;
    if (hash.size() == 34)
        return hash[0] == IPFS_SHA2_256 && hash[1] == IPFS_SHA2_256_LEN;
    return hash.size() == ASSET_HASH_CIDV1_SIZE && hash[0] == 0x01 && (hash[1] == 0x55 || hash[1] == 0x70) &&
           (hash[2] == 0x12 || hash[2] == 0x1e) && hash[3] == 0x20;
}

std::string EncodeAssetHashField(const std::string& hash)
{
    if (!IsAssetHashV2(hash))
        return "";
    if (hash.size() == 34) // type and length are already there
        return hash;
    const char type = hash.size() == 32 ? TXID_NOTIFIER : 0x01;
    return std::string(1, type) + std::string(1, (char)hash.size()) + hash;
}

std::string EncodeAssetHashText(const std::string& hash)
{
    if (!IsAssetHashV2(hash))
        return "";
    if (hash.size() != ASSET_HASH_CIDV1_SIZE)
        return EncodeAssetData(hash);
    std::string text = EncodeBase32((const unsigned char*)hash.data(), hash.size());
    text.erase(std::find(text.begin(), text.end(), '='), text.end());
    return "b" + text;
}

std::string DecodeAssetHashText(const std::string& text)
{
    std::string hash;
    if (text.size() == 64 && IsHex(text)) {
        const std::vector<unsigned char> bytes = ParseHex(text);
        hash.assign(bytes.begin(), bytes.end());
    } else if (text.size() == 46) {
        std::vector<unsigned char> bytes;
        if (!DecodeBase58(text, bytes))
            return "";
        hash.assign(bytes.begin(), bytes.end());
        if (hash.size() != 34)
            return "";
    } else if (text.size() == 59 && text[0] == 'b') { // 36 bytes are 58 base32 characters
        bool fInvalid = false;
        const std::vector<unsigned char> bytes = DecodeBase32((text.substr(1) + "======").c_str(), &fInvalid);
        if (fInvalid)
            return "";
        hash.assign(bytes.begin(), bytes.end());
        // One text per hash
        if (EncodeAssetHashText(hash) != text)
            return "";
    }
    return IsAssetHashV2(hash) ? hash : "";
}

std::vector<unsigned char> EncodeIssueV2(const CNewAsset& asset)
{
    std::vector<unsigned char> out;
    out.push_back(asset.HasTollData() ? ASSET_TOLL_VERSION : ASSET_V2_VERSION);
    out.push_back(Flags(asset.nReissuable != 0, asset.nMetadataMutable != 0, asset.nRemintable != 0, asset.GetMetadataHash(), asset.strPermanentIPFSHash) |
                  (asset.nConsumable ? ASSET_V3_CONSUMABLE : 0) | (asset.nExpiryBlocks > 0 ? ASSET_V3_HAS_EXPIRY : 0));
    AppendName(out, asset.strName);
    AppendAmount(out, asset.nAmount);
    out.push_back((unsigned char)asset.units);
    AppendHash(out, asset.GetMetadataHash());
    AppendHash(out, asset.strPermanentIPFSHash);
    if (asset.nExpiryBlocks > 0)
        AppendU32(out, (uint32_t)asset.nExpiryBlocks);
    if (asset.HasTollData())
        AppendTollSection(out, asset.nTollAmount, asset.strTollHolder, asset.nTollAmountMutable != 0, asset.nTollHolderMutable != 0,
                          asset.nTollBps, asset.nTollBpsMutable != 0, asset.nTollMin);
    return out;
}

bool DecodeIssueV2(const std::vector<unsigned char>& data, CNewAsset& asset, std::string& strReject)
{
    asset.SetNull();
    strReject = "bad-asset-v2-payload";

    Reader reader(data);
    unsigned char version, flags, units;
    // Bits 5 and 6 are assets_v3's (consumable, expiry); before it is active ContextualCheckAssetV3Form refuses them
    if (!reader.Byte(version) || (version != ASSET_V2_VERSION && version != ASSET_TOLL_VERSION) || !reader.Byte(flags) || (flags & 0x80) ||
        !reader.Name(asset.strName) || !reader.Amount(asset.nAmount) || !reader.Byte(units) || units > MAX_UNIT)
        return false;
    if ((flags & ASSET_V2_HAS_METADATA) && !reader.Hash(asset.strIPFSHash))
        return false;
    if ((flags & ASSET_V2_HAS_PERMANENT) && !reader.Hash(asset.strPermanentIPFSHash))
        return false;
    uint32_t nExpiry = 0;
    if ((flags & ASSET_V3_HAS_EXPIRY) && !reader.U32(nExpiry))
        return false;
    if (version == ASSET_TOLL_VERSION) {
        if (!ReadTollSection(reader, asset.nTollAmount, asset.strTollHolder, asset.nTollAmountMutable, asset.nTollHolderMutable,
                             asset.nTollBps, asset.nTollBpsMutable, asset.nTollMin, strReject))
            return false;
    } else if (!reader.End()) {
        return false;
    }

    asset.units = (int8_t)units;
    asset.nReissuable = (flags & ASSET_V2_REISSUABLE) ? 1 : 0;
    asset.nMetadataMutable = (flags & ASSET_V2_METADATA_MUTABLE) ? 1 : 0;
    asset.nRemintable = (flags & ASSET_V2_REMINTABLE) ? 1 : 0;
    asset.nHasIPFS = (flags & ASSET_V2_HAS_METADATA) ? 1 : 0;
    asset.nIssueVersion = ASSET_V2_VERSION;
    asset.nRecordVersion = ASSET_V2_VERSION;
    asset.nConsumable = (flags & ASSET_V3_CONSUMABLE) ? 1 : 0;

    AssetType type;
    if (!IsVersion2Name(asset.strName, type)) {
        strReject = "bad-asset-v2-name";
        return false;
    }
    // EX-1: uniques only, 1 to 2^31 - 1 blocks
    if (flags & ASSET_V3_HAS_EXPIRY) {
        if (type != AssetType::UNIQUE || nExpiry < 1 || nExpiry > 0x7fffffff) {
            strReject = "bad-asset-v3-expiry";
            return false;
        }
        asset.nExpiryBlocks = (int32_t)nExpiry;
    }
    if (asset.nAmount < 1 || asset.nAmount > MAX_MONEY || !CheckAmountWithUnits(asset.nAmount, asset.units)) {
        strReject = "bad-asset-v2-amount";
        return false;
    }
    if (type == AssetType::UNIQUE && (asset.nAmount != UNIQUE_ASSET_AMOUNT || asset.units != UNIQUE_ASSET_UNITS || asset.nReissuable || asset.nRemintable)) {
        strReject = "bad-asset-v2-unique";
        return false;
    }
    if (version == ASSET_TOLL_VERSION && !CheckTollSection(1, asset.nTollAmount, asset.strTollHolder, strReject))
        return false;

    strReject.clear();
    return true;
}

std::vector<unsigned char> EncodeUpdateV2(const CReissueAsset& update)
{
    std::vector<unsigned char> out;
    out.push_back(update.fToll ? ASSET_TOLL_VERSION : ASSET_V2_VERSION);
    out.push_back((unsigned char)update.nOperation);
    out.push_back(Flags(update.nReissuable != 0, update.nMetadataMutable != 0, update.nRemintable != 0, update.strIPFSHash, update.strPermanentIPFSHash) |
                  (update.nConsumable ? ASSET_V3_CONSUMABLE : 0));
    AppendName(out, update.strName);
    AppendAmount(out, update.nAmount);
    out.push_back((unsigned char)update.nUnits);
    AppendHash(out, update.strIPFSHash);
    AppendHash(out, update.strPermanentIPFSHash);
    if (update.fToll)
        AppendTollSection(out, update.nTollAmount, update.strTollHolder, update.nTollAmountMutable != 0, update.nTollHolderMutable != 0,
                          update.nTollBps, update.nTollBpsMutable != 0, update.nTollMin);
    return out;
}

bool DecodeUpdateV2(const std::vector<unsigned char>& data, CReissueAsset& update, std::string& strReject)
{
    update.SetNull();
    strReject = "bad-asset-v2-payload";

    Reader reader(data);
    unsigned char version, operation, flags, units;
    if (!reader.Byte(version) || (version != ASSET_V2_VERSION && version != ASSET_TOLL_VERSION) || !reader.Byte(operation) || operation < 1 || operation > 3 ||
        !reader.Byte(flags) || (flags & 0x80) || !reader.Name(update.strName) || !reader.Amount(update.nAmount) ||
        !reader.Byte(units) || (units > MAX_UNIT && units != 0xff))
        return false;
    if (flags & ASSET_V3_HAS_EXPIRY) { // EX-1: an expiry is set at issue only
        strReject = "bad-asset-v3-expiry";
        return false;
    }
    if ((flags & ASSET_V2_HAS_METADATA) && !reader.Hash(update.strIPFSHash))
        return false;
    if ((flags & ASSET_V2_HAS_PERMANENT) && !reader.Hash(update.strPermanentIPFSHash))
        return false;
    if (version == ASSET_TOLL_VERSION) {
        if (!ReadTollSection(reader, update.nTollAmount, update.strTollHolder, update.nTollAmountMutable, update.nTollHolderMutable,
                             update.nTollBps, update.nTollBpsMutable, update.nTollMin, strReject))
            return false;
    } else if (!reader.End()) {
        return false;
    }

    update.nVersion = ASSET_V2_VERSION;
    update.fToll = version == ASSET_TOLL_VERSION;
    update.nOperation = (int8_t)operation;
    update.nUnits = (int8_t)units; // ff is -1, as in the legacy reissue
    update.nReissuable = (flags & ASSET_V2_REISSUABLE) ? 1 : 0;
    update.nMetadataMutable = (flags & ASSET_V2_METADATA_MUTABLE) ? 1 : 0;
    update.nRemintable = (flags & ASSET_V2_REMINTABLE) ? 1 : 0;
    update.nConsumable = (flags & ASSET_V3_CONSUMABLE) ? 1 : 0;

    AssetType type;
    if (!IsVersion2Name(update.strName, type)) {
        strReject = "bad-asset-v2-name";
        return false;
    }
    if (update.nAmount < 0 || update.nAmount > MAX_MONEY) {
        strReject = "bad-asset-v2-amount";
        return false;
    }
    const AssetUpdateOperation op = (AssetUpdateOperation)update.nOperation;
    if ((op == AssetUpdateOperation::METADATA && (update.nAmount != 0 || update.nUnits != -1)) ||
        (op == AssetUpdateOperation::REMINT && (update.nAmount == 0 || update.nUnits != -1 ||
                                                !update.strIPFSHash.empty() || !update.strPermanentIPFSHash.empty()))) {
        strReject = "bad-asset-v2-operation";
        return false;
    }
    if (type == AssetType::UNIQUE && (op != AssetUpdateOperation::METADATA || update.nReissuable || update.nRemintable)) {
        strReject = "bad-asset-v2-unique";
        return false;
    }
    if (version == ASSET_TOLL_VERSION) {
        // T-3: tolls change with a reissue or a metadata update, never with a remint
        if (op == AssetUpdateOperation::REMINT) {
            strReject = "bad-asset-v2-operation";
            return false;
        }
        if (!CheckTollSection(0, update.nTollAmount, update.strTollHolder, strReject))
            return false;
        // PT-1: a toll that ends (amount 0) has no percentage
        if (update.nTollAmount == 0 && update.nTollBps != 0) {
            strReject = "bad-asset-toll-bps";
            return false;
        }
    }

    strReject.clear();
    return true;
}

static bool DataFromScript(const CScript& script, unsigned char letter, std::vector<unsigned char>& data)
{
    int nBaseType, nLetter;
    if (!script.IsStrictAssetEnvelope(nBaseType, nLetter) || script[nLetter] != letter)
        return false;
    data.assign(script.begin() + nLetter + 1, script.end() - 1); // without OP_DROP
    return true;
}

bool IssueV2FromScript(const CScript& script, CNewAsset& asset, std::string& strReject)
{
    std::vector<unsigned char> data;
    strReject = "bad-asset-v2-envelope";
    return DataFromScript(script, RVN_ISSUE_V2, data) && DecodeIssueV2(data, asset, strReject);
}

bool UpdateV2FromScript(const CScript& script, CReissueAsset& update, std::string& strReject)
{
    std::vector<unsigned char> data;
    strReject = "bad-asset-v2-envelope";
    return DataFromScript(script, RVN_UPDATE_V2, data) && DecodeUpdateV2(data, update, strReject);
}

bool IsStrictAssetScript(const CScript& script, std::string& strReject)
{
    strReject = "bad-asset-v2-envelope";
    int nBaseType, nLetter;
    if (!script.IsStrictAssetEnvelope(nBaseType, nLetter))
        return false;

    // The base, with the data written again after it
    size_t nBaseSize;
    script.GetAssetBase(nBaseType, nBaseSize);
    CScript again(script.begin(), script.begin() + nBaseSize);
    std::string strAddress;
    switch (script[nLetter]) {
    case RVN_ISSUE_V2: {
        CNewAsset asset;
        return IssueV2FromScript(script, asset, strReject); // re-encodes itself
    }
    case RVN_UPDATE_V2: {
        CReissueAsset update;
        return UpdateV2FromScript(script, update, strReject);
    }
    case RVN_T: {
        CAssetTransfer transfer;
        if (!TransferAssetFromScript(script, transfer, strAddress, true))
            return false;
        transfer.ConstructTransaction(again);
        if (script.IsPaddedAssetTransfer()) {
            // EvrLight's form of the same transfer: the push one byte longer, starting with ASSET_TRANSFER_PAD
            const size_t nPush = nBaseSize + 1;
            if (again.size() <= nPush || again[nPush] + 1 >= OP_PUSHDATA1)
                return false;
            again[nPush] += 1;
            again.insert(again.begin() + nPush + 1, ASSET_TRANSFER_PAD);
        }
        break;
    }
    case RVN_O: {
        std::string strOwner;
        if (!OwnerAssetFromScript(script, strOwner, strAddress, true) || strOwner.empty() || strOwner.back() != OWNER_TAG[0])
            return false;
        CNewAsset(strOwner.substr(0, strOwner.size() - 1), 0).ConstructOwnerTransaction(again);
        break;
    }
    case RVN_Q: {
        CNewAsset asset;
        if (!AssetFromScript(script, asset, strAddress, true))
            return false;
        asset.ConstructTransaction(again);
        break;
    }
    case RVN_R: {
        CReissueAsset reissue;
        if (!ReissueAssetFromScript(script, reissue, strAddress, true))
            return false;
        reissue.ConstructTransaction(again);
        break;
    }
    default:
        return false;
    }
    if (again != script)
        return false;
    strReject.clear();
    return true;
}

bool CheckAssetV2Output(const CTxOut& out, std::string& strReject)
{
    const CScript& script = out.scriptPubKey;
    strReject.clear();

    if (script.IsTypedNullAssetForm()) {
        CNullAssetTxData data;
        std::string strAddress;
        if (!AssetTypedNullDataFromScript(script, data, strAddress)) {
            strReject = "bad-txns-null-data-typed";
            return false;
        }
        return true;
    }

    if (script.IsNullAssetVerifierTxDataScript()) {
        CNullAssetTxVerifierString verifier;
        if (!AssetNullVerifierDataFromScript(script, verifier, true)) {
            strReject = "bad-txns-null-verifier-data-serialization";
            return false;
        }
        return true;
    }

    int nBaseType = TX_NONSTANDARD;
    size_t nBaseSize;
    if (script.GetAssetBase(nBaseType, nBaseSize)) {
        if ((nBaseType != TX_PUBKEYHASH || script.HasAssetV2Letter()) && !IsStrictAssetScript(script, strReject))
            return false;
    } else if (script.size() > 30 && script[25] == OP_RVN_ASSET && script[0] != OP_RETURN && SearchForRVN(script, 27) > 0) {
        strReject = "bad-txns-asset-base";
        return false;
    } else if (script.size() == 30 && script[25] == OP_RVN_ASSET && script[0] != OP_RETURN &&
               script[27] == RVN_ASSET_MARKER[0] && script[28] == RVN_ASSET_MARKER[1] && script[29] == RVN_ASSET_MARKER[2]) {
        strReject = "bad-txns-asset-base";
        return false;
    }

    int nType;
    bool fIsOwner;
    if (out.nValue != 0 && script.IsAnyAssetScript(nType, fIsOwner) && nType == TX_REISSUE_ASSET) {
        strReject = "bad-txns-asset-reissued-amount-isn't-zero";
        return false;
    }
    return true;
}

bool OutputNeedsAssetsV2(const CTxOut& out)
{
    const CScript& script = out.scriptPubKey;
    int nBaseType;
    size_t nBaseSize;
    if (script.GetAssetBase(nBaseType, nBaseSize) && (nBaseType != TX_PUBKEYHASH || script.HasAssetV2Letter()))
        return true;
    return script.IsPayToAssetAuthHash() || script.IsTypedNullAssetForm();
}

bool TransactionNeedsAssetsV2(const CTransaction& tx)
{
    for (const CTxOut& out : tx.vout)
        if (OutputNeedsAssetsV2(out) || IsMineableRegistrationAttempt(out.scriptPubKey))
            return true;
    return false;
}

bool IsUnspendableAssetV2(const CScript& script)
{
    std::string strName;
    CAmount nAmount;
    return script.IsAssetV2Script() && GetAssetInfoFromScript(script, strName, nAmount, true) && nAmount == 0;
}

std::string AssetUpdateOwnerToken(const std::string& name)
{
    AssetType type = AssetType::INVALID;
    IsAssetNameValid(name, type);
    if (type == AssetType::RESTRICTED)
        return RestrictedNameToOwnerName(name);
    if (type == AssetType::UNIQUE)
        return GetParentName(name) + OWNER_TAG;
    return name + OWNER_TAG;
}

CAmount AssetUpdateBurnAmount(int8_t nOperation)
{
    switch ((AssetUpdateOperation)nOperation) {
    case AssetUpdateOperation::METADATA: return GetParams().UpdateMetadataBurnAmount();
    case AssetUpdateOperation::REMINT: return GetParams().RemintAssetBurnAmount();
    case AssetUpdateOperation::REISSUE: break;
    }
    return GetParams().ReissueAssetBurnAmount();
}

bool ApplyAssetUpdate(const CNewAsset& record, const CReissueAsset& update, CNewAsset& result, std::string& strReject)
{
    const AssetUpdateOperation op = (AssetUpdateOperation)update.nOperation;
    const bool fReissuable = record.IsReissuable();
    const bool fMetadataMutable = record.IsMetadataMutable();
    const bool fRemintable = record.IsRemintable();
    const std::string metadata = record.GetMetadataHash();

    const auto Reject = [&strReject](const char* reason) {
        strReject = reason;
        return false;
    };

    // M-1: flags only go from 1 to 0
    if ((update.nReissuable && !fReissuable) || (update.nMetadataMutable && !fMetadataMutable) || (update.nRemintable && !fRemintable))
        return Reject("bad-asset-v2-flag");
    // M-3: an asset with a legacy issue never has mutable metadata with a fixed supply
    if (record.nIssueVersion == 1 && update.nMetadataMutable && !update.nReissuable)
        return Reject("bad-asset-v2-flag");

    // T-3: the toll terms
    if (update.fToll) {
        if (!record.HasActiveToll())
            return Reject("bad-asset-toll-none");
        if ((update.nTollAmountMutable && !record.nTollAmountMutable) || (update.nTollHolderMutable && !record.nTollHolderMutable))
            return Reject("bad-asset-v2-flag");
        if (update.nTollAmount > record.nTollAmount)
            return Reject("bad-asset-toll-raise");
        if (update.nTollAmount != record.nTollAmount && !record.nTollAmountMutable)
            return Reject("bad-asset-toll-amount-immutable");
        if (update.strTollHolder != record.strTollHolder && !record.nTollHolderMutable)
            return Reject("bad-asset-toll-holder-immutable");
        // PT-3, steps 6 to 8: the percentage only goes down, and only if it may change
        if (update.nTollBpsMutable && !record.nTollBpsMutable)
            return Reject("bad-asset-v2-flag");
        if (update.nTollBps > record.nTollBps)
            return Reject("bad-asset-toll-raise");
        if (update.nTollBps != record.nTollBps && !record.nTollBpsMutable)
            return Reject("bad-asset-toll-bps-immutable");
        // PT-11: the minimum follows the percentage: it only goes down, and only if bps_mutable
        if (update.nTollMin > record.nTollMin)
            return Reject("bad-asset-toll-raise");
        if (update.nTollMin != record.nTollMin && !record.nTollBpsMutable)
            return Reject("bad-asset-toll-bps-immutable");
    }
    // CS-2: consumable goes from 1 to 0 only
    if (update.nConsumable && !record.nConsumable)
        return Reject("bad-asset-v2-flag");

    result = record;
    result.nRecordVersion = 2;
    if (update.fToll) {
        result.nTollAmount = update.nTollAmount;
        result.strTollHolder = update.strTollHolder;
        result.nTollAmountMutable = update.nTollAmountMutable ? 1 : 0;
        result.nTollHolderMutable = update.nTollHolderMutable ? 1 : 0;
        result.nTollBps = update.nTollBps;
        result.nTollBpsMutable = update.nTollBps && update.nTollBpsMutable ? 1 : 0;
        result.nTollMin = update.nTollBps ? update.nTollMin : 0;
    }
    result.nConsumable = update.nConsumable ? 1 : 0;
    result.nReissuable = update.nReissuable ? 1 : 0;
    result.nMetadataMutable = update.nMetadataMutable ? 1 : 0;
    result.nRemintable = update.nRemintable ? 1 : 0;

    // M-4
    if (!update.strIPFSHash.empty()) {
        if (!fMetadataMutable)
            return Reject("bad-asset-v2-metadata-immutable");
        result.nHasIPFS = 1;
        result.strIPFSHash = update.strIPFSHash;
    }

    // M-5
    if (!update.strPermanentIPFSHash.empty()) {
        if (!record.strPermanentIPFSHash.empty())
            return Reject("bad-asset-v2-permanent");
        if (record.nIssueVersion == 1 && !fMetadataMutable && update.strPermanentIPFSHash != metadata)
            return Reject("bad-asset-v2-permanent");
        result.strPermanentIPFSHash = update.strPermanentIPFSHash;
    }

    // Every unit that ever existed must fit the burn counter: it is at most burned_total + circulating, which only
    // issuance and remint raise. (With the 21 billion maximum this takes four complete burn and remint cycles.)
    const CAmount nCirculating = std::max<CAmount>(0, record.nAmount - record.nCurrentlyBurned);
    const bool fCountersFit = update.nAmount <= std::numeric_limits<CAmount>::max() - nCirculating - record.nBurnedTotal;

    switch (op) {
    case AssetUpdateOperation::REISSUE:
        // M-7
        if (!fReissuable)
            return Reject("bad-asset-v2-not-reissuable");
        if (update.nUnits != -1) {
            if (update.nUnits < record.units)
                return Reject("bad-asset-v2-operation");
            result.units = update.nUnits;
        }
        if (update.nAmount > MAX_MONEY - record.nAmount || !fCountersFit || !CheckAmountWithUnits(update.nAmount, result.units))
            return Reject("bad-asset-v2-amount");
        result.nAmount += update.nAmount;
        break;

    case AssetUpdateOperation::METADATA:
        // M-6
        if (result.nReissuable == (fReissuable ? 1 : 0) && result.nMetadataMutable == (fMetadataMutable ? 1 : 0) &&
            result.nRemintable == (fRemintable ? 1 : 0) && result.GetMetadataHash() == metadata &&
            result.strPermanentIPFSHash == record.strPermanentIPFSHash && result.nTollAmount == record.nTollAmount &&
            result.strTollHolder == record.strTollHolder && result.nTollAmountMutable == record.nTollAmountMutable &&
            result.nTollHolderMutable == record.nTollHolderMutable && result.nTollBps == record.nTollBps &&
            result.nTollBpsMutable == record.nTollBpsMutable && result.nTollMin == record.nTollMin && result.nConsumable == record.nConsumable)
            return Reject("bad-asset-v2-no-change");
        break;

    case AssetUpdateOperation::REMINT:
        // R-2
        if (!fRemintable)
            return Reject("bad-asset-v2-not-remintable");
        if (result.nReissuable != (fReissuable ? 1 : 0) || result.nMetadataMutable != (fMetadataMutable ? 1 : 0))
            return Reject("bad-asset-v2-operation");
        if (update.nAmount > record.nCurrentlyBurned || !fCountersFit)
            return Reject("bad-asset-v2-remint-amount");
        if (!CheckAmountWithUnits(update.nAmount, record.units))
            return Reject("bad-asset-v2-amount");
        result.nCurrentlyBurned -= update.nAmount;
        break;

    default:
        return Reject("bad-asset-v2-payload");
    }

    strReject.clear();
    return true;
}

void ApplyAssetBurn(CNewAsset& record, CAmount amount)
{
    // ApplyAssetUpdate keeps the sum in range; the limit is for units that a defect created
    const CAmount nAdd = std::min(amount, std::numeric_limits<CAmount>::max() - record.nBurnedTotal);
    record.nBurnedTotal += nAdd;
    record.nCurrentlyBurned += nAdd;
}

bool AssetBurnFromOutput(const CTxOut& out, std::string& name, CAmount& amount)
{
    static const size_t BASE_SIZE = 25;
    if (out.scriptPubKey.size() <= BASE_SIZE || !IsScriptTransferAsset(out.scriptPubKey))
        return false;
    const CScript burnMint = GetScriptForDestination(DecodeDestination(GetParams().BurnMintAddress()));
    if (burnMint.size() != BASE_SIZE || !std::equal(burnMint.begin(), burnMint.end(), out.scriptPubKey.begin()))
        return false;

    CAssetTransfer transfer;
    std::string address;
    if (!TransferAssetFromScript(out.scriptPubKey, transfer, address) || transfer.nAmount <= 0)
        return false;
    AssetType type;
    if (!IsAssetNameValid(transfer.strName, type) ||
        (type != AssetType::ROOT && type != AssetType::SUB && type != AssetType::RESTRICTED))
        return false;
    name = transfer.strName;
    amount = transfer.nAmount;
    return true;
}

bool ContextualCheckAssetUpdate(CAssetsCache* assetCache, const CReissueAsset& update, const CTransaction& tx, std::string& strReject)
{
    CNewAsset record, result;
    if (!assetCache->GetAssetMetaDataIfExists(update.strName, record)) {
        strReject = "bad-asset-v2-not-found";
        return false;
    }
    if (!ApplyAssetUpdate(record, update, result, strReject))
        return false;

    if (!IsAssetNameAnRestricted(update.strName))
        return true;

    CNullAssetTxVerifierString verifier;
    bool fNotFound = false;
    if (!tx.GetVerifierStringFromTx(verifier, strReject, fNotFound, true)) {
        if (!fNotFound)
            return false;
    } else if (update.nOperation != (int8_t)AssetUpdateOperation::REISSUE) {
        // A new verifier costs what a reissue costs
        strReject = "bad-asset-v2-operation";
        return false;
    }

    if (update.nAmount > 0) {
        if (update.nOperation == (int8_t)AssetUpdateOperation::REMINT && assetCache->CheckForGlobalRestriction(update.strName, true)) {
            strReject = "bad-txns-transfer-restricted-asset-that-is-globally-restricted";
            return false;
        }
        if (fNotFound && !assetCache->GetAssetVerifierStringIfExists(update.strName, verifier)) {
            strReject = "bad-asset-v2-verifier-not-found";
            return false;
        }
        CTxDestination dest;
        if (!ExtractDestination(tx.vout.back().scriptPubKey, dest) ||
            !ContextualCheckVerifierString(assetCache, verifier.verifier_string, EncodeDestination(dest), strReject))
            return false;
    }
    strReject.clear();
    return true;
}

static std::string DigestHash(const std::string& hash)
{
    return HexStr(EncodeAssetHashField(hash));
}

std::string AssetDigestLine(const CNewAsset& asset)
{
    // Tolls add a part only to assets that have toll data, so that digests without tolls don't change
    std::string line = AssetDigestLineV2(asset);
    if (asset.HasTollData())
        line += strprintf("|T|%d|%s|%d|%d", asset.nTollAmount, HexStr(asset.strTollHolder),
                          (int)asset.nTollAmountMutable, (int)asset.nTollHolderMutable);
    // assets_v3 (DB-4): the same for its fields
    if (asset.HasV3Data())
        line += strprintf("|V3|%d|%d|%d|%d|%d|%d|%d", (int)asset.nConsumable, asset.nConsumedTotal, asset.nExpiryHeight,
                          (int)asset.nTollBps, (int)asset.nTollBpsMutable, asset.nTollMin, asset.nGenerationHeight);
    return line;
}

std::string AssetDigestLineV2(const CNewAsset& asset)
{
    return strprintf("A|%s|%d|%d|%d|%d|%d|%d|%d|%s|%s|%d|%d", asset.strName, asset.nAmount, (int)asset.units, asset.IsReissuable() ? 1 : 0,
                     (int)asset.nIssueVersion, (int)asset.nRecordVersion, asset.IsMetadataMutable() ? 1 : 0, asset.IsRemintable() ? 1 : 0,
                     DigestHash(asset.GetMetadataHash()), DigestHash(asset.strPermanentIPFSHash), asset.nBurnedTotal, asset.nCurrentlyBurned);
}

std::string AssetStateDigest(std::vector<std::string> lines)
{
    std::sort(lines.begin(), lines.end());
    CSHA256 sha;
    for (const std::string& line : lines)
        sha.Write((const unsigned char*)line.data(), line.size()).Write((const unsigned char*)"\n", 1);
    unsigned char hash[CSHA256::OUTPUT_SIZE];
    sha.Finalize(hash);
    return HexStr(hash, hash + sizeof(hash));
}
