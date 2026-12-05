// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "evo/deterministicmns.h"
#include "llmq/chainlocks.h"
#include "evo/cbchainlock.h"
#include "primitives/block.h"
#include "streams.h"
#include "test/test_raven.h"
#include "version.h"

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(chainlocks_tests, BasicTestingSetup)

namespace {
struct Set {
    std::vector<CDeterministicMN> members;
    std::vector<CBLSSecretKey> keys;
};

Set MakeSet(int n)
{
    Set s;
    for (int i = 0; i < n; i++) {
        CBLSSecretKey sk = CBLSSecretKey::MakeNew();
        CDeterministicMN mn;
        mn.proTxHash = uint256S(strprintf("%x", i + 1));
        mn.state.pubKeyOperator = sk.GetPublicKey();
        s.members.push_back(mn);
        s.keys.push_back(sk);
    }
    return s;
}

CChainLockSig Sign(const Set& s, const std::vector<int>& who, int32_t nHeight, const uint256& block, const uint256& base)
{
    CChainLockSig clsig;
    clsig.nHeight = nHeight;
    clsig.blockHash = block;
    clsig.baseBlockHash = base;
    clsig.signers.assign(s.members.size(), false);
    std::vector<CBLSSignature> sigs;
    for (int i : who) {
        clsig.signers[i] = true;
        sigs.push_back(s.keys[i].Sign(ChainLockSignHash(nHeight, block, base), BLSDomain::CHAINLOCK));
    }
    clsig.sig = CBLSSignature::Aggregate(sigs);
    return clsig;
}
} // namespace

BOOST_AUTO_TEST_CASE(quorum_threshold)
{
    // more than 60%
    BOOST_CHECK(!ChainLockQuorumReached(3, 5));
    BOOST_CHECK(ChainLockQuorumReached(4, 5));
    BOOST_CHECK(!ChainLockQuorumReached(6, 10));
    BOOST_CHECK(ChainLockQuorumReached(7, 10));
    BOOST_CHECK(ChainLockQuorumReached(1, 1));
    BOOST_CHECK(!ChainLockQuorumReached(0, 0));
    BOOST_CHECK(!ChainLockQuorumReached(240, 400));
    BOOST_CHECK(ChainLockQuorumReached(241, 400));
}

BOOST_AUTO_TEST_CASE(clsig_encoding)
{
    Set s = MakeSet(10);
    CChainLockSig clsig = Sign(s, {0, 2, 3, 5, 7, 8, 9}, 30, uint256S("aa"), uint256S("bb"));
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << clsig;
    // height, two hashes, compact size 10, two bitmap bytes, signature
    BOOST_CHECK_EQUAL(ss.size(), 4U + 32 + 32 + 1 + 2 + 96);
    CChainLockSig back;
    ss >> back;
    BOOST_CHECK(back.signers == clsig.signers);
    BOOST_CHECK(back.GetHash() == clsig.GetHash());
    BOOST_CHECK_EQUAL(back.CountSigners(), 7U);

    // non-zero padding bits and oversized bitmaps are refused
    CDataStream bad(SER_NETWORK, PROTOCOL_VERSION);
    bad << clsig;
    std::vector<unsigned char> raw(bad.begin(), bad.end());
    raw[4 + 32 + 32 + 1 + 1] |= 0x80; // bit 15 of a 10 bit map
    CDataStream bad2(raw, SER_NETWORK, PROTOCOL_VERSION);
    CChainLockSig x;
    BOOST_CHECK_THROW(bad2 >> x, std::ios_base::failure);
    CDataStream big(SER_NETWORK, PROTOCOL_VERSION);
    big << int32_t(1) << uint256() << uint256();
    WriteCompactSize(big, 401);
    BOOST_CHECK_THROW(big >> x, std::ios_base::failure);
}

BOOST_AUTO_TEST_CASE(clsig_verify)
{
    Set s = MakeSet(10);
    uint256 block = uint256S("aa"), base = uint256S("bb");
    std::string reason;
    CChainLockSig good = Sign(s, {0, 1, 2, 3, 4, 5, 6}, 30, block, base);
    BOOST_CHECK(VerifyChainLockSig(good, s.members, 1, reason));
    BOOST_CHECK(!VerifyChainLockSig(good, s.members, 11, reason));
    BOOST_CHECK_EQUAL(reason, "set-too-small");

    CChainLockSig few = Sign(s, {0, 1, 2, 3, 4, 5}, 30, block, base);
    BOOST_CHECK(!VerifyChainLockSig(few, s.members, 1, reason));
    BOOST_CHECK_EQUAL(reason, "too-few-signers");

    // a bit claimed without its signature, another block, another height, another base
    CChainLockSig lie = good;
    lie.signers[9] = true;
    BOOST_CHECK(!VerifyChainLockSig(lie, s.members, 1, reason));
    BOOST_CHECK_EQUAL(reason, "bad-sig");
    CChainLockSig other = good;
    other.blockHash = uint256S("ab");
    BOOST_CHECK(!VerifyChainLockSig(other, s.members, 1, reason));
    other = good;
    other.nHeight = 31;
    BOOST_CHECK(!VerifyChainLockSig(other, s.members, 1, reason));
    other = good;
    other.baseBlockHash = uint256S("bc");
    BOOST_CHECK(!VerifyChainLockSig(other, s.members, 1, reason));

    // the bitmap must cover the set exactly
    CChainLockSig shortMap = good;
    shortMap.signers.pop_back();
    BOOST_CHECK(!VerifyChainLockSig(shortMap, s.members, 1, reason));
    BOOST_CHECK_EQUAL(reason, "bad-bitmap-size");

    // signatures in another domain do not count
    CChainLockSig wrongDomain = good;
    std::vector<CBLSSignature> sigs;
    for (int i = 0; i < 7; i++) sigs.push_back(s.keys[i].Sign(ChainLockSignHash(30, block, base), BLSDomain::OPERATOR));
    wrongDomain.sig = CBLSSignature::Aggregate(sigs);
    BOOST_CHECK(!VerifyChainLockSig(wrongDomain, s.members, 1, reason));

    BOOST_CHECK(ChainLockSignHash(30, block, base) != ChainLockSignHash(30, base, block));
}

BOOST_AUTO_TEST_CASE(coinbase_chainlock_encoding)
{
    Set s = MakeSet(5);
    CChainLockSig clsig = Sign(s, {0, 1, 2, 3}, 30, uint256S("aa"), uint256S("bb"));
    CMutableTransaction cb;
    cb.vin.resize(1);
    cb.vout.resize(1);
    CBlock block;
    block.vtx.push_back(MakeTransactionRef(cb));
    CChainLockSig found;
    BOOST_CHECK_EQUAL(FindCoinbaseChainLock(block, found), 0);

    cb.vout.emplace_back(0, MakeCoinbaseChainLockScript(clsig));
    block.vtx[0] = MakeTransactionRef(cb);
    BOOST_CHECK_EQUAL(FindCoinbaseChainLock(block, found), 1);
    BOOST_CHECK(found.GetHash() == clsig.GetHash());

    // two are refused
    CMutableTransaction two = cb;
    two.vout.emplace_back(0, MakeCoinbaseChainLockScript(clsig));
    block.vtx[0] = MakeTransactionRef(two);
    BOOST_CHECK_EQUAL(FindCoinbaseChainLock(block, found), -1);

    // trailing bytes and truncated encodings are refused
    CScript script = MakeCoinbaseChainLockScript(clsig);
    std::vector<unsigned char> data(script.begin() + 3, script.end()); // OP_RETURN OP_PUSHDATA1 len
    std::vector<unsigned char> longer = data;
    longer.push_back(0);
    CMutableTransaction bad = cb;
    bad.vout[1].scriptPubKey = CScript() << OP_RETURN << longer;
    block.vtx[0] = MakeTransactionRef(bad);
    BOOST_CHECK_EQUAL(FindCoinbaseChainLock(block, found), -1);
    std::vector<unsigned char> shorter(data.begin(), data.end() - 1);
    bad.vout[1].scriptPubKey = CScript() << OP_RETURN << shorter;
    block.vtx[0] = MakeTransactionRef(bad);
    BOOST_CHECK_EQUAL(FindCoinbaseChainLock(block, found), -1);

    // an OP_RETURN with other data is ignored
    bad.vout[1].scriptPubKey = CScript() << OP_RETURN << std::vector<unsigned char>{'c', 'l', 's', 'x', 1};
    block.vtx[0] = MakeTransactionRef(bad);
    BOOST_CHECK_EQUAL(FindCoinbaseChainLock(block, found), 0);
}

BOOST_AUTO_TEST_SUITE_END()
