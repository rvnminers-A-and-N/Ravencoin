// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "script/pq.h"

#include "crypto/mldsa.h"
#include "crypto/sha256.h"
#include "crypto/slhdsa.h"

#include <algorithm>

namespace pq {

namespace {
std::string g_context;
}

bool SchemeSizes(uint8_t scheme, size_t& pubkeySize, size_t& sigSize)
{
    switch (scheme) {
    case SCHEME_MLDSA44:
        pubkeySize = mldsa::PUBLICKEY_BYTES;
        sigSize = mldsa::SIGNATURE_BYTES;
        return true;
    case SCHEME_SLHDSA_SHA2_128S:
        pubkeySize = slhdsa::PUBLICKEY_BYTES;
        sigSize = slhdsa::SIGNATURE_BYTES;
        return true;
    default:
        return false;
    }
}

size_t SchemeSigOps(uint8_t scheme)
{
    switch (scheme) {
    case SCHEME_MLDSA44: return SIGOPS_MLDSA44;
    case SCHEME_SLHDSA_SHA2_128S: return SIGOPS_SLHDSA_SHA2_128S;
    default: return 0;
    }
}

std::string SchemeName(uint8_t scheme)
{
    switch (scheme) {
    case SCHEME_MLDSA44: return "mldsa44";
    case SCHEME_SLHDSA_SHA2_128S: return "slhdsa_sha2_128s";
    default: return "unknown";
    }
}

uint256 TaggedHash(const std::string& tag, const unsigned char* data, size_t len)
{
    uint256 tagHash;
    CSHA256().Write((const unsigned char*)tag.data(), tag.size()).Finalize(tagHash.begin());
    uint256 out;
    CSHA256().Write(tagHash.begin(), 32).Write(tagHash.begin(), 32).Write(data, len).Finalize(out.begin());
    return out;
}

uint256 LeafHash(uint8_t scheme, const std::vector<unsigned char>& pubkey)
{
    std::vector<unsigned char> data;
    data.reserve(1 + pubkey.size());
    data.push_back(scheme);
    data.insert(data.end(), pubkey.begin(), pubkey.end());
    return TaggedHash("PQLeaf/v1", data.data(), data.size());
}

uint256 BranchHash(const uint256& a, const uint256& b)
{
    unsigned char data[64];
    const uint256& lo = std::min(a, b);
    const uint256& hi = std::max(a, b);
    std::copy(lo.begin(), lo.end(), data);
    std::copy(hi.begin(), hi.end(), data + 32);
    return TaggedHash("PQBranch/v1", data, sizeof(data));
}

std::string MakeSignatureContext(const uint256& genesis)
{
    return "PQSig/v1/" + genesis.GetHex();
}

void SetChainGenesis(const uint256& genesis)
{
    g_context = MakeSignatureContext(genesis);
}

const std::string& SignatureContext()
{
    return g_context;
}

bool VerifySignature(uint8_t scheme, const std::vector<unsigned char>& sig,
                     const std::vector<unsigned char>& pubkey, const uint256& msg, const std::string& context)
{
    if (context.empty())
        return false;
    const unsigned char* ctx = (const unsigned char*)context.data();
    switch (scheme) {
    case SCHEME_MLDSA44:
        return pubkey.size() == mldsa::PUBLICKEY_BYTES &&
               mldsa::Verify(sig.data(), sig.size(), msg.begin(), 32, ctx, context.size(), pubkey.data());
    case SCHEME_SLHDSA_SHA2_128S:
        return pubkey.size() == slhdsa::PUBLICKEY_BYTES &&
               slhdsa::Verify(sig.data(), sig.size(), msg.begin(), 32, ctx, context.size(), pubkey.data());
    default:
        return false;
    }
}

bool VerifySignature(uint8_t scheme, const std::vector<unsigned char>& sig,
                     const std::vector<unsigned char>& pubkey, const uint256& msg)
{
    return VerifySignature(scheme, sig, pubkey, msg, g_context);
}

} // namespace pq
