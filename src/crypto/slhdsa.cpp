// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "crypto/slhdsa.h"

#include "support/cleanse.h"

#include "slhdsa-c/slh_dsa.h"

#include <array>

namespace slhdsa {

bool KeyGen(unsigned char* pk, unsigned char* sk, const unsigned char* seed)
{
    if (!pk || !sk || !seed)
        return false;
    if (slh_keygen_internal(sk, pk, seed, seed + N, seed + 2 * N, &slh_dsa_sha2_128s) != 0) {
        memory_cleanse(sk, SECRETKEY_BYTES);
        return false;
    }
    return true;
}

bool Sign(unsigned char* sig, const unsigned char* msg, size_t msglen,
          const unsigned char* context, size_t contextlen,
          const unsigned char* sk, const unsigned char* addrnd)
{
    if (!sig || !msg || !context || contextlen == 0 || contextlen > MAX_CONTEXT_BYTES || !sk)
        return false;
    size_t n = slh_sign(sig, msg, msglen, context, contextlen, sk, addrnd, &slh_dsa_sha2_128s);
    if (n != SIGNATURE_BYTES) {
        memory_cleanse(sig, SIGNATURE_BYTES);
        return false;
    }
    return true;
}

bool Verify(const unsigned char* sig, size_t siglen, const unsigned char* msg, size_t msglen,
            const unsigned char* context, size_t contextlen, const unsigned char* pk)
{
    if (!sig || !msg || !context || contextlen == 0 || contextlen > MAX_CONTEXT_BYTES || !pk)
        return false;
    if (siglen != SIGNATURE_BYTES)
        return false;
    return slh_verify(msg, msglen, sig, siglen, context, contextlen, pk, &slh_dsa_sha2_128s) == 1;
}

bool SelfTest()
{
    static const unsigned char context[] = "PQ/SLH-DSA-SHA2-128s/selftest/v1";
    std::array<unsigned char, SEED_BYTES> seed{};
    std::array<unsigned char, PUBLICKEY_BYTES> pk{};
    std::array<unsigned char, SECRETKEY_BYTES> sk{};
    std::array<unsigned char, SIGNATURE_BYTES> sig{};
    const unsigned char msg[32] = {1};
    bool ok = KeyGen(pk.data(), sk.data(), seed.data());
    ok = ok && Sign(sig.data(), msg, sizeof(msg), context, sizeof(context) - 1, sk.data(), nullptr);
    ok = ok && Verify(sig.data(), sig.size(), msg, sizeof(msg), context, sizeof(context) - 1, pk.data());
    if (ok) {
        sig[100] ^= 1;
        ok = !Verify(sig.data(), sig.size(), msg, sizeof(msg), context, sizeof(context) - 1, pk.data());
    }
    memory_cleanse(sk.data(), sk.size());
    return ok;
}

} // namespace slhdsa
