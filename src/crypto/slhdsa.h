// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// SLH-DSA-SHA2-128s (FIPS 205) wrapper, the backup leaf of a PQ output
// (docs/proposals/pq-outputs.md). Backend: the vendored slhdsa-c
// (src/crypto/pq/README.md). Same shape as crypto/mldsa.h: no dependency on
// the node's random number generator; callers pass seeds and randomness.

#ifndef RAVEN_CRYPTO_SLHDSA_H
#define RAVEN_CRYPTO_SLHDSA_H

#include <cstddef>
#include <cstdint>

namespace slhdsa {

static const size_t N                 = 16;    // security parameter n of SLH-DSA-SHA2-128s
static const size_t PUBLICKEY_BYTES   = 32;    // PK.seed || PK.root
static const size_t SECRETKEY_BYTES   = 64;    // SK.seed || SK.prf || PK.seed || PK.root
static const size_t SIGNATURE_BYTES   = 7856;
static const size_t SEED_BYTES        = 48;    // SK.seed || SK.prf || PK.seed (FIPS 205 Algorithm 18 inputs)
static const size_t MAX_CONTEXT_BYTES = 255;

/** Key pair from 48 seed bytes (FIPS 205 Algorithm 18, slh_keygen_internal). */
bool KeyGen(unsigned char* pk, unsigned char* sk, const unsigned char* seed);

/**
 * Sign (FIPS 205 Algorithm 22, pure SLH-DSA with a context string; empty contexts are rejected).
 * addrnd: N fresh random bytes (hedged), or nullptr for the deterministic variant.
 */
bool Sign(unsigned char* sig, const unsigned char* msg, size_t msglen,
          const unsigned char* context, size_t contextlen,
          const unsigned char* sk, const unsigned char* addrnd);

/** Verify (FIPS 205 Algorithm 24). siglen must be SIGNATURE_BYTES. */
bool Verify(const unsigned char* sig, size_t siglen, const unsigned char* msg, size_t msglen,
            const unsigned char* context, size_t contextlen, const unsigned char* pk);

/** Fixed key, sign and verify check against the vendored backend. */
bool SelfTest();

} // namespace slhdsa

#endif // RAVEN_CRYPTO_SLHDSA_H
