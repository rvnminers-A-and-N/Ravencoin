// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Vault assets (^NAME), deployment vault_assets. See docs/proposals/vault-assets.md.

#include <assets/vault.h>

#include <arith_uint256.h>
#include <assets/assetdb.h>
#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <core_io.h>
#include <crypto/common.h>
#include <crypto/sha256.h>
#include <hash.h>
#include <primitives/block.h>
#include <script/standard.h>
#include <streams.h>
#include <undo.h>
#include <univalue.h>
#include <util.h>
#include <utilmoneystr.h>
#include <utilstrencodings.h>
#include <validation.h>

#include <algorithm>

CVaultRegistry vaultRegistry;


//! Asset DB keys: vault records, holder entries, per-block undo, the last block applied
static const char VAULT_FLAG = 'K';
static const char VAULT_HOLDER_FLAG = 'L';
static const char VAULT_UNDO_FLAG = 'k';
static const char VAULT_BEST_BLOCK_FLAG = 'l';

//! Asset voting payloads (doc/asset-voting.md of feat/asset-voting): magic "AV", version 1
static const unsigned char AV_MAGIC[2] = {0x41, 0x56};

/* ---------------------------------------------------------------------------------------------------------------- */
/* Names                                                                                                              */

bool IsVaultName(const std::string& strName)
{
    AssetType type;
    return strName.size() > 1 && strName[0] == '^' && IsAssetNameValid(strName, type) && type == AssetType::VAULT;
}

std::string VaultBaseName(const std::string& strName)
{
    return strName.size() > 1 && strName[0] == '^' ? strName.substr(1) : std::string();
}

std::string VaultOwnerToken(const std::string& strName)
{
    const std::string base = VaultBaseName(strName);
    return base.empty() ? std::string() : base + OWNER_TAG;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Bytes                                                                                                              */

namespace {
void PutU8(std::vector<unsigned char>& v, uint8_t x) { v.push_back(x); }
void PutU16(std::vector<unsigned char>& v, uint16_t x) { v.push_back(x & 0xff); v.push_back(x >> 8); }
void PutU32(std::vector<unsigned char>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 0xff); }
void PutI64(std::vector<unsigned char>& v, int64_t x) { uint64_t u = (uint64_t)x; for (int i = 0; i < 8; i++) v.push_back((u >> (8 * i)) & 0xff); }
void PutStr(std::vector<unsigned char>& v, const std::string& s) { v.push_back((unsigned char)s.size()); v.insert(v.end(), s.begin(), s.end()); }

struct Reader {
    const unsigned char* p;
    const unsigned char* end;
    bool ok = true;
    bool Need(size_t n) { if (!ok || (size_t)(end - p) < n) ok = false; return ok; }
    uint8_t U8() { if (!Need(1)) return 0; return *p++; }
    uint16_t U16() { if (!Need(2)) return 0; uint16_t x = p[0] | (p[1] << 8); p += 2; return x; }
    uint32_t U32() { if (!Need(4)) return 0; uint32_t x = ReadLE32(p); p += 4; return x; }
    int64_t I64() { if (!Need(8)) return 0; int64_t x = (int64_t)ReadLE64(p); p += 8; return x; }
    std::string Str() { uint8_t n = U8(); if (!Need(n)) return std::string(); std::string s((const char*)p, n); p += n; return s; }
    uint256 Hash() { uint256 h; if (!Need(32)) return h; memcpy(h.begin(), p, 32); p += 32; return h; }
};

//! A hash field (H-1 of the assets_v2 text) into the form CNewAsset keeps; false if malformed
bool ReadHashField(Reader& r, std::string& hash)
{
    const unsigned char* start = r.p;
    uint8_t type = r.U8();
    uint8_t len = r.U8();
    if (!r.Need(len))
        return false;
    std::string value((const char*)r.p, len);
    r.p += len;
    if (type == 0x12 && len == 32)
        hash = std::string("\x12\x20", 2) + value;
    else if (type == 0x54 && len == 32)
        hash = value;
    else if (type == 0x01 && len == ASSET_HASH_CIDV1_SIZE)
        hash = value;
    else
        return false;
    const std::string field = EncodeAssetHashField(hash);
    return !field.empty() && field.size() == (size_t)(r.p - start) && std::equal(field.begin(), field.end(), (const char*)start);
}

//! A K, S or A base script, exactly
bool IsVaultBaseScript(const CScript& s)
{
    return s.IsPayToPublicKeyHash() || s.IsPayToScriptHash() || s.IsPayToAssetAuthHash();
}

bool BadPayload(std::string& strReject, const std::string& why)
{
    (void)why; // kept in the source as a note of which check failed
    strReject = "bad-vault-payload";
    return false;
}

//! The push opcode is the shortest for the data (as BIP62 rule 3)
bool IsMinimalPush(const std::vector<unsigned char>& data, opcodetype op)
{
    if (data.size() == 0) return op == OP_0;
    if (data.size() == 1 && data[0] >= 1 && data[0] <= 16) return op == OP_1 + (data[0] - 1);
    if (data.size() == 1 && data[0] == 0x81) return op == OP_1NEGATE;
    if (data.size() <= 75) return op == data.size();
    if (data.size() <= 255) return op == OP_PUSHDATA1;
    if (data.size() <= 65535) return op == OP_PUSHDATA2;
    return true;
}
} // namespace

bool CVaultTerms::IsValid(std::string& strError) const
{
    strError = "bad-vault-payload";
    if (nPeriod < VAULT_MIN_PERIOD || nPeriod > VAULT_MAX_PERIOD)
        return false;
    if (nRate > VAULT_MAX_RATE || nRate < -VAULT_MAX_RATE)
        return false;
    if (nFixed > MAX_MONEY || nFixed < -MAX_MONEY)
        return false;
    if ((nRate > 0 && nFixed < 0) || (nRate < 0 && nFixed > 0))
        return false;
    if (IsZero() ? !interestScript.empty() : !IsVaultBaseScript(interestScript))
        return false;
    strError.clear();
    return true;
}

static void EncodeTerms(std::vector<unsigned char>& v, const CVaultTerms& t)
{
    PutU32(v, t.nPeriod);
    PutU32(v, (uint32_t)t.nRate);
    PutI64(v, t.nFixed);
    PutStr(v, std::string(t.interestScript.begin(), t.interestScript.end()));
}

static void DecodeTerms(Reader& r, CVaultTerms& t)
{
    t.nPeriod = r.U32();
    t.nRate = (int32_t)r.U32();
    t.nFixed = r.I64();
    std::string s = r.Str();
    t.interestScript = CScript((const unsigned char*)s.data(), (const unsigned char*)s.data() + s.size());
}

void CVaultAction::Encode(std::vector<unsigned char>& out) const
{
    PutU8(out, nType);
    if (nType == VAULT_ACTION_TERMS)
        EncodeTerms(out, terms);
    else
        PutI64(out, nAmount);
}

bool CVaultAction::Decode(const unsigned char*& p, const unsigned char* end)
{
    Reader r{p, end};
    nType = r.U8();
    if (nType == VAULT_ACTION_TERMS) {
        DecodeTerms(r, terms);
        std::string strError;
        if (r.ok && !terms.IsValid(strError))
            return false;
    } else if (nType == VAULT_ACTION_UNMELT || nType == VAULT_ACTION_ZERO_REMINT || nType == VAULT_ACTION_WITHDRAW) {
        nAmount = r.I64();
        if (r.ok && (nAmount < 1 || nAmount > MAX_MONEY))
            return false;
    } else {
        return false;
    }
    if (!r.ok)
        return false;
    p = r.p;
    return true;
}

std::string CVaultAction::TypeName() const
{
    switch (nType) {
    case VAULT_ACTION_UNMELT: return "unmelt";
    case VAULT_ACTION_ZERO_REMINT: return "zero_remint";
    case VAULT_ACTION_TERMS: return "terms";
    case VAULT_ACTION_WITHDRAW: return "withdraw";
    default: return "unknown";
    }
}

std::vector<unsigned char> CVaultPayload::Encode() const
{
    std::vector<unsigned char> v(VAULT_MAGIC, VAULT_MAGIC + 3);
    PutU8(v, VAULT_PAYLOAD_VERSION);
    PutU8(v, nOp);
    PutStr(v, strName);
    switch (nOp) {
    case VAULT_OP_MINT:
        PutU8(v, nFlags);
        PutU8(v, nUnits);
        PutI64(v, nAmount);
        PutI64(v, nFund);
        PutI64(v, nReserve);
        EncodeTerms(v, terms);
        PutU16(v, nQuorumMin);
        PutU16(v, nThresholdMin);
        if (nFlags & VAULT_FLAG_HAS_METADATA) {
            std::string f = EncodeAssetHashField(strMetadataHash);
            v.insert(v.end(), f.begin(), f.end());
        }
        break;
    case VAULT_OP_TOPUP:
    case VAULT_OP_RESERVE:
        PutI64(v, nDeposit);
        break;
    case VAULT_OP_MELT:
        PutI64(v, nAmount);
        PutI64(v, nPayout);
        break;
    case VAULT_OP_UNMELT:
        PutI64(v, nAmount);
        PutI64(v, nDeposit);
        break;
    case VAULT_OP_REMINT:
        PutI64(v, nAmount);
        PutI64(v, nDeposit);
        PutU8(v, nFlags);
        PutU8(v, nUnits);
        if (nFlags & VAULT_FLAG_HAS_METADATA) {
            std::string f = EncodeAssetHashField(strMetadataHash);
            v.insert(v.end(), f.begin(), f.end());
        }
        break;
    case VAULT_OP_WITHDRAW:
        PutI64(v, nAmount);
        break;
    case VAULT_OP_EXECUTE:
        v.insert(v.end(), proposal.begin(), proposal.end());
        action.Encode(v);
        PutI64(v, nDeposit);
        break;
    }
    return v;
}

static bool AmountInRange(CAmount a) { return a >= 0 && a <= MAX_MONEY; }

bool CVaultPayload::Decode(const std::vector<unsigned char>& data, std::string& strReject)
{
    *this = CVaultPayload();
    Reader r{data.data(), data.data() + data.size()};
    if (data.size() < 5 || !std::equal(VAULT_MAGIC, VAULT_MAGIC + 3, data.begin()))
        return BadPayload(strReject, "magic");
    r.p += 3;
    if (r.U8() != VAULT_PAYLOAD_VERSION)
        return BadPayload(strReject, "version");
    nOp = r.U8();
    strName = r.Str();
    if (!r.ok || !IsVaultName(strName))
        return BadPayload(strReject, "name");

    switch (nOp) {
    case VAULT_OP_MINT: {
        nFlags = r.U8();
        nUnits = r.U8();
        nAmount = r.I64();
        nFund = r.I64();
        nReserve = r.I64();
        DecodeTerms(r, terms);
        nQuorumMin = r.U16();
        nThresholdMin = r.U16();
        if (!r.ok)
            return BadPayload(strReject, "short mint");
        if (nFlags & ~(VAULT_STORED_FLAGS | VAULT_FLAG_HAS_METADATA))
            return BadPayload(strReject, "flags");
        if (nFlags & VAULT_FLAG_HAS_METADATA) {
            if (!ReadHashField(r, strMetadataHash))
                return BadPayload(strReject, "hash");
        }
        if (nUnits > MAX_UNIT || !AmountInRange(nAmount) || !AmountInRange(nFund) || !AmountInRange(nReserve))
            return BadPayload(strReject, "bounds");
        std::string strError;
        if (!terms.IsValid(strError))
            return BadPayload(strReject, "terms");
        if (nQuorumMin < 1 || nQuorumMin > VAULT_MAX_BP || nThresholdMin < VAULT_MIN_THRESHOLD || nThresholdMin > VAULT_MAX_BP)
            return BadPayload(strReject, "vote minima");
        break;
    }
    case VAULT_OP_TOPUP:
    case VAULT_OP_RESERVE:
        nDeposit = r.I64();
        if (r.ok && !AmountInRange(nDeposit))
            return BadPayload(strReject, "bounds");
        break;
    case VAULT_OP_MELT:
        nAmount = r.I64();
        nPayout = r.I64();
        if (r.ok && (!AmountInRange(nAmount) || !AmountInRange(nPayout)))
            return BadPayload(strReject, "bounds");
        break;
    case VAULT_OP_UNMELT:
        nAmount = r.I64();
        nDeposit = r.I64();
        if (r.ok && (!AmountInRange(nAmount) || !AmountInRange(nDeposit)))
            return BadPayload(strReject, "bounds");
        break;
    case VAULT_OP_REMINT:
        nAmount = r.I64();
        nDeposit = r.I64();
        nFlags = r.U8();
        nUnits = r.U8();
        if (!r.ok)
            return BadPayload(strReject, "short remint");
        if (nFlags & ~(VAULT_STORED_FLAGS | VAULT_FLAG_HAS_METADATA))
            return BadPayload(strReject, "flags");
        if (nFlags & VAULT_FLAG_HAS_METADATA) {
            if (!ReadHashField(r, strMetadataHash))
                return BadPayload(strReject, "hash");
        }
        if (!AmountInRange(nAmount) || !AmountInRange(nDeposit) || (nUnits > MAX_UNIT && nUnits != 0xff))
            return BadPayload(strReject, "bounds");
        break;
    case VAULT_OP_WITHDRAW:
        nAmount = r.I64();
        if (r.ok && !AmountInRange(nAmount))
            return BadPayload(strReject, "bounds");
        break;
    case VAULT_OP_EXECUTE: {
        proposal = r.Hash();
        if (!r.ok)
            return BadPayload(strReject, "short execute");
        const unsigned char* p = r.p;
        if (!action.Decode(p, r.end))
            return BadPayload(strReject, "action");
        r.p = p;
        nDeposit = r.I64();
        if (r.ok && !AmountInRange(nDeposit))
            return BadPayload(strReject, "bounds");
        break;
    }
    default:
        return BadPayload(strReject, "operation");
    }
    if (!r.ok)
        return BadPayload(strReject, "short");
    if (r.p != r.end)
        return BadPayload(strReject, "trailing bytes");
    if (Encode() != data)
        return BadPayload(strReject, "not the one encoding");
    strReject.clear();
    return true;
}

CScript CVaultPayload::GetScript() const
{
    return CScript() << OP_RETURN << Encode();
}

CAmount CVaultPayload::Deposit() const
{
    switch (nOp) {
    case VAULT_OP_MINT: return nFund + nReserve;
    case VAULT_OP_TOPUP:
    case VAULT_OP_UNMELT:
    case VAULT_OP_REMINT:
    case VAULT_OP_RESERVE:
    case VAULT_OP_EXECUTE: return nDeposit;
    default: return 0;
    }
}

CAmount CVaultPayload::Release() const
{
    if (nOp == VAULT_OP_MELT)
        return nPayout;
    if (nOp == VAULT_OP_WITHDRAW)
        return nAmount;
    if (nOp == VAULT_OP_EXECUTE && action.nType == VAULT_ACTION_WITHDRAW)
        return action.nAmount;
    return 0;
}

CAmount CVaultPayload::Created() const
{
    switch (nOp) {
    case VAULT_OP_MINT:
    case VAULT_OP_UNMELT:
    case VAULT_OP_REMINT: return nAmount;
    case VAULT_OP_EXECUTE:
        return action.nType == VAULT_ACTION_UNMELT || action.nType == VAULT_ACTION_ZERO_REMINT ? action.nAmount : 0;
    default: return 0;
    }
}

CAmount CVaultPayload::Melted() const
{
    return nOp == VAULT_OP_MELT ? nAmount : 0;
}

bool CVaultPayload::NeedsOwner() const
{
    return nOp == VAULT_OP_MINT || nOp == VAULT_OP_UNMELT || nOp == VAULT_OP_REMINT || nOp == VAULT_OP_WITHDRAW || nOp == VAULT_OP_EXECUTE;
}

std::string CVaultPayload::OpName() const
{
    switch (nOp) {
    case VAULT_OP_MINT: return "mint";
    case VAULT_OP_TOPUP: return "topup";
    case VAULT_OP_MELT: return "melt";
    case VAULT_OP_UNMELT: return "unmelt";
    case VAULT_OP_REMINT: return "remint";
    case VAULT_OP_RESERVE: return "reserve";
    case VAULT_OP_WITHDRAW: return "withdraw";
    case VAULT_OP_EXECUTE: return "execute";
    default: return "unknown";
    }
}

//! The data of a script that is OP_RETURN and one push; false otherwise. fMinimal: the push is minimal
static bool SingleReturnPush(const CScript& script, std::vector<unsigned char>& data, bool& fMinimal)
{
    if (script.size() < 2 || script[0] != OP_RETURN)
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype op;
    if (!script.GetOp(pc, op, data) || op > OP_PUSHDATA4 || pc != script.end())
        return false;
    fMinimal = IsMinimalPush(data, op);
    return true;
}

bool IsVaultPayloadScript(const CScript& script)
{
    // The magic right after OP_RETURN and a push opcode (direct or OP_PUSHDATA1/2/4); decided by the bytes, not by
    // whether the push is well formed
    if (script.size() < 5 || script[0] != OP_RETURN)
        return false;
    size_t nOff = 2;
    if (script[1] == OP_PUSHDATA1) nOff = 3;
    else if (script[1] == OP_PUSHDATA2) nOff = 4;
    else if (script[1] == OP_PUSHDATA4) nOff = 6;
    else if (script[1] > 75) return false;
    return script.size() >= nOff + 3 && std::equal(VAULT_MAGIC, VAULT_MAGIC + 3, script.begin() + nOff);
}

bool VaultPayloadFromScript(const CScript& script, CVaultPayload& payload, std::string& strReject)
{
    std::vector<unsigned char> data;
    bool fMinimal = false;
    if (!IsVaultPayloadScript(script) || !SingleReturnPush(script, data, fMinimal) || !fMinimal || data.size() > VAULT_MAX_PAYLOAD) {
        strReject = "bad-vault-payload";
        return false;
    }
    return payload.Decode(data, strReject);
}

int FindVaultPayload(const CTransaction& tx, CVaultPayload& payload, std::string& strReject)
{
    int nFound = -1;
    for (size_t i = 0; i < tx.vout.size(); i++) {
        if (!IsVaultPayloadScript(tx.vout[i].scriptPubKey))
            continue;
        if (nFound >= 0) {
            strReject = "bad-vault-multiple";
            return -2;
        }
        if (!VaultPayloadFromScript(tx.vout[i].scriptPubKey, payload, strReject))
            return -2;
        nFound = i;
    }
    return nFound;
}

CAmount VaultClaimedRelease(const CTransaction& tx)
{
    if (tx.IsCoinBase())
        return 0;
    CVaultPayload payload;
    std::string strReject;
    return FindVaultPayload(tx, payload, strReject) >= 0 ? payload.Release() : 0;
}

static bool OutputHasVaultName(const CTxOut& out)
{
    std::string strName;
    CAmount nAmount;
    return out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(out.scriptPubKey, strName, nAmount, true) && !strName.empty() && strName[0] == '^';
}

static bool IsAVPayloadScript(const CScript& script)
{
    return script.size() >= 4 && script[0] == OP_RETURN && script[1] <= 80 && script[2] == AV_MAGIC[0] && script[3] == AV_MAGIC[1];
}

bool IsVaultRelevantTx(const CTransaction& tx)
{
    for (const CTxOut& out : tx.vout) {
        if (IsVaultPayloadScript(out.scriptPubKey) || OutputHasVaultName(out))
            return true;
        if (out.scriptPubKey.size() >= 4 && out.scriptPubKey[0] == OP_RETURN && (IsAVPayloadScript(out.scriptPubKey) ||
            (out.scriptPubKey[1] == OP_PUSHDATA1 && out.scriptPubKey.size() >= 5 && out.scriptPubKey[3] == AV_MAGIC[0] && out.scriptPubKey[4] == AV_MAGIC[1])))
            return true;
    }
    return false;
}

bool IsVaultRelevantTx(const CTransaction& tx, const std::vector<Coin>& vSpent)
{
    if (IsVaultRelevantTx(tx))
        return true;
    for (const Coin& coin : vSpent) {
        std::string strName;
        CAmount nAmount;
        if (!coin.IsSpent() && coin.out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, true) &&
            !strName.empty() && strName[0] == '^')
            return true;
    }
    return false;
}

bool TxHasVaultForm(const CTransaction& tx)
{
    for (const CTxOut& out : tx.vout)
        if (IsVaultPayloadScript(out.scriptPubKey) || OutputHasVaultName(out))
            return true;
    return false;
}

uint256 VaultActionHash(const std::string& strName, const CVaultAction& action)
{
    std::vector<unsigned char> v(VAULT_MAGIC, VAULT_MAGIC + 3);
    PutU8(v, VAULT_PAYLOAD_VERSION);
    PutU8(v, VAULT_OP_EXECUTE);
    PutStr(v, strName);
    action.Encode(v);
    uint256 h;
    CSHA256().Write(v.data(), v.size()).Finalize(h.begin());
    return h;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Arithmetic (section 6)                                                                                             */

CAmount VaultMulDiv(CAmount a, CAmount b, CAmount c, bool fRoundUp)
{
    if (a < 0 || b < 0 || c <= 0)
        return -1;
    arith_uint256 r = arith_uint256((uint64_t)a) * arith_uint256((uint64_t)b);
    if (fRoundUp)
        r += arith_uint256((uint64_t)c - 1);
    r /= arith_uint256((uint64_t)c);
    if (r > arith_uint256((uint64_t)std::numeric_limits<int64_t>::max()))
        return -1;
    return (CAmount)r.GetLow64();
}

CAmount CVaultState::FaceDown(CAmount u) const
{
    const CAmount C = Circulating();
    if (u <= 0 || C <= 0)
        return 0;
    if (u >= C)
        return nFund;
    return VaultMulDiv(u, nFund, C, false);
}

CAmount CVaultState::FaceUp(CAmount u) const
{
    const CAmount C = Circulating();
    if (u <= 0 || C <= 0)
        return 0;
    return VaultMulDiv(u, nFund, C, true);
}

int64_t CVaultState::Due(int nHeight) const
{
    if (terms.nPeriod == 0 || nHeight <= nStart)
        return 0;
    return (int64_t)(nHeight - nStart) / terms.nPeriod;
}

CAmount CVaultState::NextChange() const
{
    if (Circulating() <= 0)
        return 0;
    if (terms.IsPositive()) {
        const CAmount want = VaultMulDiv(nFund, terms.nRate, VAULT_RATE_SCALE, false) + terms.nFixed;
        return std::min(want, nReserve);
    }
    if (terms.IsNegative()) {
        const CAmount want = VaultMulDiv(nFund, -(int64_t)terms.nRate, VAULT_RATE_SCALE, false) - terms.nFixed;
        return -std::min(want, nFund);
    }
    return 0;
}

bool CVaultState::Step()
{
    const CAmount nChange = NextChange();
    if (nChange == 0)
        return false;
    nFund += nChange;
    nReserve -= nChange;
    return true;
}

int64_t CVaultState::Settle(int nHeight)
{
    const int64_t nDue = Due(nHeight);
    int64_t nMoved = 0;
    while (nSettled < nDue) {
        if (!Step()) {
            nSettled = nDue; // a fixed point (VI-2)
            break;
        }
        nSettled++;
        nMoved++;
    }
    return nMoved;
}

void CVaultState::BeforeCirculatingChange(int nHeight)
{
    if (!proposal.IsNull() && nHeight > nSnapshotHeight && nSnapEpoch != nEpoch) {
        nSnapEpoch = nEpoch;
        nSnapCirculating = Circulating();
    }
}

bool CVaultState::ProposalPassed(CAmount nEligible) const
{
    const CAmount nCast = nYes + nNo + nAbstain;
    if (proposal.IsNull() || nCast <= 0 || nYes <= nNo || nYes <= 0)
        return false;
    if (arith_uint256((uint64_t)nCast) * arith_uint256(VAULT_MAX_BP) < arith_uint256((uint64_t)std::max<CAmount>(nEligible, 0)) * arith_uint256(nQuorum))
        return false;
    if (arith_uint256((uint64_t)nYes) * arith_uint256(VAULT_MAX_BP) < arith_uint256((uint64_t)(nYes + nNo)) * arith_uint256(nThreshold))
        return false;
    return true;
}

bool VaultMeltValue(const std::string& strName, CAmount nAmount, int nHeight, CAmount& nValue, CAmount* pFaceOne, int* pVoteEnd)
{
    CVaultState st;
    if (!IsVaultName(strName) || !vaultRegistry.GetVault(strName, st))
        return false;
    st = VaultSettledAt(st, nHeight);
    const CAmount nCirculating = st.Circulating();
    nValue = nCirculating > 0 && nAmount > 0 ? st.FaceDown(std::min(nAmount, nCirculating)) : 0;
    if (pFaceOne) {
        const CAmount nOne = nCirculating > 0 ? std::min<CAmount>(COIN, nCirculating) : 0;
        *pFaceOne = nOne > 0 ? st.FaceDown(nOne) * (COIN / nOne) : 0;
    }
    if (pVoteEnd)
        *pVoteEnd = st.HasOpenProposal(nHeight) ? st.nEndHeight : -1;
    return true;
}

CVaultState VaultSettledAt(const CVaultState& state, int nHeight)
{
    CVaultState s = state;
    s.Settle(nHeight);
    return s;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Registry and view                                                                                                  */

bool CVaultRegistry::GetVault(const std::string& strName, CVaultState& state) const
{
    auto it = mapVaults.find(strName);
    if (it == mapVaults.end())
        return false;
    state = it->second;
    return true;
}

CVaultHolder CVaultRegistry::GetHolder(const std::string& strName, const CScript& holder) const
{
    auto it = mapHolders.find(std::make_pair(strName, holder));
    return it == mapHolders.end() ? CVaultHolder() : it->second;
}

void CVaultRegistry::SetVault(const CVaultState& state)
{
    auto it = mapVaults.find(state.strName);
    if (it != mapVaults.end() && !it->second.proposal.IsNull())
        mapProposals.erase(it->second.proposal);
    mapVaults[state.strName] = state;
    if (!state.proposal.IsNull())
        mapProposals[state.proposal] = state.strName;
}

void CVaultRegistry::SetHolder(const std::string& strName, const CScript& holder, const CVaultHolder& entry)
{
    if (entry.IsEmpty())
        mapHolders.erase(std::make_pair(strName, holder));
    else
        mapHolders[std::make_pair(strName, holder)] = entry;
}

void CVaultRegistry::ApplyUndo(const CVaultBlockUndo& undo, const uint256& hashPrev)
{
    for (auto it = undo.vEntries.rbegin(); it != undo.vEntries.rend(); ++it) {
        if (it->nKind == 0) {
            if (it->fExisted) {
                SetVault(it->vault);
            } else {
                auto itv = mapVaults.find(it->strName);
                if (itv != mapVaults.end()) {
                    if (!itv->second.proposal.IsNull())
                        mapProposals.erase(itv->second.proposal);
                    mapVaults.erase(itv);
                }
            }
        } else {
            SetHolder(it->strName, it->holder, it->fExisted ? it->entry : CVaultHolder());
        }
    }
    hashBestBlock = hashPrev;
}

CAmount CVaultRegistry::EscrowTotal() const
{
    CAmount n = 0;
    for (const auto& item : mapVaults)
        n += item.second.nFund + item.second.nReserve;
    return n;
}

bool CVaultView::GetVault(const std::string& strName, CVaultState& state) const
{
    auto it = vaults.find(strName);
    if (it != vaults.end()) {
        state = it->second;
        return true;
    }
    return base && base->GetVault(strName, state);
}

void CVaultView::SetVault(const CVaultState& state)
{
    if (!vaults.count(state.strName))
        vOrder.emplace_back(0, CVaultHolderKey(state.strName, CScript()));
    vaults[state.strName] = state;
}

CVaultHolder CVaultView::GetHolder(const std::string& strName, const CScript& holder) const
{
    auto it = holders.find(std::make_pair(strName, holder));
    if (it != holders.end())
        return it->second;
    return base ? base->GetHolder(strName, holder) : CVaultHolder();
}

void CVaultView::SetHolder(const std::string& strName, const CScript& holder, const CVaultHolder& entry)
{
    const CVaultHolderKey key(strName, holder);
    if (!holders.count(key))
        vOrder.emplace_back(1, key);
    holders[key] = entry;
}

bool CVaultView::FindProposal(const uint256& txid, std::string& strName) const
{
    for (const auto& item : vaults) {
        if (item.second.proposal == txid) {
            strName = item.first;
            return true;
        }
    }
    if (!base)
        return false;
    auto it = base->mapProposals.find(txid);
    if (it == base->mapProposals.end() || vaults.count(it->second))
        return false;
    strName = it->second;
    return true;
}

void CVaultView::Commit(CVaultRegistry& reg, CVaultBlockUndo& undo) const
{
    for (const auto& item : vOrder) {
        CVaultBlockUndo::Entry e;
        e.nKind = item.first;
        e.strName = item.second.first;
        e.holder = item.second.second;
        if (item.first == 0) {
            e.fExisted = reg.GetVault(e.strName, e.vault);
            reg.SetVault(vaults.at(e.strName));
        } else {
            auto it = reg.mapHolders.find(item.second);
            e.fExisted = it != reg.mapHolders.end();
            if (e.fExisted)
                e.entry = it->second;
            reg.SetHolder(e.strName, e.holder, holders.at(item.second));
        }
        undo.vEntries.push_back(e);
    }
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Transactions (sections 8 and 9)                                                                                    */

CScript VaultHolderOf(const CScript& script)
{
    int nBaseType = 0;
    size_t nBaseSize = 0;
    if (script.GetAssetBase(nBaseType, nBaseSize))
        return CScript(script.begin(), script.begin() + nBaseSize);
    if (IsVaultBaseScript(script))
        return script;
    return CScript();
}

namespace {
//! BIP66 shape plus one hash type byte (as script/interpreter.cpp)
bool IsSignatureShape(const std::vector<unsigned char>& sig)
{
    if (sig.size() < 9 || sig.size() > 73) return false;
    if (sig[0] != 0x30) return false;
    if (sig[1] != sig.size() - 3) return false;
    unsigned int lenR = sig[3];
    if (5 + lenR >= sig.size()) return false;
    unsigned int lenS = sig[5 + lenR];
    if ((size_t)(lenR + lenS + 7) != sig.size()) return false;
    if (sig[2] != 0x02) return false;
    if (lenR == 0) return false;
    if (sig[4] & 0x80) return false;
    if (lenR > 1 && (sig[4] == 0x00) && !(sig[5] & 0x80)) return false;
    if (sig[lenR + 4] != 0x02) return false;
    if (lenS == 0) return false;
    if (sig[lenR + 6] & 0x80) return false;
    if (lenS > 1 && (sig[lenR + 6] == 0x00) && !(sig[lenR + 7] & 0x80)) return false;
    return true;
}

/**
 * Asset voting section 3: the scriptSig is push-only and, among its pushes and witness items, there is at least one
 * signature and every signature ends in 01 (ALL). P2AH inputs have no signature; they count when authorised.
 */
bool InputSignedByHolder(const CTxIn& in, const Coin& coin, int nAssetsV2Height)
{
    if (IsAssetsV2Coin(coin.nHeight, nAssetsV2Height) && coin.out.scriptPubKey.IsAssetAuthScript())
        return true; // a valid transaction has every P2AH input authorised (P-4)
    if (!in.scriptSig.IsPushOnly())
        return false;
    std::vector<std::vector<unsigned char>> items;
    CScript::const_iterator pc = in.scriptSig.begin();
    opcodetype op;
    std::vector<unsigned char> data;
    while (pc < in.scriptSig.end()) {
        if (!in.scriptSig.GetOp(pc, op, data))
            return false;
        items.push_back(data);
    }
    for (const auto& w : in.scriptWitness.stack)
        items.push_back(w);
    int nSigs = 0;
    for (const auto& item : items) {
        if (!IsSignatureShape(item))
            continue;
        if (item.back() != SIGHASH_ALL)
            return false;
        nSigs++;
    }
    return nSigs > 0;
}

bool HasExactBurn(const CTransaction& tx, const std::string& strAddress, CAmount nAmount)
{
    const CScript burn = GetScriptForDestination(DecodeDestination(strAddress));
    for (const CTxOut& out : tx.vout)
        if (out.scriptPubKey == burn && out.nValue == nAmount)
            return true;
    return false;
}

std::vector<CScript> BurnHolderScripts()
{
    const CChainParams& p = GetParams();
    std::vector<std::string> v = {p.IssueAssetBurnAddress(), p.ReissueAssetBurnAddress(), p.IssueSubAssetBurnAddress(),
        p.IssueUniqueAssetBurnAddress(), p.IssueMsgChannelAssetBurnAddress(), p.IssueQualifierAssetBurnAddress(),
        p.IssueSubQualifierAssetBurnAddress(), p.IssueRestrictedAssetBurnAddress(), p.AddNullQualifierTagBurnAddress(),
        p.IssueMineableAssetBurnAddress(), p.GlobalBurnAddress(), p.BurnMintAddress()};
    std::vector<CScript> scripts;
    for (const std::string& s : v) {
        CTxDestination dest = DecodeDestination(s);
        if (IsValidDestination(dest))
            scripts.push_back(GetScriptForDestination(dest));
    }
    return scripts;
}

template <typename HolderGetter>
CAmount EligibleSupply(const CVaultState& st, const HolderGetter& get)
{
    CAmount n = st.SnapshotCirculating();
    for (const CScript& s : BurnHolderScripts())
        n -= get(st.strName, s).Weight(st.nEpoch);
    return std::max<CAmount>(n, 0);
}

void ChangeHolder(CVaultView& view, const std::string& strName, const CScript& holder, CAmount nDelta, int nHeight)
{
    CVaultState st;
    if (!view.GetVault(strName, st) || holder.empty())
        return;
    CVaultHolder h = view.GetHolder(strName, holder);
    if (!st.proposal.IsNull() && nHeight > st.nSnapshotHeight && h.nSnapEpoch != st.nEpoch) {
        h.nSnapEpoch = st.nEpoch;
        h.nSnapBalance = h.nBalance;
    }
    h.nBalance += nDelta;
    view.SetHolder(strName, holder, h);
}

struct AVProposal {
    uint8_t nBits = 0;
    uint32_t nSnapshot = 0, nEnd = 0;
    uint16_t nQuorum = 0, nThreshold = 0;
    uint256 docHash;
    std::string strName;
};

bool DecodeAVProposal(const std::vector<unsigned char>& d, AVProposal& p)
{
    if (d.size() < 50 || d.size() > 80 || d[0] != AV_MAGIC[0] || d[1] != AV_MAGIC[1] || d[2] != 1 || d[3] != 1)
        return false;
    p.nBits = d[4];
    p.nSnapshot = ReadLE32(&d[5]);
    p.nEnd = ReadLE32(&d[9]);
    p.nQuorum = d[13] | (d[14] << 8);
    p.nThreshold = d[15] | (d[16] << 8);
    memcpy(p.docHash.begin(), &d[17], 32);
    p.strName.assign(d.begin() + 49, d.end());
    return true;
}

bool DecodeAVBallot(const std::vector<unsigned char>& d, uint256& txid, std::vector<unsigned char>& snap, uint16_t& choice)
{
    if (d.size() != 46 || d[0] != AV_MAGIC[0] || d[1] != AV_MAGIC[1] || d[2] != 1 || d[3] != 2)
        return false;
    memcpy(txid.begin(), &d[4], 32);
    snap.assign(d.begin() + 36, d.begin() + 44);
    choice = d[44] | (d[45] << 8);
    return true;
}

bool Fail(std::string& strReject, const std::string& reason)
{
    strReject = reason;
    return false;
}
} // namespace

std::string VaultOwnerOutputAddress(const CTransaction& tx, const std::string& strName)
{
    const std::string strToken = VaultOwnerToken(strName);
    for (const CTxOut& out : tx.vout) {
        std::string strAsset;
        CAmount nAmount = 0;
        int nType = 0;
        bool fOwner = false;
        if (out.scriptPubKey.IsAnyAssetScript(nType, fOwner) && nType == TX_TRANSFER_ASSET &&
            GetAssetInfoFromScript(out.scriptPubKey, strAsset, nAmount, true) && strAsset == strToken) {
            CTxDestination dest;
            if (ExtractDestination(VaultHolderOf(out.scriptPubKey), dest))
                return EncodeDestination(dest);
        }
    }
    return std::string();
}

CNewAsset VaultAssetRecord(const CVaultState& state)
{
    CNewAsset asset;
    asset.strName = state.strName;
    asset.nAmount = state.nTotal;
    asset.units = state.nUnits;
    asset.nReissuable = state.HasFlag(VAULT_FLAG_REMINTABLE) ? 1 : 0;
    asset.nHasIPFS = state.strMetadataHash.empty() ? 0 : 1;
    asset.strIPFSHash = state.strMetadataHash;
    asset.nIssueVersion = 2;
    asset.nRecordVersion = 2;
    asset.nMetadataMutable = state.HasFlag(VAULT_FLAG_METADATA_MUTABLE) ? 1 : 0;
    asset.nRemintable = 0;
    return asset;
}

static bool CheckFlagChange(uint8_t nOld, uint8_t nNew)
{
    nOld &= VAULT_STORED_FLAGS;
    nNew &= VAULT_STORED_FLAGS;
    if ((nNew & ~nOld) & VAULT_FLAGS_DOWN_ONLY)
        return false; // a "1 to 0 only" flag went up
    if ((nOld & VAULT_FLAG_UNMELT_BY_VOTE) && !(nNew & VAULT_FLAG_UNMELT_BY_VOTE))
        return false;
    return true;
}

static bool CheckWithdrawDestination(const CTransaction& tx, const CVaultState& st, CAmount nAmount)
{
    if (st.terms.interestScript.empty())
        return true;
    CAmount nPaid = 0;
    for (const CTxOut& out : tx.vout)
        if (out.scriptPubKey == st.terms.interestScript)
            nPaid += out.nValue;
    return nPaid >= nAmount;
}

bool VaultProcessTx(const CTransaction& tx, const std::vector<Coin>& vSpent, const CBlockIndex* pindexPrev, int nHeight,
                    int nAssetsV2Height, const CAssetsCache* assets, CVaultView& view, CVaultTxEffects& fx, std::string& strReject)
{
    fx = CVaultTxEffects();
    if (tx.IsCoinBase()) {
        for (const CTxOut& out : tx.vout)
            if (IsVaultPayloadScript(out.scriptPubKey) || OutputHasVaultName(out))
                return Fail(strReject, "bad-vault-coinbase");
        return true;
    }
    if (vSpent.size() != tx.vin.size())
        return Fail(strReject, "bad-vault-inputs");

    CVaultPayload& payload = fx.payload;
    const int nPayloadOut = FindVaultPayload(tx, payload, strReject);
    if (nPayloadOut == -2)
        return false;
    fx.fPayload = nPayloadOut >= 0;

    // Vault units in and out, by holder; owner tokens spent
    std::map<std::string, CAmount> mapIn, mapOut;
    std::vector<std::pair<CVaultHolderKey, CAmount>> vInHolders, vOutHolders;
    std::set<std::string> setOwnerTokens;
    for (size_t i = 0; i < vSpent.size(); i++) {
        const Coin& coin = vSpent[i];
        std::string strName;
        CAmount nAmount = 0;
        if (coin.IsSpent() || !GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height)))
            continue;
        if (IsAssetNameAnOwner(strName) && nAmount == OWNER_ASSET_AMOUNT)
            setOwnerTokens.insert(strName);
        if (!strName.empty() && strName[0] == '^') {
            mapIn[strName] += nAmount;
            if (!MoneyRange(mapIn[strName]))
                return Fail(strReject, "bad-vault-amount");
            vInHolders.emplace_back(CVaultHolderKey(strName, VaultHolderOf(coin.out.scriptPubKey)), nAmount);
        }
    }

    bool fIssueForm = false, fOtherPayload = false;
    int nProposalOut = -1, nBallotOut = -1;
    for (size_t o = 0; o < tx.vout.size(); o++) {
        const CScript& script = tx.vout[o].scriptPubKey;
        int nType = 0, nScriptType = 0, nStart = 0;
        bool fOwner = false;
        if (script.IsAssetScript(nType, nScriptType, fOwner, nStart, true)) {
            std::string strName;
            CAmount nAmount = 0;
            if (!GetAssetInfoFromScript(script, strName, nAmount, true))
                continue;
            if (nType == TX_REISSUE_ASSET || (nType == TX_NEW_ASSET && !fOwner))
                fIssueForm = true;
            if (!strName.empty() && strName[0] == '^') {
                if (nType != TX_TRANSFER_ASSET)
                    return Fail(strReject, "bad-vault-asset-form");
                if (nAmount <= 0)
                    return Fail(strReject, "bad-vault-amount");
                mapOut[strName] += nAmount;
                if (!MoneyRange(mapOut[strName]))
                    return Fail(strReject, "bad-vault-amount");
                vOutHolders.emplace_back(CVaultHolderKey(strName, VaultHolderOf(script)), nAmount);
            }
            continue;
        }
        if (script.IsNewAsset() || script.IsReissueAsset())
            fIssueForm = true;
        std::vector<unsigned char> data;
        bool fMinimal = false;
        if (script.size() >= 4 && script[0] == OP_RETURN && SingleReturnPush(script, data, fMinimal)) {
            const bool fAV = data.size() >= 2 && data[0] == AV_MAGIC[0] && data[1] == AV_MAGIC[1];
            const bool fMNBL = data.size() >= 4 && std::string(data.begin(), data.begin() + 4) == "MNBL";
            if (fAV || fMNBL)
                fOtherPayload = true;
            if (fAV && fMinimal && data.size() >= 4 && data[2] == 1) {
                if (data[3] == 1 && nProposalOut < 0)
                    nProposalOut = o;
                else if (data[3] == 2 && nBallotOut < 0)
                    nBallotOut = o;
            }
        }
    }

    if (fx.fPayload) {
        if (fIssueForm || fOtherPayload)
            return Fail(strReject, "bad-vault-combined");
        if (tx.vout[nPayloadOut].nValue != payload.Deposit())
            return Fail(strReject, "bad-vault-value");
        fx.nRelease = payload.Release();
    }

    // Unit conservation, existence and units of every vault name (section 8)
    std::set<std::string> setNames;
    for (const auto& item : mapIn) setNames.insert(item.first);
    for (const auto& item : mapOut) setNames.insert(item.first);
    if (fx.fPayload)
        setNames.insert(payload.strName);
    for (const std::string& strName : setNames) {
        CVaultState st;
        const bool fExists = view.GetVault(strName, st);
        const bool fMinted = fx.fPayload && payload.nOp == VAULT_OP_MINT && payload.strName == strName;
        if (!IsVaultName(strName))
            return Fail(strReject, "bad-vault-name");
        if (!fExists && !fMinted)
            return Fail(strReject, "bad-vault-not-found");
        CAmount nExpect = mapIn[strName];
        if (fx.fPayload && payload.strName == strName)
            nExpect += payload.Created() - payload.Melted();
        if (nExpect < 0 || mapOut[strName] != nExpect)
            return Fail(strReject, "bad-vault-units");
        int8_t nUnits = fMinted ? payload.nUnits : st.nUnits;
        if (fx.fPayload && payload.strName == strName && payload.nOp == VAULT_OP_REMINT && payload.nUnits != 0xff)
            nUnits = std::max<int8_t>(nUnits, payload.nUnits);
        for (const auto& item : vOutHolders)
            if (item.first.first == strName && !CheckAmountWithUnits(item.second, nUnits))
                return Fail(strReject, "bad-vault-amount");
    }

    // (1) The operation
    if (fx.fPayload) {
        const std::string& strName = payload.strName;
        CVaultState st;
        const bool fExists = view.GetVault(strName, st);
        if (payload.nOp != VAULT_OP_MINT) {
            if (!fExists)
                return Fail(strReject, "bad-vault-not-found");
            st.Settle(nHeight); // VI-1
        }
        if (payload.NeedsOwner() && !setOwnerTokens.count(VaultOwnerToken(strName)))
            return Fail(strReject, "bad-vault-owner-token");

        switch (payload.nOp) {
        case VAULT_OP_MINT: {
            if (fExists)
                return Fail(strReject, "bad-vault-exists");
            const std::string strBase = VaultBaseName(strName);
            if (assets) {
                CNewAsset existing;
                if (const_cast<CAssetsCache*>(assets)->GetAssetMetaDataIfExists(strName, existing))
                    return Fail(strReject, "bad-vault-exists");
                if (!const_cast<CAssetsCache*>(assets)->GetAssetMetaDataIfExists(strBase, existing))
                    return Fail(strReject, "bad-vault-base");
            }
            if (payload.nAmount < 1)
                return Fail(strReject, "bad-vault-amount");
            if (payload.nFund + payload.nReserve > MAX_MONEY)
                return Fail(strReject, "bad-vault-amount");
            const AssetType baseType = strBase.find('/') != std::string::npos ? AssetType::SUB : AssetType::ROOT;
            if (!HasExactBurn(tx, GetBurnAddress(baseType), GetBurnAmount(baseType)))
                return Fail(strReject, "bad-vault-burn");
            st = CVaultState();
            st.strName = strName;
            st.nFlags = payload.nFlags & VAULT_STORED_FLAGS;
            st.nUnits = payload.nUnits;
            st.nTotal = payload.nAmount;
            st.nFund = payload.nFund;
            st.nReserve = payload.nReserve;
            st.terms = payload.terms;
            st.nStart = nHeight;
            st.nQuorumMin = payload.nQuorumMin;
            st.nThresholdMin = payload.nThresholdMin;
            st.nMintHeight = nHeight;
            st.mintTx = tx.GetHash();
            st.strMetadataHash = payload.strMetadataHash;
            fx.fMint = true;
            fx.fRecordChanged = true;
            fx.strOwnerAddress = VaultOwnerOutputAddress(tx, strName);
            break;
        }
        case VAULT_OP_TOPUP:
            if (st.Circulating() <= 0)
                return Fail(strReject, "bad-vault-empty");
            if (payload.nDeposit < 1)
                return Fail(strReject, "bad-vault-deposit");
            st.nFund += payload.nDeposit;
            break;
        case VAULT_OP_RESERVE:
            if (payload.nDeposit < 1)
                return Fail(strReject, "bad-vault-deposit");
            st.nReserve += payload.nDeposit;
            break;
        case VAULT_OP_MELT: {
            const CAmount C = st.Circulating();
            if (payload.nAmount < 1 || payload.nAmount > C)
                return Fail(strReject, "bad-vault-amount");
            const CAmount nMax = st.FaceDown(payload.nAmount);
            if (nMax < 0 || payload.nPayout > nMax || (payload.nAmount == C && payload.nPayout != st.nFund))
                return Fail(strReject, "bad-vault-payout");
            st.BeforeCirculatingChange(nHeight);
            st.nFund -= payload.nPayout;
            st.nMelted += payload.nAmount;
            break;
        }
        case VAULT_OP_UNMELT: {
            if (st.HasFlag(VAULT_FLAG_UNMELT_BY_VOTE))
                return Fail(strReject, "bad-vault-vote-required");
            if (payload.nAmount < 1 || payload.nAmount > st.nMelted)
                return Fail(strReject, "bad-vault-amount");
            const CAmount nFace = st.FaceUp(payload.nAmount);
            if (nFace < 0 || payload.nDeposit < nFace)
                return Fail(strReject, "bad-vault-deposit");
            st.BeforeCirculatingChange(nHeight);
            st.nFund += payload.nDeposit;
            st.nMelted -= payload.nAmount;
            break;
        }
        case VAULT_OP_REMINT: {
            const uint8_t nNewFlags = payload.nFlags & VAULT_STORED_FLAGS;
            if (!CheckFlagChange(st.nFlags, nNewFlags))
                return Fail(strReject, "bad-vault-flag");
            if (payload.nUnits != 0xff && payload.nUnits < st.nUnits)
                return Fail(strReject, "bad-vault-units-lower");
            const bool fNewHash = (payload.nFlags & VAULT_FLAG_HAS_METADATA) != 0;
            if (fNewHash && !st.HasFlag(VAULT_FLAG_METADATA_MUTABLE))
                return Fail(strReject, "bad-vault-metadata-immutable");
            if (payload.nAmount > 0) {
                if (!st.HasFlag(VAULT_FLAG_REMINTABLE))
                    return Fail(strReject, "bad-vault-not-remintable");
                const CAmount nFace = st.FaceUp(payload.nAmount);
                if (nFace < 0 || payload.nDeposit < nFace)
                    return Fail(strReject, "bad-vault-deposit");
                if (st.nTotal + payload.nAmount > MAX_MONEY)
                    return Fail(strReject, "bad-vault-amount");
                if (!HasExactBurn(tx, GetParams().ReissueAssetBurnAddress(), VAULT_REMINT_BURN))
                    return Fail(strReject, "bad-vault-burn");
            } else {
                const bool fChange = nNewFlags != st.nFlags || (payload.nUnits != 0xff && payload.nUnits != st.nUnits) ||
                                     (fNewHash && payload.strMetadataHash != st.strMetadataHash);
                if (!fChange || payload.nDeposit != 0)
                    return Fail(strReject, "bad-vault-no-change");
                if (!HasExactBurn(tx, GetParams().ReissueAssetBurnAddress(), VAULT_METADATA_BURN))
                    return Fail(strReject, "bad-vault-burn");
            }
            st.BeforeCirculatingChange(nHeight);
            st.nTotal += payload.nAmount;
            st.nFund += payload.nDeposit;
            st.nFlags = nNewFlags;
            if (payload.nUnits != 0xff)
                st.nUnits = payload.nUnits;
            if (fNewHash)
                st.strMetadataHash = payload.strMetadataHash;
            fx.fRecordChanged = true;
            break;
        }
        case VAULT_OP_WITHDRAW:
            if (payload.nAmount < 1 || payload.nAmount > st.nReserve)
                return Fail(strReject, "bad-vault-amount");
            if (st.terms.IsPositive() && st.Circulating() > 0)
                return Fail(strReject, "bad-vault-reserve-locked");
            if (!CheckWithdrawDestination(tx, st, payload.nAmount))
                return Fail(strReject, "bad-vault-withdraw-destination");
            st.nReserve -= payload.nAmount;
            break;
        case VAULT_OP_EXECUTE: {
            const CVaultAction& a = payload.action;
            if (st.proposal.IsNull() || payload.proposal != st.proposal || st.fExecuted)
                return Fail(strReject, "bad-vault-execute");
            if (nHeight <= st.nEndHeight || nHeight > st.nEndHeight + VAULT_EXECUTE_EXPIRY)
                return Fail(strReject, "bad-vault-execute");
            if (VaultActionHash(strName, a) != st.actionHash)
                return Fail(strReject, "bad-vault-execute");
            auto get = [&view](const std::string& n, const CScript& s) { return view.GetHolder(n, s); };
            if (!st.ProposalPassed(EligibleSupply(st, get)))
                return Fail(strReject, "bad-vault-execute");
            if (a.nType != VAULT_ACTION_UNMELT && a.nType != VAULT_ACTION_ZERO_REMINT && payload.nDeposit != 0)
                return Fail(strReject, "bad-vault-value");
            switch (a.nType) {
            case VAULT_ACTION_UNMELT: {
                if (a.nAmount > st.nMelted)
                    return Fail(strReject, "bad-vault-amount");
                const CAmount nFace = st.FaceUp(a.nAmount);
                if (nFace < 0 || payload.nDeposit < nFace)
                    return Fail(strReject, "bad-vault-deposit");
                st.BeforeCirculatingChange(nHeight);
                st.nFund += payload.nDeposit;
                st.nMelted -= a.nAmount;
                break;
            }
            case VAULT_ACTION_ZERO_REMINT:
                if (!st.HasFlag(VAULT_FLAG_REMINTABLE) || !st.HasFlag(VAULT_FLAG_ZERO_REMINT_BY_VOTE))
                    return Fail(strReject, "bad-vault-not-remintable");
                if (st.nTotal + a.nAmount > MAX_MONEY)
                    return Fail(strReject, "bad-vault-amount");
                if (!HasExactBurn(tx, GetParams().ReissueAssetBurnAddress(), VAULT_REMINT_BURN))
                    return Fail(strReject, "bad-vault-burn");
                st.BeforeCirculatingChange(nHeight);
                st.nTotal += a.nAmount;
                st.nFund += payload.nDeposit;
                fx.fRecordChanged = true;
                break;
            case VAULT_ACTION_TERMS:
                if (!st.HasFlag(VAULT_FLAG_TERMS_BY_VOTE))
                    return Fail(strReject, "bad-vault-flag");
                st.terms = a.terms; // settled above with the old terms (VI-4)
                st.nStart = nHeight;
                st.nSettled = 0;
                break;
            case VAULT_ACTION_WITHDRAW:
                if (a.nAmount > st.nReserve)
                    return Fail(strReject, "bad-vault-amount");
                if (!CheckWithdrawDestination(tx, st, a.nAmount))
                    return Fail(strReject, "bad-vault-withdraw-destination");
                st.nReserve -= a.nAmount;
                break;
            default:
                return Fail(strReject, "bad-vault-execute");
            }
            st.fExecuted = true;
            break;
        }
        default:
            return Fail(strReject, "bad-vault-payload");
        }
        if (st.nFund < 0 || st.nReserve < 0 || st.nFund + st.nReserve > MAX_MONEY || st.nTotal > MAX_MONEY || st.nMelted < 0)
            return Fail(strReject, "bad-vault-amount");
        view.SetVault(st);
    }

    // (2) Holder balances (VV-4)
    for (const auto& item : vInHolders)
        ChangeHolder(view, item.first.first, item.first.second, -item.second, nHeight);
    for (const auto& item : vOutHolders)
        ChangeHolder(view, item.first.first, item.first.second, item.second, nHeight);

    // (3) Binding proposal (VV-1)
    if (nProposalOut >= 0) {
        std::vector<unsigned char> data;
        bool fMinimal = false;
        AVProposal p;
        CVaultState st;
        if (SingleReturnPush(tx.vout[nProposalOut].scriptPubKey, data, fMinimal) && DecodeAVProposal(data, p) &&
            IsVaultName(p.strName) && view.GetVault(p.strName, st)) {
            // Official: an input spends the owner token and is signed with ALL (or is an authorised P2AH input)
            bool fOfficial = false;
            const std::string strToken = VaultOwnerToken(p.strName);
            for (size_t i = 0; i < vSpent.size() && !fOfficial; i++) {
                std::string strName;
                CAmount nAmount = 0;
                if (GetAssetInfoFromScript(vSpent[i].out.scriptPubKey, strName, nAmount, IsAssetsV2Coin(vSpent[i].nHeight, nAssetsV2Height)) &&
                    strName == strToken && nAmount == OWNER_ASSET_AMOUNT && InputSignedByHolder(tx.vin[i], vSpent[i], nAssetsV2Height))
                    fOfficial = true;
            }
            const int64_t V = (int64_t)p.nSnapshot + VAULT_VOTE_DELAY;
            const bool fBinding = fOfficial && p.nBits == 0x01 && (int64_t)p.nSnapshot >= nHeight && (int64_t)p.nEnd >= V &&
                                  (int64_t)p.nEnd - V <= VAULT_MAX_VOTE_WINDOW && p.nEnd < 0x80000000u &&
                                  p.nQuorum >= st.nQuorumMin && p.nQuorum <= VAULT_MAX_BP &&
                                  p.nThreshold >= st.nThresholdMin && p.nThreshold <= VAULT_MAX_BP &&
                                  !st.HasOpenProposal(nHeight);
            if (fBinding) {
                st.nEpoch++;
                st.proposal = tx.GetHash();
                st.nProposalHeight = nHeight;
                st.nSnapshotHeight = p.nSnapshot;
                st.nEndHeight = p.nEnd;
                st.nQuorum = p.nQuorum;
                st.nThreshold = p.nThreshold;
                st.actionHash = p.docHash;
                st.nYes = st.nNo = st.nAbstain = 0;
                st.fExecuted = false;
                view.SetVault(st);
            }
        }
    }

    // (4) Ballot (VV-5)
    if (nBallotOut >= 0) {
        std::vector<unsigned char> data, snap;
        bool fMinimal = false;
        uint256 txid;
        uint16_t nChoice = 0;
        std::string strName;
        CVaultState st;
        if (SingleReturnPush(tx.vout[nBallotOut].scriptPubKey, data, fMinimal) && DecodeAVBallot(data, txid, snap, nChoice) &&
            view.FindProposal(txid, strName) && view.GetVault(strName, st) && st.proposal == txid &&
            nHeight >= st.nSnapshotHeight + VAULT_VOTE_DELAY && nHeight <= st.nEndHeight &&
            (nChoice == 0 || nChoice == 1 || nChoice == 0xffff) && pindexPrev) {
            const CBlockIndex* pSnap = pindexPrev->GetAncestor(st.nSnapshotHeight);
            if (pSnap && std::equal(snap.begin(), snap.end(), pSnap->GetBlockHash().begin())) {
                std::set<CScript> setDone;
                for (size_t i = 0; i < vSpent.size(); i++) {
                    const CScript holder = VaultHolderOf(vSpent[i].out.scriptPubKey);
                    if (holder.empty() || setDone.count(holder) || !InputSignedByHolder(tx.vin[i], vSpent[i], nAssetsV2Height))
                        continue;
                    setDone.insert(holder);
                    CVaultHolder h = view.GetHolder(strName, holder);
                    const CAmount nWeight = h.Weight(st.nEpoch);
                    if (nWeight <= 0)
                        continue;
                    auto tally = [&st](uint16_t c) -> CAmount& { return c == 0 ? st.nYes : c == 1 ? st.nNo : st.nAbstain; };
                    if (h.nBallotEpoch == st.nEpoch)
                        tally(h.nChoice) -= nWeight;
                    tally(nChoice) += nWeight;
                    h.nBallotEpoch = st.nEpoch;
                    h.nChoice = nChoice;
                    view.SetHolder(strName, holder, h);
                }
                view.SetVault(st);
            }
        }
    }

    strReject.clear();
    return true;
}

CAmount VaultEligibleSupply(const CVaultState& state, const CVaultRegistry& registry)
{
    auto get = [&registry](const std::string& n, const CScript& s) { return registry.GetHolder(n, s); };
    return EligibleSupply(state, get);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Registry upkeep (VS-1, VS-2)                                                                                       */

static bool ReadVaultUndo(const uint256& hash, CVaultBlockUndo& undo)
{
    undo.vEntries.clear();
    if (!passetsdb || !passetsdb->Exists(std::make_pair(VAULT_UNDO_FLAG, hash)))
        return true;
    return passetsdb->Read(std::make_pair(VAULT_UNDO_FLAG, hash), undo);
}

static void WriteEntries(CDBBatch& batch, const CVaultBlockUndo& undo)
{
    for (const auto& e : undo.vEntries) {
        if (e.nKind == 0) {
            CVaultState st;
            if (vaultRegistry.GetVault(e.strName, st))
                batch.Write(std::make_pair(VAULT_FLAG, e.strName), st);
            else
                batch.Erase(std::make_pair(VAULT_FLAG, e.strName));
        } else {
            auto key = std::make_pair(VAULT_HOLDER_FLAG, std::make_pair(e.strName, std::vector<unsigned char>(e.holder.begin(), e.holder.end())));
            auto it = vaultRegistry.mapHolders.find(std::make_pair(e.strName, e.holder));
            if (it != vaultRegistry.mapHolders.end())
                batch.Write(key, it->second);
            else
                batch.Erase(key);
        }
    }
}

//! Recompute a connected block's changes from the block and its undo data (the spent coins)
static bool VaultViewOfBlock(const CBlock& block, const CBlockIndex* pindex, CVaultView& view)
{
    bool fRelevant = false;
    for (size_t i = 1; i < block.vtx.size() && !fRelevant; i++)
        fRelevant = IsVaultRelevantTx(*block.vtx[i]);
    if (!fRelevant)
        return true;
    CBlockUndo blockundo;
    if (!ReadBlockUndoOf(blockundo, pindex) || blockundo.vtxundo.size() + 1 != block.vtx.size())
        return error("%s: no undo data for block %s", __func__, pindex->GetBlockHash().GetHex());
    const int nAssetsV2Height = GetAssetsV2Height(pindex->pprev);
    for (size_t i = 1; i < block.vtx.size(); i++) {
        const CTransaction& tx = *block.vtx[i];
        if (!IsVaultRelevantTx(tx))
            continue;
        CVaultTxEffects fx;
        std::string strReject;
        if (!VaultProcessTx(tx, blockundo.vtxundo[i - 1].vprevout, pindex->pprev, pindex->nHeight, nAssetsV2Height, nullptr, view, fx, strReject))
            return error("%s: transaction %s of block %d: %s", __func__, tx.GetHash().GetHex(), pindex->nHeight, strReject);
    }
    return true;
}

bool VaultConnectBlock(const CBlock& block, const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (!vaultRegistry.hashBestBlock.IsNull() && vaultRegistry.hashBestBlock != hashPrev && !vaultRegistry.IsEmpty())
        return error("%s: vault registry at %s, not at the parent of %s", __func__, vaultRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());

    CVaultView view(&vaultRegistry);
    if (!VaultViewOfBlock(block, pindex, view))
        return false;
    CVaultBlockUndo undo;
    view.Commit(vaultRegistry, undo);
    vaultRegistry.hashBestBlock = pindex->GetBlockHash();
    if (!passetsdb)
        return true;
    CDBBatch batch(*passetsdb);
    WriteEntries(batch, undo);
    if (!undo.vEntries.empty())
        batch.Write(std::make_pair(VAULT_UNDO_FLAG, pindex->GetBlockHash()), undo);
    batch.Write(VAULT_BEST_BLOCK_FLAG, pindex->GetBlockHash());
    return passetsdb->WriteBatch(batch);
}

bool VaultDisconnectBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (vaultRegistry.hashBestBlock != pindex->GetBlockHash()) {
        if (vaultRegistry.IsEmpty())
            return true;
        return error("%s: vault registry at %s, not at %s", __func__, vaultRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());
    }
    CVaultBlockUndo undo;
    if (!ReadVaultUndo(pindex->GetBlockHash(), undo))
        return error("%s: failed to read vault undo data for %s", __func__, pindex->GetBlockHash().GetHex());
    vaultRegistry.ApplyUndo(undo, hashPrev);
    if (!passetsdb)
        return true;
    CDBBatch batch(*passetsdb);
    WriteEntries(batch, undo);
    batch.Erase(std::make_pair(VAULT_UNDO_FLAG, pindex->GetBlockHash()));
    batch.Write(VAULT_BEST_BLOCK_FLAG, hashPrev);
    return passetsdb->WriteBatch(batch);
}

bool VaultRegistryAt(const CBlockIndex* pindex, CVaultRegistry& registry)
{
    AssertLockHeld(cs_main);
    registry = vaultRegistry;
    if (registry.IsEmpty() || registry.hashBestBlock.IsNull()) {
        // Vaults are only removed by undo, so an empty registry is empty at every ancestor too
        registry = CVaultRegistry();
        registry.hashBestBlock = pindex ? pindex->GetBlockHash() : uint256();
        return true;
    }
    auto it = mapBlockIndex.find(registry.hashBestBlock);
    if (it == mapBlockIndex.end() || !pindex)
        return false;
    const CBlockIndex* p = it->second;
    if (p->nHeight < pindex->nHeight || p->GetAncestor(pindex->nHeight) != pindex)
        return false;
    while (p != pindex) {
        CVaultBlockUndo undo;
        if (!ReadVaultUndo(p->GetBlockHash(), undo))
            return false;
        registry.ApplyUndo(undo, p->pprev->GetBlockHash());
        p = p->pprev;
    }
    return true;
}

static bool VaultReplay(const CBlockIndex* pfrom)
{
    const CBlockIndex* ptip = chainActive.Tip();
    for (int h = pfrom ? pfrom->nHeight + 1 : 0; ptip && h <= ptip->nHeight; h++) {
        const CBlockIndex* pindex = chainActive[h];
        if (!IsVaultAssetsActiveAfter(pindex->pprev)) {
            vaultRegistry.hashBestBlock = pindex->GetBlockHash();
            continue;
        }
        CBlock block;
        if (!ReadBlockFromDisk(block, pindex, GetParams().GetConsensus()))
            return error("%s: failed to read block %d to rebuild the vault registry (try -reindex)", __func__, h);
        if (!VaultConnectBlock(block, pindex))
            return false;
    }
    if (passetsdb && ptip) {
        CDBBatch batch(*passetsdb);
        batch.Write(VAULT_BEST_BLOCK_FLAG, ptip->GetBlockHash());
        passetsdb->WriteBatch(batch);
    }
    return true;
}

static bool VaultRebuild()
{
    LogPrintf("%s: rebuilding the vault registry from the block files\n", __func__);
    vaultRegistry = CVaultRegistry();
    if (passetsdb) {
        CDBBatch batch(*passetsdb);
        {
            std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
            pcursor->Seek(std::make_pair(VAULT_FLAG, std::string()));
            std::pair<char, std::string> key;
            while (pcursor->Valid() && pcursor->GetKey(key) && key.first == VAULT_FLAG) {
                batch.Erase(key);
                pcursor->Next();
            }
        }
        {
            std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
            pcursor->Seek(std::make_pair(VAULT_HOLDER_FLAG, std::make_pair(std::string(), std::vector<unsigned char>())));
            std::pair<char, std::pair<std::string, std::vector<unsigned char>>> key;
            while (pcursor->Valid() && pcursor->GetKey(key) && key.first == VAULT_HOLDER_FLAG) {
                batch.Erase(key);
                pcursor->Next();
            }
        }
        {
            std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
            pcursor->Seek(std::make_pair(VAULT_UNDO_FLAG, uint256()));
            std::pair<char, uint256> key;
            while (pcursor->Valid() && pcursor->GetKey(key) && key.first == VAULT_UNDO_FLAG) {
                batch.Erase(key);
                pcursor->Next();
            }
        }
        batch.Erase(VAULT_BEST_BLOCK_FLAG);
        if (!passetsdb->WriteBatch(batch))
            return false;
    }
    const CBlockIndex* ptip = chainActive.Tip();
    if (!ptip || !IsVaultAssetsActiveAfter(ptip->pprev))
        return true;
    int lo = 0, hi = ptip->nHeight;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (IsVaultAssetsActiveAfter(chainActive[mid]->pprev))
            hi = mid;
        else
            lo = mid + 1;
    }
    vaultRegistry.hashBestBlock = lo > 0 ? chainActive[lo - 1]->GetBlockHash() : uint256();
    return VaultReplay(lo > 0 ? chainActive[lo - 1] : nullptr);
}

bool VaultLoad()
{
    LOCK(cs_main);
    vaultRegistry = CVaultRegistry();
    if (!passetsdb)
        return false;
    {
        std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
        pcursor->Seek(std::make_pair(VAULT_FLAG, std::string()));
        while (pcursor->Valid()) {
            std::pair<char, std::string> key;
            if (!pcursor->GetKey(key) || key.first != VAULT_FLAG)
                break;
            CVaultState st;
            if (!pcursor->GetValue(st))
                return error("%s: failed to read vault %s", __func__, key.second);
            vaultRegistry.SetVault(st);
            pcursor->Next();
        }
    }
    {
        std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
        pcursor->Seek(std::make_pair(VAULT_HOLDER_FLAG, std::make_pair(std::string(), std::vector<unsigned char>())));
        while (pcursor->Valid()) {
            std::pair<char, std::pair<std::string, std::vector<unsigned char>>> key;
            if (!pcursor->GetKey(key) || key.first != VAULT_HOLDER_FLAG)
                break;
            CVaultHolder h;
            if (!pcursor->GetValue(h))
                return error("%s: failed to read a holder of %s", __func__, key.second.first);
            vaultRegistry.mapHolders[std::make_pair(key.second.first, CScript(key.second.second.begin(), key.second.second.end()))] = h;
            pcursor->Next();
        }
    }
    uint256 hashBest;
    if (passetsdb->Exists(VAULT_BEST_BLOCK_FLAG) && !passetsdb->Read(VAULT_BEST_BLOCK_FLAG, hashBest))
        return error("%s: failed to read the vault registry's best block", __func__);
    vaultRegistry.hashBestBlock = hashBest;

    const CBlockIndex* ptip = chainActive.Tip();
    bool fOk = true;
    if (hashBest.IsNull()) {
        if (!vaultRegistry.IsEmpty() || (ptip && IsVaultAssetsActiveAfter(ptip->pprev)))
            fOk = VaultRebuild();
    } else if (!ptip || hashBest != ptip->GetBlockHash()) {
        auto it = mapBlockIndex.find(hashBest);
        const CBlockIndex* p = it == mapBlockIndex.end() ? nullptr : it->second;
        while (fOk && p && !chainActive.Contains(p)) {
            if (!vaultRegistry.IsEmpty() && !VaultDisconnectBlock(p))
                fOk = false;
            p = p->pprev;
            vaultRegistry.hashBestBlock = p ? p->GetBlockHash() : uint256();
        }
        if (!fOk || !p) {
            fOk = VaultRebuild();
        } else {
            LogPrintf("%s: bringing the vault registry from block %s to the tip\n", __func__, p->GetBlockHash().GetHex());
            vaultRegistry.hashBestBlock = p->GetBlockHash();
            fOk = VaultReplay(p);
            if (!fOk)
                fOk = VaultRebuild();
        }
    }
    LogPrintf("Loaded %u vaults, %u vault holders\n", vaultRegistry.mapVaults.size(), vaultRegistry.mapHolders.size());
    return fOk;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Digest and JSON                                                                                                    */

void VaultDigestLines(const CVaultRegistry& registry, std::vector<std::string>& lines)
{
    for (const auto& item : registry.mapVaults) {
        const CVaultState& s = item.second;
        lines.push_back(strprintf("W|%s|%d|%d|%d|%d|%d|%d|%u|%d|%d|%s|%d|%d|%u|%u|%u|%s|%d|%d|%u|%u|%s|%d|%d|%d|%d|%u|%d",
            s.strName, (int)s.nFlags, (int)s.nUnits, s.nTotal, s.nMelted, s.nFund, s.nReserve, s.terms.nPeriod, s.terms.nRate,
            s.terms.nFixed, HexStr(s.terms.interestScript.begin(), s.terms.interestScript.end()), s.nStart, s.nSettled,
            s.nQuorumMin, s.nThresholdMin, s.nEpoch, s.proposal.IsNull() ? "" : s.proposal.GetHex(), s.nSnapshotHeight,
            s.nEndHeight, s.nQuorum, s.nThreshold, HexStr(s.actionHash.begin(), s.actionHash.end()), s.nYes, s.nNo,
            s.nAbstain, s.fExecuted ? 1 : 0, s.nSnapEpoch, s.nSnapCirculating));
    }
    for (const auto& item : registry.mapHolders) {
        const CVaultHolder& h = item.second;
        if (h.IsEmpty())
            continue;
        lines.push_back(strprintf("H|%s|%s|%d|%u|%d|%u|%u", item.first.first, HexStr(item.first.second.begin(), item.first.second.end()),
            h.nBalance, h.nSnapEpoch, h.nSnapBalance, h.nBallotEpoch, h.nChoice));
    }
}

static std::string ScriptAddress(const CScript& script)
{
    CTxDestination dest;
    return !script.empty() && ExtractDestination(script, dest) ? EncodeDestination(dest) : std::string();
}

static UniValue TermsToJSON(const CVaultTerms& t)
{
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("period", (int64_t)t.nPeriod));
    o.push_back(Pair("rate", (int64_t)t.nRate));
    o.push_back(Pair("rate_percent", strprintf("%s%d.%07d", t.nRate < 0 ? "-" : "", std::abs((int64_t)t.nRate) / 10000000, std::abs((int64_t)t.nRate) % 10000000)));
    o.push_back(Pair("fixed", ValueFromAmount(t.nFixed)));
    o.push_back(Pair("interest_address", ScriptAddress(t.interestScript)));
    o.push_back(Pair("kind", t.IsPositive() ? "interest" : t.IsNegative() ? "demurrage" : "none"));
    return o;
}

static UniValue FlagsToJSON(uint8_t f)
{
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("remintable", (f & VAULT_FLAG_REMINTABLE) != 0));
    o.push_back(Pair("unmelt_by_vote", (f & VAULT_FLAG_UNMELT_BY_VOTE) != 0));
    o.push_back(Pair("zero_remint_by_vote", (f & VAULT_FLAG_ZERO_REMINT_BY_VOTE) != 0));
    o.push_back(Pair("terms_by_vote", (f & VAULT_FLAG_TERMS_BY_VOTE) != 0));
    o.push_back(Pair("metadata_mutable", (f & VAULT_FLAG_METADATA_MUTABLE) != 0));
    return o;
}

UniValue VaultToJSON(const CVaultState& stored, int nTipHeight, const CVaultRegistry& registry)
{
    const CVaultState s = VaultSettledAt(stored, nTipHeight);
    const CVaultState next = VaultSettledAt(stored, nTipHeight + 1);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("name", s.strName));
    o.push_back(Pair("base", VaultBaseName(s.strName)));
    o.push_back(Pair("owner_token", VaultOwnerToken(s.strName)));
    o.push_back(Pair("flags", FlagsToJSON(s.nFlags)));
    o.push_back(Pair("units", (int)s.nUnits));
    o.push_back(Pair("total", ValueFromAmount(s.nTotal)));
    o.push_back(Pair("melted", ValueFromAmount(s.nMelted)));
    o.push_back(Pair("circulating", ValueFromAmount(s.Circulating())));
    o.push_back(Pair("fund", ValueFromAmount(s.nFund)));
    o.push_back(Pair("reserve", ValueFromAmount(s.nReserve)));
    o.push_back(Pair("escrow", ValueFromAmount(s.nFund + s.nReserve)));
    // One whole unit, rounded down (a holder melting one unit gets at most this)
    const CAmount nOne = s.Circulating() > 0 ? std::min<CAmount>(COIN, s.Circulating()) : 0;
    o.push_back(Pair("face_value", ValueFromAmount(nOne > 0 ? s.FaceDown(nOne) * (COIN / nOne) : 0)));
    UniValue exact(UniValue::VOBJ);
    exact.push_back(Pair("fund", ValueFromAmount(s.nFund)));
    exact.push_back(Pair("circulating", ValueFromAmount(s.Circulating())));
    o.push_back(Pair("face_value_exact", exact));
    UniValue terms = TermsToJSON(s.terms);
    terms.push_back(Pair("start", s.nStart));
    terms.push_back(Pair("settled", s.nSettled));
    terms.push_back(Pair("next_boundary", (int64_t)s.nStart + (s.nSettled + 1) * (int64_t)std::max<uint32_t>(s.terms.nPeriod, 1)));
    terms.push_back(Pair("next_change", ValueFromAmount(s.NextChange())));
    o.push_back(Pair("terms", terms));
    o.push_back(Pair("settled_to", nTipHeight));
    UniValue nb(UniValue::VOBJ);
    nb.push_back(Pair("fund", ValueFromAmount(next.nFund)));
    nb.push_back(Pair("reserve", ValueFromAmount(next.nReserve)));
    o.push_back(Pair("next_block", nb));
    o.push_back(Pair("quorum_min", (int)s.nQuorumMin));
    o.push_back(Pair("threshold_min", (int)s.nThresholdMin));
    o.push_back(Pair("mint_height", s.nMintHeight));
    o.push_back(Pair("mint_txid", s.mintTx.GetHex()));
    o.push_back(Pair("metadata_hash", s.strMetadataHash.empty() ? "" : EncodeAssetHashText(s.strMetadataHash)));
    if (s.proposal.IsNull()) {
        o.push_back(Pair("proposal", NullUniValue));
    } else {
        UniValue p(UniValue::VOBJ);
        const CAmount nEligible = VaultEligibleSupply(s, registry);
        p.push_back(Pair("txid", s.proposal.GetHex()));
        p.push_back(Pair("epoch", (int64_t)s.nEpoch));
        p.push_back(Pair("height", s.nProposalHeight));
        p.push_back(Pair("snapshot_height", s.nSnapshotHeight));
        p.push_back(Pair("voting_starts", s.nSnapshotHeight + VAULT_VOTE_DELAY));
        p.push_back(Pair("end_height", s.nEndHeight));
        p.push_back(Pair("quorum", (int)s.nQuorum));
        p.push_back(Pair("threshold", (int)s.nThreshold));
        p.push_back(Pair("action_hash", HexStr(s.actionHash.begin(), s.actionHash.end())));
        p.push_back(Pair("yes", ValueFromAmount(s.nYes)));
        p.push_back(Pair("no", ValueFromAmount(s.nNo)));
        p.push_back(Pair("abstain", ValueFromAmount(s.nAbstain)));
        p.push_back(Pair("eligible", ValueFromAmount(nEligible)));
        p.push_back(Pair("passed", s.ProposalPassed(nEligible)));
        p.push_back(Pair("executed", s.fExecuted));
        const int nNext = nTipHeight + 1;
        p.push_back(Pair("executable", !s.fExecuted && s.ProposalPassed(nEligible) && nNext > s.nEndHeight && nNext <= s.nEndHeight + VAULT_EXECUTE_EXPIRY));
        p.push_back(Pair("state", nNext < s.nSnapshotHeight + VAULT_VOTE_DELAY ? "waiting" : nNext <= s.nEndHeight ? "voting" :
                                  s.fExecuted ? "executed" : nNext > s.nEndHeight + VAULT_EXECUTE_EXPIRY ? "expired" : "closed"));
        o.push_back(Pair("proposal", p));
    }
    return o;
}

UniValue VaultPayloadToJSON(const CVaultPayload& p)
{
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("operation", p.OpName()));
    o.push_back(Pair("name", p.strName));
    switch (p.nOp) {
    case VAULT_OP_MINT:
        o.push_back(Pair("flags", FlagsToJSON(p.nFlags)));
        o.push_back(Pair("units", (int)p.nUnits));
        o.push_back(Pair("amount", ValueFromAmount(p.nAmount)));
        o.push_back(Pair("fund", ValueFromAmount(p.nFund)));
        o.push_back(Pair("reserve", ValueFromAmount(p.nReserve)));
        o.push_back(Pair("terms", TermsToJSON(p.terms)));
        o.push_back(Pair("quorum_min", (int)p.nQuorumMin));
        o.push_back(Pair("threshold_min", (int)p.nThresholdMin));
        if (!p.strMetadataHash.empty())
            o.push_back(Pair("metadata_hash", EncodeAssetHashText(p.strMetadataHash)));
        break;
    case VAULT_OP_TOPUP:
    case VAULT_OP_RESERVE:
        o.push_back(Pair("deposit", ValueFromAmount(p.nDeposit)));
        break;
    case VAULT_OP_MELT:
        o.push_back(Pair("amount", ValueFromAmount(p.nAmount)));
        o.push_back(Pair("payout", ValueFromAmount(p.nPayout)));
        break;
    case VAULT_OP_UNMELT:
        o.push_back(Pair("amount", ValueFromAmount(p.nAmount)));
        o.push_back(Pair("deposit", ValueFromAmount(p.nDeposit)));
        break;
    case VAULT_OP_REMINT:
        o.push_back(Pair("amount", ValueFromAmount(p.nAmount)));
        o.push_back(Pair("deposit", ValueFromAmount(p.nDeposit)));
        o.push_back(Pair("flags", FlagsToJSON(p.nFlags)));
        o.push_back(Pair("units", p.nUnits == 0xff ? -1 : (int)p.nUnits));
        if (!p.strMetadataHash.empty())
            o.push_back(Pair("metadata_hash", EncodeAssetHashText(p.strMetadataHash)));
        break;
    case VAULT_OP_WITHDRAW:
        o.push_back(Pair("amount", ValueFromAmount(p.nAmount)));
        break;
    case VAULT_OP_EXECUTE: {
        o.push_back(Pair("proposal", p.proposal.GetHex()));
        UniValue a(UniValue::VOBJ);
        a.push_back(Pair("type", p.action.TypeName()));
        if (p.action.nType == VAULT_ACTION_TERMS)
            a.push_back(Pair("terms", TermsToJSON(p.action.terms)));
        else
            a.push_back(Pair("amount", ValueFromAmount(p.action.nAmount)));
        o.push_back(Pair("action", a));
        const uint256 h = VaultActionHash(p.strName, p.action);
        o.push_back(Pair("action_hash", HexStr(h.begin(), h.end())));
        o.push_back(Pair("deposit", ValueFromAmount(p.nDeposit)));
        break;
    }
    }
    return o;
}
