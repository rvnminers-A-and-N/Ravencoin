// Copyright (c) 2026 ALENOC (https://github.com/ALENOC)
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// RIP-25: ML-DSA-44 (FIPS 204) Post-Quantum Digital Signature Implementation
// Backend: the vendored mldsa-native v2.1.0 (src/crypto/pq/README.md), called
// directly instead of through liboqs. liboqs 0.16.0 takes its ML-DSA from
// mldsa-native, so keys and signatures are the same; SelfTest() checks the
// key from the all-zero seed against the hash recorded with liboqs 0.16.0.

#include "mldsa.h"

#include "crypto/sha256.h"
#include "support/cleanse.h"

#define MLD_CONFIG_FILE "mldsa_config.h"
#include "mldsa-native/mldsa/mldsa_native.h"

#include <array>
#include <cstring>

static_assert(mldsa::PUBLICKEY_BYTES == MLDSA44_PUBLICKEYBYTES, "ML-DSA-44 public key size mismatch");
static_assert(mldsa::SECRETKEY_BYTES == MLDSA44_SECRETKEYBYTES, "ML-DSA-44 secret key size mismatch");
static_assert(mldsa::SIGNATURE_BYTES == MLDSA44_BYTES, "ML-DSA-44 signature size mismatch");
static_assert(mldsa::SEED_BYTES == MLDSA_SEEDBYTES, "ML-DSA-44 seed size mismatch");
static_assert(mldsa::RND_BYTES == MLDSA_RNDBYTES, "ML-DSA-44 rnd size mismatch");

namespace {

void CleanseKeypair(unsigned char* pk, unsigned char* sk)
{
    if (pk)
        memory_cleanse(pk, mldsa::PUBLICKEY_BYTES);
    if (sk)
        memory_cleanse(sk, mldsa::SECRETKEY_BYTES);
}

/** FIPS 204 pure ML-DSA message prefix: 0x00 || len(ctx) || ctx (Algorithm 2 line 10 / Algorithm 3 line 5) */
size_t MakePrefix(unsigned char* pre, const unsigned char* context, size_t contextlen)
{
    pre[0] = 0;
    pre[1] = (unsigned char)contextlen;
    if (contextlen)
        memcpy(pre + 2, context, contextlen);
    return contextlen + 2;
}

} // namespace

namespace mldsa {

bool KeyGen(unsigned char* pk, unsigned char* sk, const unsigned char* seed)
{
    if (!pk || !sk || !seed) {
        CleanseKeypair(pk, sk);
        return false;
    }
    if (PQCP_MLDSA_NATIVE_MLDSA44_keypair_internal(pk, sk, seed) != 0) {
        CleanseKeypair(pk, sk);
        return false;
    }
    return true;
}

bool Sign(unsigned char* sig, size_t* siglen,
          const unsigned char* msg, size_t msglen,
          const unsigned char* context, size_t contextlen,
          const unsigned char* sk, const unsigned char* rnd)
{
    if (!sig || !siglen || !msg || !context || contextlen == 0 ||
        contextlen > MAX_CONTEXT_BYTES || !sk || !rnd) {
        if (siglen)
            *siglen = 0;
        return false;
    }

    unsigned char pre[2 + MAX_CONTEXT_BYTES];
    const size_t prelen = MakePrefix(pre, context, contextlen);
    const int rc = PQCP_MLDSA_NATIVE_MLDSA44_signature_internal(sig, msg, msglen, pre, prelen, rnd, sk, 0);
    if (rc != 0) {
        memory_cleanse(sig, SIGNATURE_BYTES);
        *siglen = 0;
        return false;
    }
    *siglen = SIGNATURE_BYTES;
    return true;
}

bool Verify(const unsigned char* sig, size_t siglen,
            const unsigned char* msg, size_t msglen,
            const unsigned char* context, size_t contextlen,
            const unsigned char* pk)
{
    if (!sig || !msg || !context || contextlen == 0 ||
        contextlen > MAX_CONTEXT_BYTES || !pk)
        return false;

    if (siglen != SIGNATURE_BYTES)
        return false;

    unsigned char pre[2 + MAX_CONTEXT_BYTES];
    const size_t prelen = MakePrefix(pre, context, contextlen);
    return PQCP_MLDSA_NATIVE_MLDSA44_verify_internal(sig, msg, msglen, pre, prelen, pk, 0) == 0;
}

bool SelfTest()
{
    static const unsigned char context[] = "RVN/ML-DSA-44/selftest/v1";
    static_assert(sizeof(context) - 1 <= MAX_CONTEXT_BYTES,
                  "ML-DSA self-test context is too long");
    // SHA256 of the public key from the all-zero seed, as recorded by PR #1330 with liboqs 0.16.0
    static const std::array<unsigned char, 32> expectedPublicKeyHash{{
        0xeb, 0x4e, 0x73, 0x02, 0x84, 0x21, 0x53, 0xb0,
        0xfa, 0x19, 0xe8, 0x62, 0x07, 0x39, 0xad, 0x25,
        0x8a, 0xf4, 0x92, 0x9c, 0x26, 0xdd, 0x89, 0x07,
        0x9a, 0x7e, 0xc7, 0xd4, 0x28, 0x22, 0x08, 0xe1
    }};
    static const std::array<unsigned char, 32> message{{
        0x52, 0x56, 0x4e, 0x2f, 0x4d, 0x4c, 0x2d, 0x44,
        0x53, 0x41, 0x2d, 0x34, 0x34, 0x2f, 0x73, 0x65,
        0x6c, 0x66, 0x74, 0x65, 0x73, 0x74, 0x2f, 0x76,
        0x31, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
    }};

    std::array<unsigned char, SEED_BYTES> seed{};
    std::array<unsigned char, RND_BYTES> rnd{};
    std::array<unsigned char, PUBLICKEY_BYTES> pk{};
    std::array<unsigned char, SECRETKEY_BYTES> sk{};
    std::array<unsigned char, SIGNATURE_BYTES> signature{};
    std::array<unsigned char, 32> publicKeyHash{};
    size_t signatureLength = 0;

    bool ok = KeyGen(pk.data(), sk.data(), seed.data());
    if (ok) {
        CSHA256().Write(pk.data(), pk.size()).Finalize(publicKeyHash.data());
        ok = publicKeyHash == expectedPublicKeyHash;
    }
    ok = ok && Sign(signature.data(), &signatureLength,
                    message.data(), message.size(),
                    context, sizeof(context) - 1, sk.data(), rnd.data());
    ok = ok && signatureLength == SIGNATURE_BYTES;
    ok = ok && Verify(signature.data(), signatureLength,
                      message.data(), message.size(),
                      context, sizeof(context) - 1, pk.data());
    if (ok) {
        signature[0] ^= 1;
        ok = !Verify(signature.data(), signatureLength,
                     message.data(), message.size(),
                     context, sizeof(context) - 1, pk.data());
        signature[0] ^= 1;
    }

    memory_cleanse(sk.data(), sk.size());
    memory_cleanse(signature.data(), signature.size());
    return ok;
}

} // namespace mldsa
