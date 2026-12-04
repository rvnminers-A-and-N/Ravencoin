// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// pq_v2 outputs (docs/proposals/pq-outputs.md): leaves, roots, addresses,
// key derivation, signatures and the interpreter, against the vectors shared
// by Ravencoin and Evrmore (src/test/data/pq_vectors.json).
//
// PQ_VECTORS_OUT=<file> test_raven --run_test=pq_script_tests/generate_vectors
// writes the vectors again (deterministic: ML-DSA with rnd = 0, SLH-DSA without
// added randomness).

#include "assets/assets.h"
#include "base58.h"
#include "bech32.h"
#include "chainparams.h"
#include "core_io.h"
#include "consensus/validation.h"
#include "crypto/mldsa.h"
#include "crypto/sha256.h"
#include "crypto/slhdsa.h"
#include "hash.h"
#include "keystore.h"
#include "policy/policy.h"
#include "pqkey.h"
#include "random.h"
#include "script/interpreter.h"
#include "script/pq.h"
#include "script/script_error.h"
#include "script/sign.h"
#include "script/standard.h"
#include "test/test_raven.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/pqderivation.h"

#include "data/pq_vectors.json.h"

#include <boost/test/unit_test.hpp>
#include <univalue.h>

#include <fstream>

namespace {

struct PQNetwork {
    const char* chain;
    const char* name;
    const char* genesis;
    const char* hrp;
};

// Both chains, every network: the HRPs and genesis hashes the vectors use
const PQNetwork NETWORKS[] = {
    {"ravencoin", "main", "0000006b444bc2f2ffe627be9d9e7e7a0730000870ef6eb6da46c8eae389df90", "rvn"},
    {"ravencoin", "test", "000000ecfc5e6324a079542221d00e10362bdc894d56500c414060eea8a3ad5a", "trvn"},
    {"ravencoin", "regtest", "0b2c703dc93bb63a36c4e33b85be4855ddbca2ac951a7a0a29b8de0408200a3c", "rcrt"},
    {"ravencoin", "devnet", "0000ce592b3f3c7fd11e100890a824d62a78fff03e667b1b1c6ad78b28497f76", "rdev"},
    {"evrmore", "main", "0000007b11d0481b2420a7c656ef76775d54ab5b29ee7ea250bc768535693b05", "evr"},
    {"evrmore", "test", "00000044bc03f8460e64bc07b080f4929b1cb96fda46b8bd806e57bfb9db82f4", "tevr"},
    {"evrmore", "regtest", "5177b521d358ee45b83abbe2597a01511846c1bb3c08c14dc762a4649a7d2fc9", "ecrt"},
    {"evrmore", "devnet", "0000215c7586b38ea18a559a3e7e7f237c02a982e30d29abbf340e78efb3ee0f", "edev"},
};

std::string Hex(const std::vector<unsigned char>& v) { return HexStr(v.begin(), v.end()); }
std::string Hex(const uint256& h) { return HexStr(h.begin(), h.end()); }
std::string Sha256Hex(const std::vector<unsigned char>& v)
{
    uint256 h;
    CSHA256().Write(v.data(), v.size()).Finalize(h.begin());
    return Hex(h);
}

std::string EncodePQ(const std::string& hrp, const uint256& program)
{
    std::vector<uint8_t> data5 = {2};
    int acc = 0, bits = 0;
    for (unsigned char c : program) {
        acc = ((acc << 8) | c) & 0xfff;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            data5.push_back((acc >> bits) & 31);
        }
    }
    if (bits)
        data5.push_back((acc << (5 - bits)) & 31);
    return bech32::Encode(bech32::BECH32M, hrp, data5);
}

/** A two-leaf output from fixed seeds */
struct TestOutput {
    std::vector<unsigned char> mlSeed, slhSeed;
    std::vector<unsigned char> mlPub, mlSec, slhPub, slhSec;
    uint256 leafMl, leafSlh, root;

    explicit TestOutput(unsigned char tag)
    {
        mlSeed.assign(mldsa::SEED_BYTES, tag);
        slhSeed.assign(slhdsa::SEED_BYTES, (unsigned char)(tag ^ 0x5a));
        mlPub.resize(mldsa::PUBLICKEY_BYTES);
        mlSec.resize(mldsa::SECRETKEY_BYTES);
        slhPub.resize(slhdsa::PUBLICKEY_BYTES);
        slhSec.resize(slhdsa::SECRETKEY_BYTES);
        BOOST_REQUIRE(mldsa::KeyGen(mlPub.data(), mlSec.data(), mlSeed.data()));
        BOOST_REQUIRE(slhdsa::KeyGen(slhPub.data(), slhSec.data(), slhSeed.data()));
        leafMl = pq::LeafHash(pq::SCHEME_MLDSA44, mlPub);
        leafSlh = pq::LeafHash(pq::SCHEME_SLHDSA_SHA2_128S, slhPub);
        root = pq::BranchHash(leafMl, leafSlh);
    }

    std::vector<unsigned char> SignMl(const uint256& msg, const std::string& context, bool fDeterministic = true) const
    {
        std::vector<unsigned char> sig(mldsa::SIGNATURE_BYTES);
        std::vector<unsigned char> rnd(mldsa::RND_BYTES, 0);
        if (!fDeterministic)
            GetStrongRandBytes(rnd.data(), rnd.size());
        size_t len = 0;
        BOOST_REQUIRE(mldsa::Sign(sig.data(), &len, msg.begin(), 32, (const unsigned char*)context.data(), context.size(), mlSec.data(), rnd.data()));
        return sig;
    }

    std::vector<unsigned char> SignSlh(const uint256& msg, const std::string& context) const
    {
        std::vector<unsigned char> sig(slhdsa::SIGNATURE_BYTES);
        BOOST_REQUIRE(slhdsa::Sign(sig.data(), msg.begin(), 32, (const unsigned char*)context.data(), context.size(), slhSec.data(), nullptr));
        return sig;
    }
};

/** Keystore that signs with a TestOutput, like the wallet does */
class PQTestKeyStore : public CBasicKeyStore
{
public:
    const TestOutput& out;
    bool fBackup = false;
    explicit PQTestKeyStore(const TestOutput& o) : out(o) {}

    bool HavePQProgram(const uint256& program) const override { return program == out.root; }
    bool SignPQ(const uint256& program, const uint256& msg, std::vector<std::vector<unsigned char> >& stack) const override
    {
        if (program != out.root)
            return false;
        std::vector<unsigned char> control;
        stack.clear();
        if (!fBackup) {
            stack.push_back(out.SignMl(msg, pq::SignatureContext(), false));
            stack.push_back(out.mlPub);
            control.push_back(pq::SCHEME_MLDSA44);
            control.insert(control.end(), out.leafSlh.begin(), out.leafSlh.end());
        } else {
            stack.push_back(out.SignSlh(msg, pq::SignatureContext()));
            stack.push_back(out.slhPub);
            control.push_back(pq::SCHEME_SLHDSA_SHA2_128S);
            control.insert(control.end(), out.leafMl.begin(), out.leafMl.end());
        }
        stack.push_back(control);
        return true;
    }
};

CMutableTransaction Credit(const CScript& spk, CAmount nValue)
{
    CMutableTransaction tx;
    tx.nVersion = 1;
    tx.vin.resize(1);
    tx.vin[0].prevout.SetNull();
    tx.vin[0].scriptSig = CScript() << CScriptNum(0) << CScriptNum(0);
    tx.vout.resize(1);
    tx.vout[0].scriptPubKey = spk;
    tx.vout[0].nValue = nValue;
    return tx;
}

CMutableTransaction Spend(const CMutableTransaction& credit)
{
    CMutableTransaction tx;
    tx.nVersion = 1;
    tx.vin.resize(1);
    tx.vin[0].prevout = COutPoint(credit.GetHash(), 0);
    tx.vout.resize(1);
    tx.vout[0].scriptPubKey = CScript() << OP_TRUE;
    tx.vout[0].nValue = credit.vout[0].nValue - 1000;
    return tx;
}

const unsigned int PQ_FLAGS = SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_PQ_V2;

ScriptError Verify(const CMutableTransaction& tx, const CScript& spk, CAmount nValue, unsigned int flags)
{
    ScriptError err;
    CTransaction txc(tx);
    PrecomputedTransactionData txdata(txc);
    VerifyScript(tx.vin[0].scriptSig, spk, &tx.vin[0].scriptWitness, flags,
                 TransactionSignatureChecker(&txc, 0, nValue, txdata), &err);
    return err;
}

std::string PQErrorName(ScriptError err)
{
    switch (err) {
    case SCRIPT_ERR_OK: return "OK";
    case SCRIPT_ERR_PQ_WITNESS_STACK: return "PQ_WITNESS_STACK";
    case SCRIPT_ERR_PQ_CONTROL: return "PQ_CONTROL";
    case SCRIPT_ERR_PQ_SCHEME: return "PQ_SCHEME";
    case SCRIPT_ERR_PQ_PUBKEY_SIZE: return "PQ_PUBKEY_SIZE";
    case SCRIPT_ERR_PQ_SIG_SIZE: return "PQ_SIG_SIZE";
    case SCRIPT_ERR_PQ_HASHTYPE: return "PQ_HASHTYPE";
    case SCRIPT_ERR_PQ_PROGRAM_MISMATCH: return "PQ_PROGRAM_MISMATCH";
    case SCRIPT_ERR_PQ_SIG: return "PQ_SIG";
    default: return ScriptErrorString(err);
    }
}

UniValue LoadVectors()
{
    UniValue v;
    BOOST_REQUIRE(v.read(std::string(json_tests::pq_vectors, json_tests::pq_vectors + sizeof(json_tests::pq_vectors))));
    return v;
}

const char* WALLET_SEED_HEX = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
                              "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f";

/** The vectors, computed here; generate_vectors writes them and vectors_match compares */
UniValue ComputeVectors()
{
    UniValue root(UniValue::VOBJ);
    root.push_back(Pair("_comment", "pq_v2 vectors shared by Ravencoin and Evrmore (docs/proposals/pq-outputs.md). "
                                    "Generated by src/test/pq_script_tests.cpp (generate_vectors); both chains check them in vectors_match."));
    UniValue tags(UniValue::VOBJ);
    tags.push_back(Pair("leaf", "PQLeaf/v1"));
    tags.push_back(Pair("branch", "PQBranch/v1"));
    tags.push_back(Pair("context_prefix", "PQSig/v1/"));
    root.push_back(Pair("tags", tags));

    UniValue nets(UniValue::VARR);
    for (const PQNetwork& n : NETWORKS) {
        UniValue o(UniValue::VOBJ);
        o.push_back(Pair("chain", n.chain));
        o.push_back(Pair("network", n.name));
        o.push_back(Pair("genesis", n.genesis));
        o.push_back(Pair("hrp", n.hrp));
        o.push_back(Pair("context", pq::MakeSignatureContext(uint256S(n.genesis))));
        nets.push_back(o);
    }
    root.push_back(Pair("networks", nets));

    // Outputs from fixed leaf seeds
    UniValue outputs(UniValue::VARR);
    const uint256 msg = uint256S("5051537461676d65737361676500000000000000000000000000000000000001");
    for (unsigned char tag : {0x01, 0x02, 0x80}) {
        TestOutput t(tag);
        UniValue o(UniValue::VOBJ);
        o.push_back(Pair("mldsa_seed", Hex(t.mlSeed)));
        o.push_back(Pair("slhdsa_seed", Hex(t.slhSeed)));
        o.push_back(Pair("mldsa_pubkey_sha256", Sha256Hex(t.mlPub)));
        o.push_back(Pair("slhdsa_pubkey", Hex(t.slhPub)));
        o.push_back(Pair("leaf_mldsa", Hex(t.leafMl)));
        o.push_back(Pair("leaf_slhdsa", Hex(t.leafSlh)));
        o.push_back(Pair("root", Hex(t.root)));
        CScript spk = GetScriptForWitnessV2PQ(t.root);
        o.push_back(Pair("script", HexStr(spk.begin(), spk.end())));
        const uint160 h160 = Hash160(spk);
        o.push_back(Pair("p2sh_hash160", Hex(std::vector<unsigned char>(h160.begin(), h160.end()))));
        UniValue addrs(UniValue::VOBJ);
        for (const PQNetwork& n : NETWORKS)
            addrs.push_back(Pair(n.hrp, EncodePQ(n.hrp, t.root)));
        o.push_back(Pair("addresses", addrs));
        UniValue single(UniValue::VOBJ);
        single.push_back(Pair("root_mldsa_only", Hex(t.leafMl)));
        o.push_back(Pair("single_leaf", single));
        // Deterministic signatures of a fixed message under each main-net context
        UniValue sigs(UniValue::VOBJ);
        for (const PQNetwork& n : NETWORKS) {
            if (std::string(n.name) != "main")
                continue;
            const std::string ctx = pq::MakeSignatureContext(uint256S(n.genesis));
            UniValue s(UniValue::VOBJ);
            s.push_back(Pair("mldsa_sig_sha256", Sha256Hex(t.SignMl(msg, ctx))));
            if (tag == 0x01)
                s.push_back(Pair("slhdsa_sig_sha256", Sha256Hex(t.SignSlh(msg, ctx))));
            sigs.push_back(Pair(n.chain, s));
        }
        o.push_back(Pair("message", Hex(msg)));
        o.push_back(Pair("signatures", sigs));
        outputs.push_back(o);
    }
    root.push_back(Pair("outputs", outputs));

    // HD derivation (wallet section 7): BIP32 path, then the per-scheme seed
    UniValue deriv(UniValue::VARR);
    std::vector<unsigned char> walletSeed = ParseHex(WALLET_SEED_HEX);
    for (uint32_t coinType : {175u, 1u}) {
        for (uint32_t index : {0u, 1u, 7u}) {
            SecureVector ml, slh;
            BOOST_REQUIRE(pqderivation::DeriveSeed(walletSeed.data(), walletSeed.size(), coinType, index, ml));
            BOOST_REQUIRE(pqderivation::DeriveSlhSeed(walletSeed.data(), walletSeed.size(), coinType, index, slh));
            std::vector<unsigned char> mlPub(mldsa::PUBLICKEY_BYTES), mlSec(mldsa::SECRETKEY_BYTES);
            std::vector<unsigned char> slhPub(slhdsa::PUBLICKEY_BYTES), slhSec(slhdsa::SECRETKEY_BYTES);
            BOOST_REQUIRE(mldsa::KeyGen(mlPub.data(), mlSec.data(), ml.data()));
            BOOST_REQUIRE(slhdsa::KeyGen(slhPub.data(), slhSec.data(), slh.data()));
            uint256 r = pq::BranchHash(pq::LeafHash(pq::SCHEME_MLDSA44, mlPub), pq::LeafHash(pq::SCHEME_SLHDSA_SHA2_128S, slhPub));
            UniValue o(UniValue::VOBJ);
            o.push_back(Pair("wallet_seed", WALLET_SEED_HEX));
            o.push_back(Pair("coin_type", (int64_t)coinType));
            o.push_back(Pair("index", (int64_t)index));
            o.push_back(Pair("mldsa_path", pqderivation::GetKeypath(coinType, index)));
            o.push_back(Pair("slhdsa_path", pqderivation::GetSlhKeypath(coinType, index)));
            o.push_back(Pair("mldsa_seed", HexStr(ml.begin(), ml.end())));
            o.push_back(Pair("slhdsa_seed", HexStr(slh.begin(), slh.end())));
            o.push_back(Pair("root", Hex(r)));
            deriv.push_back(o);
        }
    }
    root.push_back(Pair("derivation", deriv));

    // Addresses that must not decode as pq_v2 (checked on the chain's regtest HRP)
    UniValue bad(UniValue::VARR);
    TestOutput t(0x01);
    std::vector<uint8_t> data5 = {2};
    {
        std::string good = EncodePQ("rcrt", t.root);
        bech32::DecodeResult d = bech32::Decode(good);
        data5 = d.data;
    }
    auto addbad = [&](const std::string& why, const std::string& hrp, bech32::Encoding enc, std::vector<uint8_t> d) {
        UniValue o(UniValue::VOBJ);
        o.push_back(Pair("why", why));
        o.push_back(Pair("hrp", hrp));
        o.push_back(Pair("address", bech32::Encode(enc, hrp, d)));
        bad.push_back(o);
    };
    addbad("bech32 checksum instead of bech32m", "rcrt", bech32::BECH32, data5);
    std::vector<uint8_t> v1 = data5; v1[0] = 1;
    addbad("witness version 1", "rcrt", bech32::BECH32M, v1);
    std::vector<uint8_t> shortp(data5.begin(), data5.end() - 4);
    addbad("program shorter than 32 bytes", "rcrt", bech32::BECH32M, shortp);
    root.push_back(Pair("invalid_addresses", bad));

    // Witness changes that must fail, with the script error
    UniValue mut(UniValue::VARR);
    const char* cases[][2] = {
        {"flip a signature byte", "PQ_SIG"},
        {"signature one byte short", "PQ_SIG_SIZE"},
        {"explicit SIGHASH_ALL byte", "PQ_HASHTYPE"},
        {"SIGHASH_NONE byte", "PQ_HASHTYPE"},
        {"public key one byte short", "PQ_PUBKEY_SIZE"},
        {"scheme 0x03", "PQ_SCHEME"},
        {"scheme 0x00", "PQ_SCHEME"},
        {"control 2 bytes", "PQ_CONTROL"},
        {"control without sibling (two-leaf output)", "PQ_PROGRAM_MISMATCH"},
        {"wrong sibling", "PQ_PROGRAM_MISMATCH"},
        {"public key of another output", "PQ_PROGRAM_MISMATCH"},
        {"four witness items", "PQ_WITNESS_STACK"},
        {"two witness items", "PQ_WITNESS_STACK"},
        {"signed under the sister chain's context", "PQ_SIG"},
        {"signed for another amount", "PQ_SIG"},
        {"ML-DSA signature with the SLH-DSA scheme byte", "PQ_PUBKEY_SIZE"},
    };
    for (auto& c : cases) {
        UniValue o(UniValue::VOBJ);
        o.push_back(Pair("case", c[0]));
        o.push_back(Pair("error", c[1]));
        mut.push_back(o);
    }
    root.push_back(Pair("invalid_spends", mut));
    return root;
}

/** Apply a named change to a valid ML-DSA spend (witness of a two-leaf output) */
void Mutate(const std::string& name, const TestOutput& t, const TestOutput& other, CMutableTransaction& tx, const CScript& spk, CAmount nValue)
{
    std::vector<std::vector<unsigned char> >& st = tx.vin[0].scriptWitness.stack;
    if (name == "flip a signature byte") st[0][17] ^= 1;
    else if (name == "signature one byte short") st[0].pop_back();
    else if (name == "explicit SIGHASH_ALL byte") st[0].push_back(SIGHASH_ALL);
    else if (name == "SIGHASH_NONE byte") st[0].push_back(SIGHASH_NONE);
    else if (name == "public key one byte short") st[1].pop_back();
    else if (name == "scheme 0x03") st[2][0] = 0x03;
    else if (name == "scheme 0x00") st[2][0] = 0x00;
    else if (name == "control 2 bytes") st[2].resize(2);
    else if (name == "control without sibling (two-leaf output)") st[2].resize(1);
    else if (name == "wrong sibling") st[2][5] ^= 1;
    else if (name == "public key of another output") st[1] = other.mlPub;
    else if (name == "four witness items") st.push_back(std::vector<unsigned char>());
    else if (name == "two witness items") st.pop_back();
    else if (name == "signed under the sister chain's context" || name == "signed for another amount") {
        bool fAmount = name == "signed for another amount";
        std::string ctx = pq::SignatureContext();
        if (!fAmount) {
            // The sister chain's main-net context
            const std::string rvn = pq::MakeSignatureContext(uint256S(NETWORKS[0].genesis));
            ctx = (ctx == rvn) ? pq::MakeSignatureContext(uint256S(NETWORKS[4].genesis)) : rvn;
        }
        uint256 sighash = SignatureHash(spk, CTransaction(tx), 0, SIGHASH_ALL, fAmount ? nValue + 1 : nValue, SIGVERSION_WITNESS_V2_PQ);
        st[0] = t.SignMl(sighash, ctx);
    }
    else if (name == "ML-DSA signature with the SLH-DSA scheme byte") st[2][0] = pq::SCHEME_SLHDSA_SHA2_128S;
    else BOOST_ERROR("unknown case " + name);
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(pq_script_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(generate_vectors)
{
    const char* out = getenv("PQ_VECTORS_OUT");
    if (!out)
        return;
    std::ofstream f(out);
    f << ComputeVectors().write(1) << "\n";
}

BOOST_AUTO_TEST_CASE(vectors_match)
{
    const UniValue expected = LoadVectors();
    const UniValue computed = ComputeVectors();
    BOOST_CHECK_EQUAL(expected.write(1), computed.write(1));
}

BOOST_AUTO_TEST_CASE(addresses)
{
    // This chain's HRP (the unit tests run on main-net parameters): the address of a program decodes back to the program; the invalid ones do not
    const UniValue v = LoadVectors();
    const std::string hrp = GetParams().Bech32PQHrp();
    for (const UniValue& o : v["outputs"].getValues()) {
        const std::string addr = find_value(o["addresses"], hrp).get_str();
        CTxDestination dest = DecodeDestination(addr);
        const WitnessV2PQDestination* pqd = boost::get<WitnessV2PQDestination>(&dest);
        BOOST_REQUIRE(pqd);
        BOOST_CHECK_EQUAL(Hex(pqd->witnessProgram), find_value(o, "root").get_str());
        BOOST_CHECK_EQUAL(EncodeDestination(dest), addr);
        CScript spk = GetScriptForDestination(dest);
        BOOST_CHECK_EQUAL(HexStr(spk.begin(), spk.end()), find_value(o, "script").get_str());
        // Another network's HRP does not decode here
        for (const PQNetwork& n : NETWORKS) {
            if (n.hrp != hrp)
                BOOST_CHECK(!IsValidDestination(DecodeDestination(find_value(o["addresses"], n.hrp).get_str())));
        }
    }
    for (const UniValue& o : v["invalid_addresses"].getValues()) {
        std::string addr = find_value(o, "address").get_str();
        // Rebuild with this chain's HRP
        bech32::DecodeResult d = bech32::Decode(addr);
        std::string here = bech32::Encode(d.encoding, hrp, d.data);
        BOOST_CHECK_MESSAGE(!IsValidDestination(DecodeDestination(here)), find_value(o, "why").get_str());
    }
}

BOOST_AUTO_TEST_CASE(spend_and_refusals)
{
    const UniValue v = LoadVectors();
    TestOutput t(0x01), other(0x02);
    PQTestKeyStore keystore(t);
    const CScript spk = GetScriptForWitnessV2PQ(t.root);
    const CAmount nValue = 5 * COIN;
    CMutableTransaction credit = Credit(spk, nValue);
    CMutableTransaction tx = Spend(credit);

    // Valid ML-DSA spend through the wallet signing path
    SignatureData sigdata;
    BOOST_REQUIRE(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &tx, 0, nValue, SIGHASH_ALL), spk, sigdata));
    UpdateTransaction(tx, 0, sigdata);
    BOOST_CHECK_EQUAL(tx.vin[0].scriptWitness.stack.size(), 3U);
    BOOST_CHECK_EQUAL(tx.vin[0].scriptWitness.stack[0].size(), mldsa::SIGNATURE_BYTES);
    BOOST_CHECK(tx.vin[0].scriptSig.empty());
    BOOST_CHECK_EQUAL(Verify(tx, spk, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    BOOST_CHECK_EQUAL(Verify(tx, spk, nValue, STANDARD_SCRIPT_VERIFY_FLAGS), SCRIPT_ERR_OK);

    // Before activation: anyone can spend (consensus), the mempool refuses (policy)
    CMutableTransaction junk = tx;
    junk.vin[0].scriptWitness.stack[0][0] ^= 1;
    BOOST_CHECK_EQUAL(Verify(junk, spk, nValue, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS), SCRIPT_ERR_OK);
    BOOST_CHECK_EQUAL(Verify(junk, spk, nValue, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM),
                      SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM);
    BOOST_CHECK_EQUAL(Verify(junk, spk, nValue, PQ_FLAGS), SCRIPT_ERR_PQ_SIG);

    // The txid does not cover the witness: changing it changes only the wtxid
    BOOST_CHECK(CTransaction(junk).GetHash() == CTransaction(tx).GetHash());
    BOOST_CHECK(CTransaction(junk).GetWitnessHash() != CTransaction(tx).GetWitnessHash());

    // A scriptSig next to a native witness program is malleation
    CMutableTransaction mal = tx;
    mal.vin[0].scriptSig = CScript() << OP_0;
    BOOST_CHECK_EQUAL(Verify(mal, spk, nValue, PQ_FLAGS), SCRIPT_ERR_WITNESS_MALLEATED);

    // Every refusal of the shared vectors
    int n = 0;
    for (const UniValue& c : v["invalid_spends"].getValues()) {
        CMutableTransaction m = tx;
        Mutate(find_value(c, "case").get_str(), t, other, m, spk, nValue);
        ScriptError err = Verify(m, spk, nValue, PQ_FLAGS);
        BOOST_CHECK_MESSAGE(find_value(c, "error").get_str() == PQErrorName(err),
                            find_value(c, "case").get_str() + ": got " + ScriptErrorString(err));
        n++;
    }
    BOOST_CHECK(n >= 15);

    // The backup leaf (SLH-DSA)
    keystore.fBackup = true;
    CMutableTransaction slh = Spend(credit);
    SignatureData sd2;
    BOOST_REQUIRE(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &slh, 0, nValue, SIGHASH_ALL), spk, sd2));
    UpdateTransaction(slh, 0, sd2);
    BOOST_CHECK_EQUAL(slh.vin[0].scriptWitness.stack[0].size(), slhdsa::SIGNATURE_BYTES);
    BOOST_CHECK_EQUAL(Verify(slh, spk, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    keystore.fBackup = false;

    // SIGHASH_SINGLE|ANYONECANPAY: one explicit byte; other inputs may be added afterwards
    CMutableTransaction acp = Spend(credit);
    SignatureData sd3;
    BOOST_REQUIRE(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &acp, 0, nValue, pq::HASHTYPE_SINGLE_ANYONECANPAY), spk, sd3));
    UpdateTransaction(acp, 0, sd3);
    BOOST_CHECK_EQUAL(acp.vin[0].scriptWitness.stack[0].size(), mldsa::SIGNATURE_BYTES + 1);
    acp.vin.push_back(CTxIn(COutPoint(uint256S("01"), 3)));
    BOOST_CHECK_EQUAL(Verify(acp, spk, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    // Where the SIGHASH_ALL rule applies (a P2AH input, P-6; a vote token output, VC-8) the PQ path obeys it as ECDSA
    // does: SINGLE|ANYONECANPAY is refused with the ECDSA error, ALL (ML-DSA and SLH-DSA leaf) is accepted
    BOOST_CHECK_EQUAL(Verify(acp, spk, nValue, PQ_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_SIG_HASHTYPE);
    BOOST_CHECK_EQUAL(Verify(acp, spk, nValue, STANDARD_SCRIPT_VERIFY_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_SIG_HASHTYPE);
    BOOST_CHECK_EQUAL(Verify(tx, spk, nValue, PQ_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_OK);
    BOOST_CHECK_EQUAL(Verify(slh, spk, nValue, PQ_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_OK);
    // The flags are distinct bits: the ALL rule alone does not switch on PQ verification (before pq_v2 a v2 program
    // stays anyone-can-spend), and pq_v2 alone does not refuse 0x83
    BOOST_CHECK(!(SCRIPT_VERIFY_PQ_V2 & SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL));
    BOOST_CHECK_EQUAL(Verify(junk, spk, nValue, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_OK);
    // Other hashtypes are not produced
    CMutableTransaction none = Spend(credit);
    SignatureData sd4;
    BOOST_CHECK(!ProduceSignature(MutableTransactionSignatureCreator(&keystore, &none, 0, nValue, SIGHASH_NONE), spk, sd4));

    // A single-leaf output (root = leaf), spent with a 1-byte control block
    const CScript spk1 = GetScriptForWitnessV2PQ(t.leafMl);
    CMutableTransaction c1 = Credit(spk1, nValue);
    CMutableTransaction s1 = Spend(c1);
    uint256 h1 = SignatureHash(spk1, CTransaction(s1), 0, SIGHASH_ALL, nValue, SIGVERSION_WITNESS_V2_PQ);
    s1.vin[0].scriptWitness.stack = {t.SignMl(h1, pq::SignatureContext()), t.mlPub, {pq::SCHEME_MLDSA44}};
    BOOST_CHECK_EQUAL(Verify(s1, spk1, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    s1.vin[0].scriptWitness.stack[2].resize(33);
    BOOST_CHECK_EQUAL(Verify(s1, spk1, nValue, PQ_FLAGS), SCRIPT_ERR_PQ_PROGRAM_MISMATCH);

    // Other witness version 2 lengths stay upgradable (anyone can spend; policy refuses)
    CScript spk20 = CScript() << OP_2 << std::vector<unsigned char>(20, 1);
    CMutableTransaction c20 = Credit(spk20, nValue);
    CMutableTransaction s20 = Spend(c20);
    s20.vin[0].scriptWitness.stack = {{1}};
    BOOST_CHECK_EQUAL(Verify(s20, spk20, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    BOOST_CHECK_EQUAL(Verify(s20, spk20, nValue, STANDARD_SCRIPT_VERIFY_FLAGS), SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM);
}

BOOST_AUTO_TEST_CASE(p2sh_wrapped)
{
    // Assets reach PQ holders through P2SH: the signature commits to the full P2SH script
    TestOutput t(0x01);
    PQTestKeyStore keystore(t);
    const CScript redeem = GetScriptForWitnessV2PQ(t.root);
    keystore.AddCScript(redeem);
    const CScript spk = GetScriptForDestination(CScriptID(redeem));
    const CAmount nValue = COIN;
    CMutableTransaction credit = Credit(spk, nValue);
    CMutableTransaction tx = Spend(credit);
    SignatureData sigdata;
    BOOST_REQUIRE(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &tx, 0, nValue, SIGHASH_ALL), spk, sigdata));
    UpdateTransaction(tx, 0, sigdata);
    BOOST_CHECK(tx.vin[0].scriptSig == CScript() << std::vector<unsigned char>(redeem.begin(), redeem.end()));
    BOOST_CHECK_EQUAL(Verify(tx, spk, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    BOOST_CHECK_EQUAL(Verify(tx, spk, nValue, PQ_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_OK);
    // A wrapped holder (an owner token authorizing a P2AH spend) signing SINGLE|ANYONECANPAY: refused under the ALL rule
    CMutableTransaction acp = Spend(credit);
    SignatureData sda;
    BOOST_REQUIRE(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &acp, 0, nValue, pq::HASHTYPE_SINGLE_ANYONECANPAY), spk, sda));
    UpdateTransaction(acp, 0, sda);
    BOOST_CHECK_EQUAL(Verify(acp, spk, nValue, PQ_FLAGS), SCRIPT_ERR_OK);
    BOOST_CHECK_EQUAL(Verify(acp, spk, nValue, PQ_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL), SCRIPT_ERR_SIG_HASHTYPE);
    // The scriptSig must be exactly the push of the redeem script
    CMutableTransaction mal = tx;
    mal.vin[0].scriptSig = CScript() << OP_0 << std::vector<unsigned char>(redeem.begin(), redeem.end());
    BOOST_CHECK(Verify(mal, spk, nValue, PQ_FLAGS) != SCRIPT_ERR_OK);
    // A signature made over the redeem script instead of the P2SH script fails
    CMutableTransaction wrong = tx;
    uint256 h = SignatureHash(redeem, CTransaction(wrong), 0, SIGHASH_ALL, nValue, SIGVERSION_WITNESS_V2_PQ);
    wrong.vin[0].scriptWitness.stack[0] = t.SignMl(h, pq::SignatureContext());
    BOOST_CHECK_EQUAL(Verify(wrong, spk, nValue, PQ_FLAGS), SCRIPT_ERR_PQ_SIG);

    // Sigops: the wrapped program counts as the bare one, in a P2SH output and in a P2SH asset output, and so does
    // every other witness program there: one rule on both chains (assets_v2_tests/wrapped_witness has the rest)
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, spk, &tx.vin[0].scriptWitness, PQ_FLAGS), pq::SIGOPS_MLDSA44);
    CScript assetSpk = spk;
    CAssetTransfer("ACME", COIN).ConstructTransaction(assetSpk);
    BOOST_CHECK(assetSpk.IsP2SHAssetScript());
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, assetSpk, &tx.vin[0].scriptWitness, PQ_FLAGS), pq::SIGOPS_MLDSA44);
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, assetSpk, &tx.vin[0].scriptWitness, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS), 0U);
    CScriptWitness backup = tx.vin[0].scriptWitness;
    backup.stack[2][0] = pq::SCHEME_SLHDSA_SHA2_128S;
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, assetSpk, &backup, PQ_FLAGS), pq::SIGOPS_SLHDSA_SHA2_128S);
    const CScript keyProgram = CScript() << OP_0 << std::vector<unsigned char>(20, 7);
    CScript keySpk = GetScriptForDestination(CScriptID(keyProgram));
    CAssetTransfer("ACME", COIN).ConstructTransaction(keySpk);
    BOOST_CHECK_EQUAL(CountWitnessSigOps(CScript() << std::vector<unsigned char>(keyProgram.begin(), keyProgram.end()), keySpk, nullptr, PQ_FLAGS), 1U);
}

BOOST_AUTO_TEST_CASE(sigops_and_weight)
{
    TestOutput t(0x01);
    PQTestKeyStore keystore(t);
    const CScript spk = GetScriptForWitnessV2PQ(t.root);
    CMutableTransaction credit = Credit(spk, COIN);
    CMutableTransaction tx = Spend(credit);
    SignatureData sigdata;
    BOOST_REQUIRE(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &tx, 0, COIN, SIGHASH_ALL), spk, sigdata));
    UpdateTransaction(tx, 0, sigdata);
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, spk, &tx.vin[0].scriptWitness, PQ_FLAGS), pq::SIGOPS_MLDSA44);
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, spk, &tx.vin[0].scriptWitness, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS), 0U);
    tx.vin[0].scriptWitness.stack[2][0] = pq::SCHEME_SLHDSA_SHA2_128S;
    BOOST_CHECK_EQUAL(CountWitnessSigOps(tx.vin[0].scriptSig, spk, &tx.vin[0].scriptWitness, PQ_FLAGS), pq::SIGOPS_SLHDSA_SHA2_128S);
    tx.vin[0].scriptWitness.stack[2][0] = pq::SCHEME_MLDSA44;

    // Weight: standard witness discount, no special factor (docs/proposals/pq-outputs.md section 5)
    CTransaction txc(tx);
    const int64_t nBase = ::GetSerializeSize(txc, SER_NETWORK, PROTOCOL_VERSION | SERIALIZE_TRANSACTION_NO_WITNESS);
    const int64_t nTotal = ::GetSerializeSize(txc, SER_NETWORK, PROTOCOL_VERSION);
    BOOST_CHECK_EQUAL(GetTransactionWeight(txc), nBase * (WITNESS_SCALE_FACTOR - 1) + nTotal);
    BOOST_TEST_MESSAGE(strprintf("one-input one-output ML-DSA spend: %d base bytes, %d witness bytes, weight %d, %d vbytes",
                                 nBase, nTotal - nBase, GetTransactionWeight(txc), GetVirtualTransactionSize(txc)));
    BOOST_CHECK(GetTransactionWeight(txc) < 4100);

    // Dust threshold of a PQ output covers the cost of spending it
    CTxOut out(0, spk);
    BOOST_CHECK(GetDustThreshold(out, CFeeRate(DUST_RELAY_TX_FEE)) > GetDustThreshold(CTxOut(0, GetScriptForDestination(CKeyID())), CFeeRate(DUST_RELAY_TX_FEE)));
}

BOOST_AUTO_TEST_CASE(context_is_chain_bound)
{
    // The node's context names this chain's genesis block
    BOOST_CHECK_EQUAL(pq::SignatureContext(), pq::MakeSignatureContext(GetParams().GetConsensus().hashGenesisBlock));
    // A signature under one chain's context does not verify under the other's
    TestOutput t(0x01);
    const uint256 msg = uint256S("42");
    const std::string rvn = pq::MakeSignatureContext(uint256S(NETWORKS[0].genesis));
    const std::string evr = pq::MakeSignatureContext(uint256S(NETWORKS[4].genesis));
    std::vector<unsigned char> sig = t.SignMl(msg, rvn);
    BOOST_CHECK(pq::VerifySignature(pq::SCHEME_MLDSA44, sig, t.mlPub, msg, rvn));
    BOOST_CHECK(!pq::VerifySignature(pq::SCHEME_MLDSA44, sig, t.mlPub, msg, evr));
    std::vector<unsigned char> s2 = t.SignSlh(msg, evr);
    BOOST_CHECK(pq::VerifySignature(pq::SCHEME_SLHDSA_SHA2_128S, s2, t.slhPub, msg, evr));
    BOOST_CHECK(!pq::VerifySignature(pq::SCHEME_SLHDSA_SHA2_128S, s2, t.slhPub, msg, rvn));
    // Without a context nothing verifies
    BOOST_CHECK(!pq::VerifySignature(pq::SCHEME_MLDSA44, sig, t.mlPub, msg, ""));
}

BOOST_AUTO_TEST_SUITE_END()
