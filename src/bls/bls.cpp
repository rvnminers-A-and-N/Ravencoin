// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "bls/bls.h"

#include "hash.h"
#include "random.h"
#include "support/cleanse.h"
#include "utilstrencodings.h"

#include <blst.h>

#include <string.h>

std::string BLSDomainTag(BLSDomain domain)
{
    switch (domain) {
    case BLSDomain::CHAINLOCK: return "MN-CLSIG-V1_BLS_SIG_BLS12381G2_XMD:SHA-256_SSWU_RO_POP_";
    case BLSDomain::OPERATOR:  return "MN-OPERATOR-V1_BLS_SIG_BLS12381G2_XMD:SHA-256_SSWU_RO_POP_";
    case BLSDomain::POP:       return "BLS_POP_BLS12381G2_XMD:SHA-256_SSWU_RO_POP_";
    }
    return "";
}

namespace {
bool DecodeG1(const unsigned char* p, blst_p1_affine& out)
{
    if (blst_p1_uncompress(&out, p) != BLST_SUCCESS) return false;
    if (blst_p1_affine_is_inf(&out)) return false;
    return blst_p1_affine_in_g1(&out);
}

bool DecodeG2(const unsigned char* p, blst_p2_affine& out)
{
    if (blst_p2_uncompress(&out, p) != BLST_SUCCESS) return false;
    if (blst_p2_affine_is_inf(&out)) return false;
    return blst_p2_affine_in_g2(&out);
}

bool CoreVerify(const blst_p1_affine& pk, const blst_p2_affine& sig, const unsigned char* msg, size_t msgLen, const std::string& dst)
{
    return blst_core_verify_pk_in_g1(&pk, &sig, true, msg, msgLen, (const byte*)dst.data(), dst.size(), nullptr, 0) == BLST_SUCCESS;
}
} // namespace

// Public keys

CBLSPublicKey::CBLSPublicKey() : fValid(false) { data.fill(0); }

bool CBLSPublicKey::SetBytes(const unsigned char* p, size_t len)
{
    fValid = false;
    data.fill(0);
    if (len != bls::PUBLIC_KEY_SIZE) return false;
    memcpy(data.data(), p, len);
    blst_p1_affine pt;
    fValid = DecodeG1(data.data(), pt);
    return fValid;
}

bool CBLSPublicKey::SetHex(const std::string& hex)
{
    if (!IsHex(hex)) return false;
    return SetBytes(ParseHex(hex));
}

std::string CBLSPublicKey::ToString() const { return HexStr(data.begin(), data.end()); }

uint256 CBLSPublicKey::GetHash() const { return Hash(data.begin(), data.end()); }

CBLSPublicKey CBLSPublicKey::Aggregate(const std::vector<CBLSPublicKey>& keys)
{
    CBLSPublicKey ret;
    if (keys.empty()) return ret;
    blst_p1 acc;
    bool first = true;
    for (const auto& k : keys) {
        blst_p1_affine pt;
        if (!k.IsValid() || !DecodeG1(k.data.data(), pt)) return CBLSPublicKey();
        if (first) {
            blst_p1_from_affine(&acc, &pt);
            first = false;
        } else {
            blst_p1_add_or_double_affine(&acc, &acc, &pt);
        }
    }
    if (blst_p1_is_inf(&acc)) return ret;
    unsigned char out[bls::PUBLIC_KEY_SIZE];
    blst_p1_compress(out, &acc);
    ret.SetBytes(out, sizeof(out));
    return ret;
}

// Signatures

CBLSSignature::CBLSSignature() : fValid(false) { data.fill(0); }

bool CBLSSignature::SetBytes(const unsigned char* p, size_t len)
{
    fValid = false;
    data.fill(0);
    if (len != bls::SIGNATURE_SIZE) return false;
    memcpy(data.data(), p, len);
    blst_p2_affine pt;
    fValid = DecodeG2(data.data(), pt);
    return fValid;
}

bool CBLSSignature::SetHex(const std::string& hex)
{
    if (!IsHex(hex)) return false;
    return SetBytes(ParseHex(hex));
}

std::string CBLSSignature::ToString() const { return HexStr(data.begin(), data.end()); }

bool CBLSSignature::IsNull() const
{
    for (unsigned char c : data) if (c) return false;
    return true;
}

bool CBLSSignature::Verify(const CBLSPublicKey& key, const uint256& msgHash, BLSDomain domain) const
{
    if (!fValid || !key.IsValid()) return false;
    blst_p1_affine pk;
    blst_p2_affine sig;
    if (!DecodeG1(key.begin(), pk) || !DecodeG2(data.data(), sig)) return false;
    return CoreVerify(pk, sig, msgHash.begin(), msgHash.size(), BLSDomainTag(domain));
}

bool CBLSSignature::VerifySameMessage(const std::vector<CBLSPublicKey>& keys, const uint256& msgHash, BLSDomain domain) const
{
    CBLSPublicKey agg = CBLSPublicKey::Aggregate(keys);
    if (!agg.IsValid()) return false;
    return Verify(agg, msgHash, domain);
}

bool CBLSSignature::VerifyPossession(const CBLSPublicKey& key) const
{
    if (!fValid || !key.IsValid()) return false;
    blst_p1_affine pk;
    blst_p2_affine sig;
    if (!DecodeG1(key.begin(), pk) || !DecodeG2(data.data(), sig)) return false;
    return CoreVerify(pk, sig, key.begin(), bls::PUBLIC_KEY_SIZE, BLSDomainTag(BLSDomain::POP));
}

CBLSSignature CBLSSignature::Aggregate(const std::vector<CBLSSignature>& sigs)
{
    CBLSSignature ret;
    if (sigs.empty()) return ret;
    blst_p2 acc;
    bool first = true;
    for (const auto& s : sigs) {
        blst_p2_affine pt;
        if (!s.IsValid() || !DecodeG2(s.data.data(), pt)) return CBLSSignature();
        if (first) {
            blst_p2_from_affine(&acc, &pt);
            first = false;
        } else {
            blst_p2_add_or_double_affine(&acc, &acc, &pt);
        }
    }
    if (blst_p2_is_inf(&acc)) return ret;
    unsigned char out[bls::SIGNATURE_SIZE];
    blst_p2_compress(out, &acc);
    ret.SetBytes(out, sizeof(out));
    return ret;
}

// Secret keys

CBLSSecretKey::CBLSSecretKey() : fValid(false) { data.fill(0); }

CBLSSecretKey::~CBLSSecretKey() { memory_cleanse(data.data(), data.size()); }

CBLSSecretKey CBLSSecretKey::FromSeed(const unsigned char* ikm, size_t len)
{
    CBLSSecretKey ret;
    if (len < 32) return ret;
    blst_scalar sk;
    blst_keygen(&sk, ikm, len, nullptr, 0);
    unsigned char out[bls::SECRET_KEY_SIZE];
    blst_bendian_from_scalar(out, &sk);
    ret.SetBytes(out, sizeof(out));
    memory_cleanse(&sk, sizeof(sk));
    memory_cleanse(out, sizeof(out));
    return ret;
}

CBLSSecretKey CBLSSecretKey::MakeNew()
{
    unsigned char seed[32];
    GetStrongRandBytes(seed, sizeof(seed));
    CBLSSecretKey ret = FromSeed(seed, sizeof(seed));
    memory_cleanse(seed, sizeof(seed));
    return ret;
}

bool CBLSSecretKey::SetBytes(const unsigned char* p, size_t len)
{
    fValid = false;
    data.fill(0);
    if (len != bls::SECRET_KEY_SIZE) return false;
    blst_scalar sk;
    blst_scalar_from_bendian(&sk, p);
    if (blst_sk_check(&sk)) {
        memcpy(data.data(), p, len);
        fValid = true;
    }
    memory_cleanse(&sk, sizeof(sk));
    return fValid;
}

bool CBLSSecretKey::SetHex(const std::string& hex)
{
    if (!IsHex(hex)) return false;
    std::vector<unsigned char> v = ParseHex(hex);
    bool ok = SetBytes(v);
    memory_cleanse(v.data(), v.size());
    return ok;
}

std::string CBLSSecretKey::ToString() const { return HexStr(data.begin(), data.end()); }

CBLSPublicKey CBLSSecretKey::GetPublicKey() const
{
    CBLSPublicKey ret;
    if (!fValid) return ret;
    blst_scalar sk;
    blst_scalar_from_bendian(&sk, data.data());
    blst_p1 pk;
    blst_sk_to_pk_in_g1(&pk, &sk);
    memory_cleanse(&sk, sizeof(sk));
    unsigned char out[bls::PUBLIC_KEY_SIZE];
    blst_p1_compress(out, &pk);
    ret.SetBytes(out, sizeof(out));
    return ret;
}

namespace {
CBLSSignature SignBytes(const std::array<unsigned char, bls::SECRET_KEY_SIZE>& key, const unsigned char* msg, size_t len, const std::string& dst)
{
    blst_scalar sk;
    blst_scalar_from_bendian(&sk, key.data());
    blst_p2 h, sig;
    blst_hash_to_g2(&h, msg, len, (const byte*)dst.data(), dst.size(), nullptr, 0);
    blst_sign_pk_in_g1(&sig, &h, &sk);
    memory_cleanse(&sk, sizeof(sk));
    unsigned char out[bls::SIGNATURE_SIZE];
    blst_p2_compress(out, &sig);
    CBLSSignature ret;
    ret.SetBytes(out, sizeof(out));
    return ret;
}
} // namespace

CBLSSignature CBLSSecretKey::Sign(const uint256& msgHash, BLSDomain domain) const
{
    if (!fValid) return CBLSSignature();
    return SignBytes(data, msgHash.begin(), msgHash.size(), BLSDomainTag(domain));
}

CBLSSignature CBLSSecretKey::ProvePossession() const
{
    if (!fValid) return CBLSSignature();
    CBLSPublicKey pk = GetPublicKey();
    return SignBytes(data, pk.begin(), bls::PUBLIC_KEY_SIZE, BLSDomainTag(BLSDomain::POP));
}
