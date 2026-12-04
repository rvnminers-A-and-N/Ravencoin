// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Known-answer tests of the vendored post-quantum code against NIST ACVP
// vectors (src/test/data/pq_acvp_kat.json, src/crypto/pq/README.md).

#include "crypto/mldsa.h"
#include "crypto/slhdsa.h"
#include "test/test_raven.h"
#include "utilstrencodings.h"

#include "data/pq_acvp_kat.json.h"

#include <boost/test/unit_test.hpp>
#include <univalue.h>

namespace {

UniValue LoadKat()
{
    UniValue v;
    BOOST_REQUIRE(v.read(std::string(json_tests::pq_acvp_kat, json_tests::pq_acvp_kat + sizeof(json_tests::pq_acvp_kat))));
    return v;
}

std::vector<unsigned char> H(const UniValue& o, const std::string& key)
{
    return ParseHex(find_value(o, key).get_str());
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(pq_kat_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(mldsa44_acvp)
{
    const UniValue kat = LoadKat()["mldsa44"];
    int keygen = 0, siggen = 0, sigver = 0, emptyctx = 0;

    for (const UniValue& t : kat["keygen"].getValues()) {
        std::vector<unsigned char> seed = H(t, "seed"), pk(mldsa::PUBLICKEY_BYTES), sk(mldsa::SECRETKEY_BYTES);
        BOOST_REQUIRE(mldsa::KeyGen(pk.data(), sk.data(), seed.data()));
        BOOST_CHECK(pk == H(t, "pk"));
        BOOST_CHECK(sk == H(t, "sk"));
        keygen++;
    }

    for (const UniValue& t : kat["siggen"].getValues()) {
        std::vector<unsigned char> sk = H(t, "sk"), msg = H(t, "message"), ctx = H(t, "context"), rnd = H(t, "rnd");
        std::vector<unsigned char> sig(mldsa::SIGNATURE_BYTES);
        size_t siglen = 0;
        static const unsigned char dummy = 0;
        const unsigned char* m = msg.empty() ? &dummy : msg.data();
        if (ctx.empty()) {
            // The node always signs with a context string; the wrapper refuses an empty one
            BOOST_CHECK(!mldsa::Sign(sig.data(), &siglen, m, msg.size(), &dummy, 0, sk.data(), rnd.data()));
            emptyctx++;
            continue;
        }
        BOOST_REQUIRE(mldsa::Sign(sig.data(), &siglen, m, msg.size(), ctx.data(), ctx.size(), sk.data(), rnd.data()));
        BOOST_CHECK_EQUAL(siglen, mldsa::SIGNATURE_BYTES);
        BOOST_CHECK(sig == H(t, "signature"));
        siggen++;
    }

    for (const UniValue& t : kat["sigver"].getValues()) {
        std::vector<unsigned char> pk = H(t, "pk"), msg = H(t, "message"), ctx = H(t, "context"), sig = H(t, "signature");
        static const unsigned char dummy = 0;
        const unsigned char* m = msg.empty() ? &dummy : msg.data();
        bool expected = find_value(t, "valid").get_bool();
        if (ctx.empty()) {
            BOOST_CHECK(!mldsa::Verify(sig.data(), sig.size(), m, msg.size(), &dummy, 0, pk.data()));
            emptyctx++;
            continue;
        }
        BOOST_CHECK_EQUAL(mldsa::Verify(sig.data(), sig.size(), m, msg.size(), ctx.data(), ctx.size(), pk.data()), expected);
        sigver++;
    }
    BOOST_TEST_MESSAGE(strprintf("ML-DSA-44 ACVP: %d keygen, %d siggen, %d sigver, %d with an empty context refused", keygen, siggen, sigver, emptyctx));
    BOOST_CHECK(keygen >= 10 && siggen >= 10 && sigver >= 10);
}

BOOST_AUTO_TEST_CASE(slhdsa_sha2_128s_acvp)
{
    const UniValue kat = LoadKat()["slhdsa_sha2_128s"];
    int keygen = 0, siggen = 0, sigver = 0;

    for (const UniValue& t : kat["keygen"].getValues()) {
        std::vector<unsigned char> seed = H(t, "seed"), pk(slhdsa::PUBLICKEY_BYTES), sk(slhdsa::SECRETKEY_BYTES);
        BOOST_REQUIRE_EQUAL(seed.size(), slhdsa::SEED_BYTES);
        BOOST_REQUIRE(slhdsa::KeyGen(pk.data(), sk.data(), seed.data()));
        BOOST_CHECK(pk == H(t, "pk"));
        BOOST_CHECK(sk == H(t, "sk"));
        keygen++;
    }

    for (const UniValue& t : kat["siggen"].getValues()) {
        std::vector<unsigned char> sk = H(t, "sk"), msg = H(t, "message"), ctx = H(t, "context"), addrnd = H(t, "addrnd");
        std::vector<unsigned char> sig(slhdsa::SIGNATURE_BYTES);
        static const unsigned char dummy = 0;
        const unsigned char* m = msg.empty() ? &dummy : msg.data();
        if (ctx.empty()) {
            BOOST_CHECK(!slhdsa::Sign(sig.data(), m, msg.size(), &dummy, 0, sk.data(), nullptr));
            continue;
        }
        BOOST_REQUIRE(slhdsa::Sign(sig.data(), m, msg.size(), ctx.data(), ctx.size(), sk.data(), addrnd.empty() ? nullptr : addrnd.data()));
        BOOST_CHECK(sig == H(t, "signature"));
        siggen++;
    }

    for (const UniValue& t : kat["sigver"].getValues()) {
        std::vector<unsigned char> pk = H(t, "pk"), msg = H(t, "message"), ctx = H(t, "context"), sig = H(t, "signature");
        static const unsigned char dummy = 0;
        const unsigned char* m = msg.empty() ? &dummy : msg.data();
        bool expected = find_value(t, "valid").get_bool();
        if (ctx.empty()) {
            BOOST_CHECK(!slhdsa::Verify(sig.data(), sig.size(), m, msg.size(), &dummy, 0, pk.data()));
            continue;
        }
        BOOST_CHECK_EQUAL(slhdsa::Verify(sig.data(), sig.size(), m, msg.size(), ctx.data(), ctx.size(), pk.data()), expected);
        sigver++;
    }
    BOOST_TEST_MESSAGE(strprintf("SLH-DSA-SHA2-128s ACVP: %d keygen, %d siggen, %d sigver", keygen, siggen, sigver));
    BOOST_CHECK(keygen >= 10 && siggen >= 2 && sigver >= 10);
}

BOOST_AUTO_TEST_CASE(self_tests)
{
    BOOST_CHECK(mldsa::SelfTest());
    BOOST_CHECK(slhdsa::SelfTest());
}

BOOST_AUTO_TEST_SUITE_END()
