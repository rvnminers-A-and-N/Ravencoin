// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <assets/assets.h>

#include <test/data/p2ah_vectors.json.h>
#include <test/test_raven.h>

#include <addressindex.h>
#include <base58.h>
#include <chainparams.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <key.h>
#include <keystore.h>
#include <policy/policy.h>
#include <script/interpreter.h>
#include <script/ismine.h>
#include <script/sign.h>
#include <script/standard.h>
#include <streams.h>
#include <txmempool.h>
#include <utilstrencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <univalue.h>

// P2AH: the vectors of the assets_v2 text, and the rules that go beyond RavenProject/Ravencoin PR #1283
// (assetauth_tests.cpp has that PR's own tests).
BOOST_FIXTURE_TEST_SUITE(p2ah_tests, BasicTestingSetup)

static CScript ToScript(const std::string& hex)
{
    const std::vector<unsigned char> data = ParseHex(hex);
    return CScript(data.begin(), data.end());
}

static std::vector<unsigned char> Serialize(const CAssetAuthPreimage& preimage)
{
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << preimage;
    return std::vector<unsigned char>(ss.begin(), ss.end());
}

static CScript BaseOf(const CAssetAuthPreimage& preimage)
{
    return GetScriptForDestination(CAssetAuthID(preimage.GetHash()));
}

static CScript WithAsset(CScript script, const std::string& name, CAmount nAmount = OWNER_ASSET_AMOUNT)
{
    CAssetTransfer(name, nAmount).ConstructTransaction(script);
    return script;
}

static CScript KeyScript(unsigned char n = 1)
{
    return GetScriptForDestination(CKeyID(uint160(std::vector<unsigned char>(20, n))));
}

//! A set of coins and a transaction that spends them
struct Spend {
    CCoinsView base;
    CCoinsViewCache coins;
    CMutableTransaction mtx;
    unsigned int n = 0;

    Spend() : coins(&base) {}

    void In(const CScript& script, const CScript& scriptSig = CScript(), CAmount nValue = 0, int nHeight = 10)
    {
        const COutPoint out(uint256S(strprintf("%064x", 0xabc000 + n)), n);
        n++;
        coins.AddCoin(out, Coin(CTxOut(nValue, script), nHeight, false), true);
        mtx.vin.emplace_back(CTxIn(out, scriptSig));
    }
    void Vault(const CAssetAuthPreimage& preimage, const std::string& held = "", int nHeight = 10)
    {
        const CScript script = BaseOf(preimage);
        In(held.empty() ? script : WithAsset(script, held), CScript() << Serialize(preimage), held.empty() ? COIN : 0, nHeight);
    }
    std::string Check(int nAssetsV2Height = 0, std::vector<CAssetAuthInputInfo>* vInfo = nullptr)
    {
        std::string strError;
        const bool fValid = CheckTxAssetAuthInputs(CTransaction(mtx), coins, nAssetsV2Height, strError, vInfo);
        BOOST_CHECK_EQUAL(fValid, strError.empty());
        return strError;
    }
};

static UniValue Vectors(const std::string& group)
{
    UniValue root;
    BOOST_REQUIRE(root.read(std::string(json_tests::p2ah_vectors, json_tests::p2ah_vectors + sizeof(json_tests::p2ah_vectors))));
    const UniValue& groups = root["groups"];
    for (unsigned int i = 0; i < groups.size(); i++) {
        if (groups[i]["group"].get_str() == group)
            return groups[i]["vectors"];
    }
    BOOST_FAIL("no group " + group);
    return UniValue();
}

BOOST_AUTO_TEST_CASE(vectors_addresses)
{
    const UniValue vectors = Vectors("ADDR");
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i];
        const std::string id = v["id"].get_str();
        const std::string network = v["input"]["network"].get_str();
        SelectParams(network == "rvn-main" ? CBaseChainParams::MAIN : CBaseChainParams::REGTEST);
        const CAssetAuthID dest(uint160(ParseHex(v["input"]["hash"].get_str())));
        BOOST_CHECK_MESSAGE(EncodeDestination(dest) == v["expect"]["address"].get_str(), id);
        BOOST_CHECK_MESSAGE(DecodeDestination(v["expect"]["address"].get_str()) == CTxDestination(dest), id);
        BOOST_CHECK_MESSAGE(GetScriptForDestination(dest) == ToScript(v["expect"]["script"].get_str()), id);
        if (network == "rvn-test") {
            SelectParams(CBaseChainParams::TESTNET);
            BOOST_CHECK_MESSAGE(EncodeDestination(dest) == v["expect"]["address"].get_str(), id);
        }
    }
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(vectors_preimages)
{
    SelectParams(CBaseChainParams::MAIN);
    const UniValue vectors = Vectors("AUTHPRE");
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i];
        const std::string id = v["id"].get_str() + " " + v["comment"].get_str();
        const std::vector<unsigned char> raw = ParseHex(v["input"]["preimage"].get_str());
        CAssetAuthPreimage preimage;
        std::string strError;
        const bool fValid = AssetAuthPreimageStrictFromRaw(raw, preimage, strError);
        BOOST_CHECK_MESSAGE(fValid == v["expect"]["valid"].get_bool(), id + ": " + strError);
        if (!fValid)
            continue;
        BOOST_CHECK_MESSAGE(Serialize(preimage) == raw, id);
        if (v["input"].exists("names")) {
            BOOST_CHECK_MESSAGE(preimage.nRequired == v["input"]["m"].get_int(), id);
            BOOST_CHECK_MESSAGE(preimage.vOwnerAssetNames.size() == v["input"]["names"].size(), id);
        }
        if (v["expect"].exists("hash160")) {
            const uint160 hash = preimage.GetHash();
            BOOST_CHECK_MESSAGE(HexStr(hash.begin(), hash.end()) == v["expect"]["hash160"].get_str(), id);
            BOOST_CHECK_MESSAGE(BaseOf(preimage) == ToScript(v["expect"]["script"].get_str()), id);
            BOOST_CHECK_MESSAGE((CScript() << raw) == ToScript(v["expect"]["scriptSig"].get_str()), id);
            BOOST_CHECK_MESSAGE(EncodeDestination(CAssetAuthID(hash)) == v["expect"]["addresses"]["rvn-main"].get_str(), id);
        }
    }
}

BOOST_AUTO_TEST_CASE(vectors_scriptsig)
{
    SelectParams(CBaseChainParams::MAIN);
    const UniValue vectors = Vectors("AUTHSIG");
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i];
        const std::string id = v["id"].get_str() + " " + v["comment"].get_str();
        Spend spend;
        // Roots for every name used in the group, so that only the scriptSig decides
        spend.In(WithAsset(KeyScript(), "ACME!"));
        const CScript scriptSig = ToScript(v["input"]["scriptSig"].get_str());
        CAssetAuthPreimage preimage;
        if (AssetAuthPreimageFromScriptSig(scriptSig, preimage)) {
            for (const std::string& name : preimage.vOwnerAssetNames)
                spend.In(WithAsset(KeyScript(), name));
        }
        spend.In(GetScriptForDestination(CAssetAuthID(uint160(ParseHex(v["input"]["hash160"].get_str())))), scriptSig, COIN);
        BOOST_CHECK_MESSAGE(spend.Check() == (v["expect"]["valid"].get_bool() ? "" : v["expect"]["reject"].get_str()), id + ": " + spend.Check());
    }
}

BOOST_AUTO_TEST_CASE(vectors_authority)
{
    SelectParams(CBaseChainParams::MAIN);
    const UniValue vectors = Vectors("AUTHGRAPH");
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i];
        const std::string id = v["id"].get_str() + " " + v["comment"].get_str();
        Spend spend;
        const UniValue& inputs = v["input"]["inputs"];
        for (unsigned int j = 0; j < inputs.size(); j++) {
            const std::string held = inputs[j]["held"].isNull() ? "" : inputs[j]["held"].get_str();
            if (inputs[j]["p2ah"].isNull()) {
                spend.In(held.empty() ? KeyScript() : WithAsset(KeyScript(), held));
            } else {
                std::vector<std::string> names;
                for (unsigned int k = 0; k < inputs[j]["p2ah"][1].size(); k++)
                    names.push_back(inputs[j]["p2ah"][1][k].get_str());
                spend.Vault(CAssetAuthPreimage(inputs[j]["p2ah"][0].get_int(), names), held);
            }
        }
        std::vector<CAssetAuthInputInfo> vInfo;
        const std::string strError = spend.Check(0, &vInfo);
        BOOST_CHECK_MESSAGE(strError == (v["expect"]["valid"].get_bool() ? "" : v["expect"]["reject"].get_str()), id + ": " + strError);
        for (const CAssetAuthInputInfo& info : vInfo)
            BOOST_CHECK_MESSAGE(info.fAuthorized == v["expect"]["authorised"][info.nIndex].get_bool(), id);
    }
}

BOOST_AUTO_TEST_CASE(vectors_typed_null_data)
{
    SelectParams(CBaseChainParams::MAIN);
    const UniValue vectors = Vectors("TYPED");
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i];
        const std::string id = v["id"].get_str() + " " + v["comment"].get_str();
        const CScript script = ToScript(v["input"]["script"].get_str());
        const bool fActive = v["state"].get_str() == "active";
        CNullAssetTxData data;
        std::string strAddress;
        if (fActive && script.IsTypedNullAssetForm()) {
            BOOST_CHECK_MESSAGE(AnyAssetNullDataFromScript(script, data, strAddress, true) == v["expect"]["valid"].get_bool(), id);
        } else if (script.IsNullAssetTxDataScript()) {
            BOOST_CHECK_MESSAGE(AnyAssetNullDataFromScript(script, data, strAddress, true), id);
            CTxDestination dest = DecodeDestination(strAddress);
            BOOST_CHECK_MESSAGE(GetScriptForDestination(dest) == ToScript(v["expect"]["holder"].get_str()), id);
        } else {
            // No tag: before activation, and Evrmore's other form
            BOOST_CHECK_MESSAGE(!AnyAssetNullDataFromScript(script, data, strAddress, false), id);
            BOOST_CHECK_MESSAGE(!script.IsNullAsset(), id);
        }
        // Before activation v4.8.0 gave these bytes no meaning
        if (script.IsTypedNullAssetForm()) {
            BOOST_CHECK_MESSAGE(!AnyAssetNullDataFromScript(script, data, strAddress, false), id);
            BOOST_CHECK_MESSAGE(!script.IsNullAsset() && script.IsUnspendable(), id);
        }
    }
}

BOOST_AUTO_TEST_CASE(vectors_envelopes)
{
    SelectParams(CBaseChainParams::MAIN);
    const UniValue vectors = Vectors("ENV");
    const CScript base = GetScriptForDestination(CAssetAuthID(uint160(std::vector<unsigned char>(20, 0x11))));
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i];
        const std::string id = v["id"].get_str() + " " + v["comment"].get_str();
        const CScript script = ToScript(v["input"]["script"].get_str());
        if (v["expect"]["class"].get_str() != "asset") {
            BOOST_CHECK_MESSAGE(!script.IsAssetAuthScript() && !HasAssetAuthEnvelope(script), id);
            CTxDestination dest;
            BOOST_CHECK_MESSAGE(!ExtractDestination(script, dest), id);
            continue;
        }
        BOOST_CHECK_MESSAGE(script.IsAssetAuthScript() && !script.IsPayToAssetAuthHash(), id);
        BOOST_CHECK_MESSAGE(HasAssetAuthEnvelope(script) && IsStrictAssetAuthEnvelope(script), id);

        // Changed in any of these ways it is not the one encoding
        std::vector<std::vector<unsigned char> > vBad;
        const std::vector<unsigned char> good(script.begin(), script.end());
        std::vector<unsigned char> bad = good;
        bad.pop_back(); // no OP_DROP
        vBad.push_back(bad);
        bad = good;
        bad.push_back(OP_DROP); // byte after OP_DROP
        vBad.push_back(bad);
        if (good[26] < OP_PUSHDATA1) { // longer push opcode
            bad = good;
            bad.insert(bad.begin() + 26, OP_PUSHDATA1);
            vBad.push_back(bad);
        }
        bad = good;
        bad[27] = 'e'; // another marker
        vBad.push_back(bad);
        bad = good;
        bad[30] = 'z'; // unknown letter
        vBad.push_back(bad);
        bad = good;
        bad[26]++; // a byte after the data
        bad.insert(bad.end() - 1, 0x00);
        vBad.push_back(bad);
        for (const auto& b : vBad) {
            const CScript s(b.begin(), b.end());
            BOOST_CHECK_MESSAGE(HasAssetAuthEnvelope(s) && !IsStrictAssetAuthEnvelope(s), id + " " + HexStr(s));
        }
        // and it goes back to the same bytes with the address index and the asset database
        uint160 hash;
        std::string strName;
        CAmount nAmount = 0;
        BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(0, script), true, hash, strName, nAmount), 3);
        BOOST_CHECK(CScript(script.begin(), script.begin() + 25) == base);
        BOOST_CHECK(hash == uint160(std::vector<unsigned char>(20, 0x11)));
        // Before assets_v2 the same bytes are a key hash, as ExtractDestination and the vote token credit read them
        hash.SetNull();
        BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(0, script), false, hash, strName, nAmount), 1);
        BOOST_CHECK(hash == uint160(std::vector<unsigned char>(20, 0x11)));
    }
}

BOOST_AUTO_TEST_CASE(what_is_p2ah)
{
    SelectParams(CBaseChainParams::MAIN);
    const CAssetAuthPreimage preimage(1, {"ACME!"});
    const CScript base = BaseOf(preimage);

    BOOST_CHECK(base.IsAssetAuthScript() && base.IsPayToAssetAuthHash());
    for (const opcodetype op : {OP_DROP, OP_NOP, OP_CHECKSIG, OP_RETURN, OP_RVN_ASSET})
        BOOST_CHECK(!(CScript(base) << op).IsAssetAuthScript());
    BOOST_CHECK(!CScript(base.begin(), base.end() - 1).IsAssetAuthScript());
    BOOST_CHECK(!KeyScript().IsAssetAuthScript());
    BOOST_CHECK(!WithAsset(KeyScript(), "ACME").IsAssetAuthScript());
    BOOST_CHECK(!GetScriptForDestination(CScriptID(base)).IsAssetAuthScript());
    BOOST_CHECK(!WithAsset(GetScriptForDestination(CScriptID(base)), "ACME").IsAssetAuthScript());
    BOOST_CHECK(WithAsset(base, "ACME").IsAssetAuthScript());

    // Read as before assets_v2
    CTxDestination dest;
    BOOST_CHECK(!ExtractDestination(base, dest, false));
    BOOST_CHECK(ExtractDestination(WithAsset(base, "ACME"), dest, false));
    BOOST_CHECK(dest == CTxDestination(CKeyID(preimage.GetHash())));
    BOOST_CHECK(ExtractDestination(WithAsset(base, "ACME"), dest, true));
    BOOST_CHECK(dest == CTxDestination(CAssetAuthID(preimage.GetHash())));

    CAssetTransfer transfer;
    std::string strAddress;
    BOOST_CHECK(TransferAssetFromScript(WithAsset(base, "ACME"), transfer, strAddress));
    BOOST_CHECK_EQUAL(strAddress, EncodeDestination(CKeyID(preimage.GetHash())));
    BOOST_CHECK(TransferAssetFromScript(WithAsset(base, "ACME"), transfer, strAddress, true));
    BOOST_CHECK_EQUAL(strAddress, EncodeDestination(CAssetAuthID(preimage.GetHash())));
}

BOOST_AUTO_TEST_CASE(only_coins_created_with_the_rule_active)
{
    SelectParams(CBaseChainParams::REGTEST); // early coins are not covered there (fAssetAuthEarlyCoins)
    const CAssetAuthPreimage preimage(1, {"ACME!"});

    BOOST_CHECK(!IsAssetsV2Coin(100, -1));
    BOOST_CHECK(!IsAssetsV2Coin(99, 100));
    BOOST_CHECK(IsAssetsV2Coin(100, 100));
    BOOST_CHECK(!IsAssetsV2Coin(MEMPOOL_HEIGHT, -1));
    BOOST_CHECK(IsAssetsV2Coin(MEMPOOL_HEIGHT, 100));

    for (const int nHeight : {99, 100}) {
        Spend spend;
        spend.Vault(preimage, "", nHeight);
        BOOST_CHECK_EQUAL(spend.Check(-1), "");
        BOOST_CHECK_EQUAL(spend.Check(100), nHeight < 100 ? "" : "bad-txns-assetauth-insufficient-owner-movement");
        BOOST_CHECK_EQUAL(SpendsAssetAuth(CTransaction(spend.mtx), spend.coins, 100), nHeight >= 100);
        BOOST_CHECK(!SpendsAssetAuth(CTransaction(spend.mtx), spend.coins, -1));
        // Any scriptSig will do for the old hash lock, as far as these rules go
        spend.mtx.vin[0].scriptSig = CScript() << OP_1 << Serialize(preimage);
        BOOST_CHECK_EQUAL(spend.Check(100), nHeight < 100 ? "" : "bad-txns-assetauth-bad-scriptsig");
    }

    // A chain without unspent outputs of the form may apply the rule to all of them
    SelectParams(CBaseChainParams::REGTEST);
    UpdateAssetAuthEarlyCoins(true);
    {
        Spend early;
        early.Vault(preimage, "", 99);
        BOOST_CHECK_EQUAL(early.Check(-1), "");
        BOOST_CHECK_EQUAL(early.Check(100), "bad-txns-assetauth-insufficient-owner-movement");
        BOOST_CHECK(!IsAssetsV2Coin(99, 100));
    }
    UpdateAssetAuthEarlyCoins(false);
    SelectParams(CBaseChainParams::MAIN);
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
        SelectParams(network);
        BOOST_CHECK_EQUAL(GetParams().GetConsensus().fAssetAuthEarlyCoins, network == CBaseChainParams::MAIN); // testnet isn't scanned
    }
    SelectParams(CBaseChainParams::REGTEST);

    // A token in an old hash lock is a root like any other: its script protects it
    Spend spend;
    spend.Vault(preimage, "BETA!", 99);
    spend.Vault(CAssetAuthPreimage(1, {"BETA!"}), "", 100);
    BOOST_CHECK_EQUAL(spend.Check(100), "");
    BOOST_CHECK_EQUAL(spend.Check(99), "bad-txns-assetauth-insufficient-owner-movement");
}

BOOST_AUTO_TEST_CASE(keys)
{
    SelectParams(CBaseChainParams::MAIN);
    for (const std::string& name : {"ACME!", "ACME/OPS!", "ACME#CFO", "ACME/OPS#1", "ACME#tag-1"})
        BOOST_CHECK_MESSAGE(IsAssetAuthName(name), name);
    for (const std::string& name : {"", "ACME", "ACME/OPS", "#KYC", "#KYC/#A", "$ACME", "ACME~NEWS", "ACME^VOTE", "&ACME", "AC!", "acme!", "ACME#", "!", "RVN!",
                                    "ABCDEFGHIJKLMNOPQRSTUVWXYZ01234!", "ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGHIJKLMNOPQRSTUVWXYZ!"})
        BOOST_CHECK_MESSAGE(!IsAssetAuthName(name), name);

    // The root sits in P2SH
    Spend spend;
    spend.In(WithAsset(GetScriptForDestination(CScriptID(uint160(std::vector<unsigned char>(20, 7)))), "ACME#CFO"));
    spend.Vault(CAssetAuthPreimage(1, {"ACME#CFO"}));
    BOOST_CHECK_EQUAL(spend.Check(), "");

    // Only the amount of exactly one counts
    // (an output with the amount 0 is unspendable and never becomes a coin)
    for (const CAmount nAmount : {CAmount(1), OWNER_ASSET_AMOUNT - 1, 2 * OWNER_ASSET_AMOUNT}) {
        Spend wrong;
        wrong.In(WithAsset(KeyScript(), "ACME#CFO", nAmount));
        wrong.Vault(CAssetAuthPreimage(1, {"ACME#CFO"}));
        BOOST_CHECK_EQUAL(wrong.Check(), "bad-txns-assetauth-insufficient-owner-movement");
    }

    // Assets created in the transaction don't count
    Spend created;
    created.In(KeyScript());
    created.Vault(CAssetAuthPreimage(1, {"ACME!"}));
    CScript ownerScript = KeyScript();
    CNewAsset("ACME", COIN).ConstructOwnerTransaction(ownerScript);
    created.mtx.vout.emplace_back(CTxOut(0, ownerScript));
    BOOST_CHECK_EQUAL(created.Check(), "bad-txns-assetauth-insufficient-owner-movement");

    // A witness is refused
    Spend witness;
    witness.In(WithAsset(KeyScript(), "ACME!"));
    witness.Vault(CAssetAuthPreimage(1, {"ACME!"}));
    BOOST_CHECK_EQUAL(witness.Check(), "");
    witness.mtx.vin[1].scriptWitness.stack.push_back({1});
    BOOST_CHECK_EQUAL(witness.Check(), "bad-txns-assetauth-witness");
}

BOOST_AUTO_TEST_CASE(largest_preimage)
{
    SelectParams(CBaseChainParams::MAIN);
    std::vector<std::string> names;
    for (int i = 0; i < MAX_ASSET_AUTH_NAMES; i++)
        names.push_back(strprintf("ABCDEFGHIJKLMNOPQRSTUVWXYZ01%02d!", i));
    const CAssetAuthPreimage preimage(MAX_ASSET_AUTH_NAMES, names);
    std::string strError;
    BOOST_CHECK_MESSAGE(preimage.IsValid(strError), strError);
    const std::vector<unsigned char> raw = Serialize(preimage);
    BOOST_CHECK_EQUAL(raw.size(), 482U);
    const CScript scriptSig = CScript() << raw;
    BOOST_CHECK_EQUAL(scriptSig.size(), 485U);

    // 75, 76 and 255, 256 bytes: the push opcode changes
    for (const size_t nSize : {75, 76, 255, 256}) {
        const std::vector<unsigned char> data(nSize, 'A');
        std::vector<unsigned char> out;
        BOOST_CHECK(AssetAuthPushFromScriptSig(CScript() << data, out) && out == data);
        CScript longer;
        if (nSize < 76)
            longer.push_back(OP_PUSHDATA1);
        else {
            longer.push_back(OP_PUSHDATA2);
        }
        longer.push_back(nSize & 0xff);
        if (nSize >= 76)
            longer.push_back(nSize >> 8);
        longer.insert(longer.end(), data.begin(), data.end());
        BOOST_CHECK_EQUAL(AssetAuthPushFromScriptSig(longer, out), nSize == 256);
    }

    Spend spend;
    for (const std::string& name : names)
        spend.In(WithAsset(KeyScript(), name));
    spend.Vault(preimage);
    BOOST_CHECK_EQUAL(spend.Check(), "");
    spend.mtx.vin.erase(spend.mtx.vin.begin());
    BOOST_CHECK_EQUAL(spend.Check(), "bad-txns-assetauth-insufficient-owner-movement");

    // The base script runs: right preimage, wrong preimage
    BOOST_CHECK(VerifyScript(scriptSig, BaseOf(preimage), nullptr, STANDARD_SCRIPT_VERIFY_FLAGS, BaseSignatureChecker()));
    BOOST_CHECK(VerifyScript(scriptSig, WithAsset(BaseOf(preimage), "ACME"), nullptr, STANDARD_SCRIPT_VERIFY_FLAGS, BaseSignatureChecker()));
    std::vector<unsigned char> other = raw;
    other.back() ^= 1;
    BOOST_CHECK(!VerifyScript(CScript() << other, BaseOf(preimage), nullptr, STANDARD_SCRIPT_VERIFY_FLAGS, BaseSignatureChecker()));
}

BOOST_AUTO_TEST_CASE(exact_sighash_all)
{
    SelectParams(CBaseChainParams::MAIN);
    CKey key, key2;
    key.MakeNewKey(true);
    key2.MakeNewKey(true);
    CBasicKeyStore keystore;
    keystore.AddKey(key);
    keystore.AddKey(key2);
    const CScript redeem = GetScriptForMultisig(2, {key.GetPubKey(), key2.GetPubKey()});
    const CScript witnessKey = GetScriptForWitness(GetScriptForDestination(key.GetPubKey().GetID()));
    keystore.AddCScript(redeem);
    keystore.AddCScript(witnessKey);

    const CScript keyScript = GetScriptForDestination(key.GetPubKey().GetID());
    const std::vector<CScript> scripts = {
        keyScript,
        WithAsset(keyScript, "ACME!"),
        GetScriptForDestination(CScriptID(redeem)),
        redeem,
        witnessKey,
        GetScriptForDestination(CScriptID(witnessKey)),
    };
    for (const CScript& script : scripts) {
        for (const int nHashType : {(int)SIGHASH_ALL, (int)SIGHASH_NONE, (int)SIGHASH_SINGLE, SIGHASH_ALL | SIGHASH_ANYONECANPAY,
                                    SIGHASH_NONE | SIGHASH_ANYONECANPAY, SIGHASH_SINGLE | SIGHASH_ANYONECANPAY}) {
            CMutableTransaction mtx;
            mtx.vin.emplace_back(CTxIn(COutPoint(uint256S("11"), 0)));
            mtx.vout.emplace_back(CTxOut(COIN, KeyScript()));
            SignatureData sigdata;
            BOOST_CHECK(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &mtx, 0, COIN, nHashType), script, sigdata));
            UpdateTransaction(mtx, 0, sigdata);
            const CTransaction tx(mtx);
            const CScript evaluated = script;
            const TransactionSignatureChecker checker(&tx, 0, COIN);
            ScriptError error = SCRIPT_ERR_OK;
            BOOST_CHECK(VerifyScript(tx.vin[0].scriptSig, evaluated, &tx.vin[0].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS, checker, &error));
            const bool fOk = VerifyScript(tx.vin[0].scriptSig, evaluated, &tx.vin[0].scriptWitness,
                                          STANDARD_SCRIPT_VERIFY_FLAGS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL, checker, &error);
            BOOST_CHECK_EQUAL(fOk, nHashType == SIGHASH_ALL);
            if (!fOk)
                BOOST_CHECK_EQUAL(error, SCRIPT_ERR_SIG_HASHTYPE);
            // The same with block flags only
            BOOST_CHECK_EQUAL(VerifyScript(tx.vin[0].scriptSig, evaluated, &tx.vin[0].scriptWitness,
                                           SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL, checker), nHashType == SIGHASH_ALL);
        }
    }
    // It is neither a standard nor a mandatory flag: only transactions with a P2AH input get it
    BOOST_CHECK(!(STANDARD_SCRIPT_VERIFY_FLAGS & SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL));
    BOOST_CHECK(!(MANDATORY_SCRIPT_VERIFY_FLAGS & SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL));
}

BOOST_AUTO_TEST_CASE(not_inside_other_scripts)
{
    SelectParams(CBaseChainParams::MAIN);
    const CAssetAuthPreimage preimage(1, {"ACME!"});
    const CScript base = BaseOf(preimage);
    CBasicKeyStore keystore;
    keystore.AddAssetAuthPreimage(Serialize(preimage));
    CMutableTransaction mtx;
    mtx.vin.emplace_back(CTxIn(COutPoint(uint256S("11"), 0)));
    mtx.vout.emplace_back(CTxOut(COIN, KeyScript()));

    // The base itself is signed with the preimage
    SignatureData sigdata;
    BOOST_CHECK(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &mtx, 0, COIN, SIGHASH_ALL), base, sigdata));
    BOOST_CHECK(sigdata.scriptSig == (CScript() << Serialize(preimage)));
    BOOST_CHECK(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &mtx, 0, COIN, SIGHASH_ALL), WithAsset(base, "BETA"), sigdata));
    BOOST_CHECK(sigdata.scriptSig == (CScript() << Serialize(preimage)));

    // In P2SH, P2WSH and P2SH-P2WSH it is a hash lock over public data
    const CScript p2wsh = GetScriptForWitness(base);
    keystore.AddCScript(base);
    keystore.AddCScript(p2wsh);
    for (const CScript& script : {GetScriptForDestination(CScriptID(base)), p2wsh, GetScriptForDestination(CScriptID(p2wsh))}) {
        BOOST_CHECK(!ProduceSignature(MutableTransactionSignatureCreator(&keystore, &mtx, 0, COIN, SIGHASH_ALL), script, sigdata));
        BOOST_CHECK_EQUAL(IsMine(keystore, script), ISMINE_NO);
    }
    // A preimage alone makes nothing spendable
    BOOST_CHECK(!(IsMine(keystore, base) & ISMINE_SPENDABLE));
}

BOOST_AUTO_TEST_CASE(asset_checks_by_context)
{
    SelectParams(CBaseChainParams::MAIN);
    const CAssetAuthPreimage preimage(1, {"ACME!"});
    const CScript base = BaseOf(preimage);

    auto check = [](Spend& spend, int nAssetsV2Height, bool fMempool) {
        CValidationState state;
        std::vector<std::pair<std::string, uint256> > vReissue;
        const bool fValid = Consensus::CheckTxAssets(CTransaction(spend.mtx), state, spend.coins, nullptr, fMempool, vReissue, nAssetsV2Height, true);
        BOOST_CHECK_EQUAL(fValid, state.IsValid());
        return state.GetRejectReason();
    };

    // An asset output that isn't the one encoding: refused from activation on, an ordinary output before
    Spend spend;
    spend.In(WithAsset(KeyScript(), "BETA", COIN));
    spend.mtx.vout.emplace_back(CTxOut(0, WithAsset(base, "BETA", COIN)));
    BOOST_CHECK_EQUAL(check(spend, -1, false), "");
    BOOST_CHECK_EQUAL(check(spend, 100, false), "");
    spend.mtx.vout[0].scriptPubKey << OP_NOP;
    BOOST_CHECK_EQUAL(check(spend, -1, false), "");
    BOOST_CHECK_EQUAL(check(spend, 100, false), "bad-asset-v2-envelope");
}

BOOST_AUTO_TEST_CASE(index_entries)
{
    SelectParams(CBaseChainParams::MAIN);
    const CScript base = BaseOf(CAssetAuthPreimage(1, {"ACME!"}));
    uint160 hash;
    std::string strName;
    CAmount nAmount = 0;
    BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(5, base), true, hash, strName, nAmount), 3);
    BOOST_CHECK(strName == RVN && nAmount == 5 && hash == CAssetAuthPreimage(1, {"ACME!"}).GetHash());
    BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(5, base), false, hash, strName, nAmount), 0);
    BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(0, WithAsset(KeyScript(), "ACME")), true, hash, strName, nAmount), 1);
    BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(0, WithAsset(GetScriptForDestination(CScriptID(base)), "ACME")), true, hash, strName, nAmount), 2);
    BOOST_CHECK(strName == "ACME" && hash == CScriptID(base));

    uint160 parsed;
    int nType = 0;
    BOOST_CHECK(CRavenAddress(CAssetAuthID(hash)).GetIndexKey(parsed, nType) && nType == 3 && parsed == hash);
}

BOOST_AUTO_TEST_SUITE_END()
