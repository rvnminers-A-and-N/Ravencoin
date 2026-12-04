// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Post-quantum outputs (pq_v2), the parts shared by consensus, policy, signing
// and the wallet. Specification: docs/proposals/pq-outputs.md.
//
//   output:   OP_2 <32-byte root>                     (witness version 2)
//   leaf:     TaggedHash("PQLeaf/v1", scheme || pubkey)
//   root:     leaf (one leaf), or TaggedHash("PQBranch/v1", min(a,b) || max(a,b))
//   witness:  [signature (|| hashtype), pubkey, control]
//   control:  scheme (1 byte) || sibling leaf hash (0 or 32 bytes)
//   message:  the BIP143-style digest (SIGVERSION_WITNESS_V2_PQ) of the spent
//             scriptPubKey, amount and hashtype, signed with the FIPS 204/205
//             context string "PQSig/v1/" + hex(genesis block hash)

#ifndef RAVEN_SCRIPT_PQ_H
#define RAVEN_SCRIPT_PQ_H

#include "uint256.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace pq {

//! Schemes; 0x00 and 0x03..0xff are invalid in pq_v2
static const uint8_t SCHEME_MLDSA44 = 0x01;
static const uint8_t SCHEME_SLHDSA_SHA2_128S = 0x02;

//! Witness program length and version
static const int WITNESS_VERSION = 2;
static const size_t PROGRAM_SIZE = 32;

//! Number of witness elements of a pq_v2 spend
static const size_t WITNESS_ITEMS = 3;

//! Control block: scheme byte, then zero or one sibling hash (depth 0 or 1)
static const size_t CONTROL_SIZE_LEAF = 1;
static const size_t CONTROL_SIZE_BRANCH = 33;

//! The one hashtype besides the implicit SIGHASH_ALL: SIGHASH_SINGLE|SIGHASH_ANYONECANPAY (swap offers)
static const int HASHTYPE_SINGLE_ANYONECANPAY = 0x83;

//! Verification budget in sigop cost units (the block limit is 80,000)
static const size_t SIGOPS_MLDSA44 = 2;
static const size_t SIGOPS_SLHDSA_SHA2_128S = 40;

//! Largest witness element of a pq_v2 spend (the SLH-DSA signature plus a hashtype byte)
static const size_t MAX_ELEMENT_SIZE = 8192;

//! Public key and signature sizes of a scheme; false for an unknown scheme
bool SchemeSizes(uint8_t scheme, size_t& pubkeySize, size_t& sigSize);
//! Sigop cost of verifying one signature of the scheme (0 for an unknown scheme)
size_t SchemeSigOps(uint8_t scheme);
//! Short name: "mldsa44", "slhdsa_sha2_128s"
std::string SchemeName(uint8_t scheme);

//! BIP340-style tagged hash: SHA256(SHA256(tag) || SHA256(tag) || data)
uint256 TaggedHash(const std::string& tag, const unsigned char* data, size_t len);
uint256 LeafHash(uint8_t scheme, const std::vector<unsigned char>& pubkey);
uint256 BranchHash(const uint256& a, const uint256& b);

/**
 * Set the chain's genesis block hash, which makes the signature context
 * "PQSig/v1/<hex>". Done by SelectParams; until then every verification fails.
 */
void SetChainGenesis(const uint256& genesis);
const std::string& SignatureContext();
//! The context for another genesis hash (tests: a signature from the sister chain must fail)
std::string MakeSignatureContext(const uint256& genesis);

//! Verify a signature of the scheme over the 32-byte message with the chain's context
bool VerifySignature(uint8_t scheme, const std::vector<unsigned char>& sig,
                     const std::vector<unsigned char>& pubkey, const uint256& msg);
bool VerifySignature(uint8_t scheme, const std::vector<unsigned char>& sig,
                     const std::vector<unsigned char>& pubkey, const uint256& msg, const std::string& context);

} // namespace pq

#endif // RAVEN_SCRIPT_PQ_H
