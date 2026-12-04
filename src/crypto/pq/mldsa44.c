// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// The vendored mldsa-native as one translation unit, with mldsa_config.h.
#define MLD_CONFIG_FILE "mldsa_config.h" /* src/crypto/pq is on the include path */
#include "mldsa-native/mldsa/mldsa_native.c"
