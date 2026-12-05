// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "bls/bls.h"
#include "streams.h"
#include "test/test_raven.h"
#include "utilstrencodings.h"
#include "version.h"

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(bls_tests, BasicTestingSetup)

namespace {
CBLSSecretKey SeedKey(unsigned char start)
{
    unsigned char ikm[32];
    for (int i = 0; i < 32; i++) ikm[i] = (unsigned char)(start + i);
    return CBLSSecretKey::FromSeed(ikm, sizeof(ikm));
}

uint256 Msg(unsigned char b)
{
    uint256 m;
    memset(m.begin(), b, m.size());
    return m;
}
} // namespace

// Fixed vectors: the same operations made directly with blst 0.3.17 (KeyGen with IKM 00..1f).
BOOST_AUTO_TEST_CASE(bls_fixed_vectors)
{
    CBLSSecretKey sk = SeedKey(0);
    BOOST_CHECK(sk.IsValid());
    BOOST_CHECK_EQUAL(sk.ToString(), "23360db7e337b0a32b264e06bc11c1b474d16f55665373de1ce93cf15ddb3456");
    CBLSPublicKey pk = sk.GetPublicKey();
    BOOST_CHECK(pk.IsValid());
    BOOST_CHECK_EQUAL(pk.ToString(), "9112a0386a2340714ba0c6d2df235377a8679c3899d03e6ef04dba7a50ef49e5a1dc93105e9374e93ed301b63487e17c");
    CBLSSignature sig = sk.Sign(Msg(0xab), BLSDomain::CHAINLOCK);
    BOOST_CHECK_EQUAL(sig.ToString(), "b330291b72ff47ed01f7032c0bbc0201bd5bec385a1f79e7bf6d568c54f9fdd8c6254c24e67f6e414d67b5f34eb64556192f7ea4c45009527c9491b6d235a5c0e27c4f4c4573ab58836ccbce6e4c1bddb04a2c30f9014536296144f0ca1cf343");
    CBLSSignature pop = sk.ProvePossession();
    BOOST_CHECK_EQUAL(pop.ToString(), "915993b4e43e717ec8079234490be46018bdc7d70e81de1bbec515844a3754cc0a387ddf825a2faa0984fa794a96b5a20da605161aa42c1d4028abeb3c52ffbf35d41bd26398e7110d0b6566e0b74b30b3431c4b821cc85a9d61ad5ffd3f9042");
    BOOST_CHECK(sig.Verify(pk, Msg(0xab), BLSDomain::CHAINLOCK));
    BOOST_CHECK(pop.VerifyPossession(pk));
}

BOOST_AUTO_TEST_CASE(bls_sign_verify_domains)
{
    CBLSSecretKey sk = SeedKey(1);
    CBLSPublicKey pk = sk.GetPublicKey();
    CBLSSignature sig = sk.Sign(Msg(1), BLSDomain::OPERATOR);
    BOOST_CHECK(sig.Verify(pk, Msg(1), BLSDomain::OPERATOR));
    // another message, another domain, another key: all fail
    BOOST_CHECK(!sig.Verify(pk, Msg(2), BLSDomain::OPERATOR));
    BOOST_CHECK(!sig.Verify(pk, Msg(1), BLSDomain::CHAINLOCK));
    BOOST_CHECK(!sig.Verify(pk, Msg(1), BLSDomain::POP));
    BOOST_CHECK(!sig.Verify(SeedKey(2).GetPublicKey(), Msg(1), BLSDomain::OPERATOR));
    // a proof of possession is not a valid possession proof for another key, and an ordinary signature is no proof
    BOOST_CHECK(!sk.ProvePossession().VerifyPossession(SeedKey(2).GetPublicKey()));
    BOOST_CHECK(!sig.VerifyPossession(pk));
    BOOST_CHECK(BLSDomainTag(BLSDomain::CHAINLOCK) != BLSDomainTag(BLSDomain::OPERATOR));
    BOOST_CHECK(BLSDomainTag(BLSDomain::POP) == "BLS_POP_BLS12381G2_XMD:SHA-256_SSWU_RO_POP_");
}

BOOST_AUTO_TEST_CASE(bls_aggregate)
{
    std::vector<CBLSPublicKey> pks;
    std::vector<CBLSSignature> sigs;
    for (unsigned char i = 0; i < 10; i++) {
        CBLSSecretKey sk = SeedKey(10 + i);
        pks.push_back(sk.GetPublicKey());
        sigs.push_back(sk.Sign(Msg(7), BLSDomain::CHAINLOCK));
    }
    CBLSSignature agg = CBLSSignature::Aggregate(sigs);
    BOOST_CHECK(agg.IsValid());
    BOOST_CHECK(agg.VerifySameMessage(pks, Msg(7), BLSDomain::CHAINLOCK));
    BOOST_CHECK(agg.Verify(CBLSPublicKey::Aggregate(pks), Msg(7), BLSDomain::CHAINLOCK));
    // a missing key or a missing signature breaks it
    std::vector<CBLSPublicKey> fewer(pks.begin(), pks.end() - 1);
    BOOST_CHECK(!agg.VerifySameMessage(fewer, Msg(7), BLSDomain::CHAINLOCK));
    std::vector<CBLSSignature> fewerSigs(sigs.begin(), sigs.end() - 1);
    BOOST_CHECK(!CBLSSignature::Aggregate(fewerSigs).VerifySameMessage(pks, Msg(7), BLSDomain::CHAINLOCK));
    BOOST_CHECK(CBLSSignature::Aggregate(fewerSigs).VerifySameMessage(fewer, Msg(7), BLSDomain::CHAINLOCK));
    // order does not matter
    std::vector<CBLSSignature> rev(sigs.rbegin(), sigs.rend());
    BOOST_CHECK(CBLSSignature::Aggregate(rev) == agg);
    // empty lists and invalid members give invalid results
    BOOST_CHECK(!CBLSSignature::Aggregate({}).IsValid());
    BOOST_CHECK(!CBLSPublicKey::Aggregate({}).IsValid());
    std::vector<CBLSSignature> withBad = sigs;
    withBad.push_back(CBLSSignature());
    BOOST_CHECK(!CBLSSignature::Aggregate(withBad).IsValid());
    BOOST_CHECK(!agg.VerifySameMessage({}, Msg(7), BLSDomain::CHAINLOCK));
}

BOOST_AUTO_TEST_CASE(bls_rogue_key_needs_pop)
{
    // The rogue key: pk_rogue = pk_attacker - pk_victim would let the attacker alone sign for {victim, rogue}.
    // Registration requires a proof of possession, which the attacker cannot make for pk_rogue; we can at least check
    // that a key from a different secret never verifies another key's proof.
    CBLSSecretKey a = SeedKey(40), b = SeedKey(41);
    BOOST_CHECK(a.ProvePossession().VerifyPossession(a.GetPublicKey()));
    BOOST_CHECK(!b.ProvePossession().VerifyPossession(a.GetPublicKey()));
    BOOST_CHECK(!CBLSSignature::Aggregate({a.ProvePossession(), b.ProvePossession()}).VerifyPossession(CBLSPublicKey::Aggregate({a.GetPublicKey(), b.GetPublicKey()})));
}

BOOST_AUTO_TEST_CASE(bls_encoding)
{
    CBLSSecretKey sk = SeedKey(3);
    CBLSPublicKey pk = sk.GetPublicKey();
    CBLSSignature sig = sk.Sign(Msg(3), BLSDomain::CHAINLOCK);

    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << pk << sig;
    BOOST_CHECK_EQUAL(ss.size(), bls::PUBLIC_KEY_SIZE + bls::SIGNATURE_SIZE);
    CBLSPublicKey pk2;
    CBLSSignature sig2;
    ss >> pk2 >> sig2;
    BOOST_CHECK(pk2 == pk && pk2.IsValid());
    BOOST_CHECK(sig2 == sig && sig2.IsValid());

    // hex round trips
    CBLSPublicKey pk3;
    BOOST_CHECK(pk3.SetHex(pk.ToString()) && pk3 == pk);
    CBLSSecretKey sk3;
    BOOST_CHECK(sk3.SetHex(sk.ToString()) && sk3.GetPublicKey() == pk);

    // wrong sizes, garbage, the identity and the zero scalar are refused
    BOOST_CHECK(!CBLSPublicKey().IsValid());
    BOOST_CHECK(!pk3.SetHex("00"));
    std::vector<unsigned char> junk(48, 0x11);
    BOOST_CHECK(!pk3.SetBytes(junk));
    std::vector<unsigned char> inf(48, 0);
    inf[0] = 0xc0; // compressed point at infinity
    BOOST_CHECK(!pk3.SetBytes(inf));
    std::vector<unsigned char> sinf(96, 0);
    sinf[0] = 0xc0;
    CBLSSignature s3;
    BOOST_CHECK(!s3.SetBytes(sinf));
    BOOST_CHECK(CBLSSignature().IsNull());
    std::vector<unsigned char> zero(32, 0), big(32, 0xff);
    BOOST_CHECK(!sk3.SetBytes(zero));
    BOOST_CHECK(!sk3.SetBytes(big)); // above the group order
    BOOST_CHECK(!CBLSSecretKey::FromSeed(zero.data(), 31).IsValid()); // seed too short

    // invalid bytes still re-serialise unchanged (consensus code checks IsValid())
    CDataStream ss2(SER_NETWORK, PROTOCOL_VERSION);
    ss2.write((const char*)junk.data(), junk.size());
    CBLSPublicKey bad;
    ss2 >> bad;
    BOOST_CHECK(!bad.IsValid());
    BOOST_CHECK(bad.ToBytes() == junk);

    // random keys differ
    BOOST_CHECK(CBLSSecretKey::MakeNew().GetPublicKey() != CBLSSecretKey::MakeNew().GetPublicKey());
}

BOOST_AUTO_TEST_SUITE_END()
