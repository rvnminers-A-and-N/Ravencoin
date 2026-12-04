// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Build configuration for the vendored mldsa-native (see README.md here).
// Included by mldsa-native through MLD_CONFIG_FILE.

#ifndef RAVEN_CRYPTO_PQ_MLDSA_CONFIG_H
#define RAVEN_CRYPTO_PQ_MLDSA_CONFIG_H

// ML-DSA-44 only
#define MLD_CONFIG_PARAMETER_SET 44
#define MLD_CONFIG_NAMESPACE_PREFIX PQCP_MLDSA_NATIVE_MLDSA44

// One translation unit (mldsa44.c); internal functions stay static
#define MLD_CONFIG_INTERNAL_API_QUALIFIER static

// The node passes its own randomness (hedged signing) and key seeds, so the
// library needs no randombytes()
#define MLD_CONFIG_NO_RANDOMIZED_API

// Portable C only: the same code path on every CPU. MLD_CONFIG_USE_NATIVE_BACKEND_*
// stay undefined.

#endif // RAVEN_CRYPTO_PQ_MLDSA_CONFIG_H
