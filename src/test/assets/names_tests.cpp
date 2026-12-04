// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <assets/assets.h>
#include <assets/names.h>

#include <test/data/names_vectors.json.h>
#include <test/test_raven.h>

#include <base58.h>
#include <chainparams.h>
#include <script/standard.h>
#include <univalue.h>
#include <utilstrencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>

using namespace names;

static std::string N(const std::string& label) { return label + NameSuffix(); }

static std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    return s;
}

static CScript OwnerScript(const std::string& owner, const CTxDestination& dest)
{
    CScript script = GetScriptForDestination(dest);
    CAssetTransfer t(owner, OWNER_ASSET_AMOUNT);
    t.ConstructTransaction(script);
    return script;
}

BOOST_FIXTURE_TEST_SUITE(names_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(names_parse)
{
    SelectParams(CBaseChainParams::MAIN);
    std::string c, err;
    BOOST_CHECK(ParseName(Lower(N("alice")), c, err));
    BOOST_CHECK_EQUAL(c, N("ALICE"));
    BOOST_CHECK(ParseName("  " + N("Alice_2") + " ", c, err));
    BOOST_CHECK_EQUAL(c, N("ALICE_2"));
    BOOST_CHECK(ParseName(N("ALICE") + "/PAY", c, err));
    BOOST_CHECK_EQUAL(c, N("ALICE") + "/PAY");
    BOOST_CHECK(ParseName(N("ALICE") + "/pay/tips", c, err));
    BOOST_CHECK_EQUAL(c, N("ALICE") + "/PAY/TIPS");
    BOOST_CHECK(ParseName(N("A"), c, err));

    // Not names
    BOOST_CHECK(!ParseName("ALICE", c, err));
    BOOST_CHECK(!ParseName(N("PAY.ALICE"), c, err));         // a dot in the label
    BOOST_CHECK(!ParseName(N("_ALICE"), c, err));
    BOOST_CHECK(!ParseName(N("ALICE_"), c, err));
    BOOST_CHECK(!ParseName(N("AL__ICE"), c, err));
    BOOST_CHECK(!ParseName(N("AL-ICE"), c, err));
    BOOST_CHECK(!ParseName(N("ALICE") + "/PAY.X", c, err));  // a dot in a part
    BOOST_CHECK(!ParseName(N("ALICE") + "/", c, err));
    BOOST_CHECK(!ParseName(N("ALICE") + "/_X", c, err));
    BOOST_CHECK(!ParseName(N("ALICE") + "!", c, err));
    BOOST_CHECK(!ParseName(N("ALICE") + "#X", c, err));
    BOOST_CHECK(!ParseName(NameSuffix(), c, err));
    std::string longest(MAX_NAME_ROOT_LENGTH - NameSuffix().size(), 'A');
    BOOST_CHECK(ParseName(N(longest), c, err));
    BOOST_CHECK(!ParseName(N(longest + "A"), c, err));
    BOOST_CHECK(err.find("at most") != std::string::npos);

    BOOST_CHECK(LooksLikeName(Lower(N("bob"))));
    BOOST_CHECK(LooksLikeName(N("BOB") + "/X"));
    BOOST_CHECK(!LooksLikeName("BOB"));
    BOOST_CHECK(!LooksLikeName(NameSuffix()));
    BOOST_CHECK_EQUAL(NameRoot(N("BOB") + "/X/Y"), N("BOB"));
    BOOST_CHECK_EQUAL(OwnerTokenOf(N("BOB")), N("BOB") + "!");
    BOOST_CHECK(IsNameOwnerToken(N("BOB") + "!"));
    BOOST_CHECK(IsNameOwnerToken(N("BOB") + "/X!"));
    BOOST_CHECK(!IsNameOwnerToken(N("BOB")));
    BOOST_CHECK(!IsNameOwnerToken("BOB!"));
    BOOST_CHECK(!IsNameOwnerToken(Lower(N("bob")) + "!"));
}

BOOST_AUTO_TEST_CASE(names_foreign_scripts)
{
    std::string c, err;
    // Cyrillic A (U+0410) and O (U+041E) in place of Latin
    std::string fake = "\xD0\x90LIC\xD0\x95" + NameSuffix();
    BOOST_CHECK(!ParseName(fake, c, err));
    BOOST_CHECK(err.find("looks like " + N("ALICE")) != std::string::npos);
    BOOST_CHECK(err.find("2 character(s)") != std::string::npos);
    int nForeign = 0;
    BOOST_CHECK_EQUAL(AsciiLookalike(fake, nForeign), N("ALICE"));
    BOOST_CHECK_EQUAL(nForeign, 2);
    // Greek omicron, full-width B
    BOOST_CHECK_EQUAL(AsciiLookalike("\xEF\xBC\xA2\xCE\xBF\x62", nForeign), "BOB");
    // Plain ASCII: no lookalike text
    BOOST_CHECK_EQUAL(AsciiLookalike("BOB", nForeign), "");
    // Unknown non-ASCII: refused without a hint
    BOOST_CHECK(!ParseName("\xE2\x98\x83" + NameSuffix(), c, err));
    BOOST_CHECK(err.find("looks like") == std::string::npos);
    // Broken UTF-8
    BOOST_CHECK_EQUAL(AsciiLookalike("\xD0", nForeign), "");
}

BOOST_AUTO_TEST_CASE(names_confusables)
{
    BOOST_CHECK_EQUAL(Skeleton("B0B"), Skeleton("BOB"));
    BOOST_CHECK_EQUAL(Skeleton("AL1CE"), Skeleton("ALICE"));
    BOOST_CHECK_EQUAL(Skeleton("ALlCE"), Skeleton("AIICE"));
    BOOST_CHECK_EQUAL(Skeleton("RNA"), Skeleton("MA"));
    BOOST_CHECK_EQUAL(Skeleton("VVX"), Skeleton("WX"));
    BOOST_CHECK_EQUAL(Skeleton("5Z8G"), Skeleton("S2B6"));
    BOOST_CHECK(Skeleton("BOB") != Skeleton("ROB"));
    BOOST_CHECK(AreConfusable(N("ALICE"), N("AL1CE")));
    BOOST_CHECK(AreConfusable(N("MONEY"), N("RNONEY")));
    BOOST_CHECK(!AreConfusable(N("ALICE"), N("ALICE")));
    BOOST_CHECK(!AreConfusable(N("ALICE"), N("ALICIA")));

    bool fTrunc = false;
    auto v = ConfusableVariants("BOB", 100, fTrunc);
    BOOST_CHECK(!fTrunc);
    BOOST_CHECK_EQUAL(v.size(), 7U);   // {B,8} x {O,0} x {B,8}, less BOB itself
    BOOST_CHECK(std::count(v.begin(), v.end(), "B0B") == 1);
    BOOST_CHECK(std::count(v.begin(), v.end(), "808") == 1);
    BOOST_CHECK(std::count(v.begin(), v.end(), "BOB") == 0);

    v = ConfusableVariants("MA", 100, fTrunc);
    BOOST_CHECK(std::count(v.begin(), v.end(), "RNA") == 1);
    v = ConfusableVariants("RNA", 100, fTrunc);
    BOOST_CHECK(std::count(v.begin(), v.end(), "MA") == 1);

    // Variants that are no valid label are left out (no leading digit rule here, but no "_" games)
    v = ConfusableVariants("A_B", 100, fTrunc);
    BOOST_CHECK(std::count(v.begin(), v.end(), "A_8") == 1);

    // The lookups are capped
    v = ConfusableVariants("OOOOOOOOOOOO", MAX_CONFUSABLE_LOOKUPS, fTrunc);
    BOOST_CHECK(fTrunc);
    BOOST_CHECK_EQUAL(v.size(), MAX_CONFUSABLE_LOOKUPS);
}

BOOST_AUTO_TEST_CASE(names_record_format)
{
    SelectParams(CBaseChainParams::MAIN);
    CKeyID key(uint160(ParseHex("0102030405060708090a0b0c0d0e0f1011121314")));
    CScriptID sid(uint160(ParseHex("1112131415161718191a1b1c1d1e1f2021222324")));

    NameRecord r;
    r.fHasAddress = true;
    r.address = EncodeDestination(key);
    r.xaddr["BTC"] = "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq";
    std::vector<unsigned char> data;
    std::string err;
    BOOST_CHECK_MESSAGE(EncodeRecord(r, data, err), err);
    BOOST_CHECK(data.size() <= MAX_RECORD_BYTES);
    BOOST_CHECK_EQUAL(data[0], 'N');
    BOOST_CHECK_EQUAL(data[3], RECORD_VERSION);
    NameRecord d;
    BOOST_CHECK_MESSAGE(DecodeRecord(data, d, err), err);
    BOOST_CHECK(d.fHasAddress);
    BOOST_CHECK_EQUAL(d.address, r.address);
    BOOST_CHECK_EQUAL(d.xaddr["BTC"], r.xaddr["BTC"]);
    BOOST_CHECK(d.hash.empty());

    // Script address, IPFS hash
    NameRecord r2;
    r2.fHasAddress = true;
    r2.address = EncodeDestination(sid);
    r2.hash = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E";
    BOOST_CHECK(EncodeRecord(r2, data, err));
    BOOST_CHECK(DecodeRecord(data, d, err));
    BOOST_CHECK_EQUAL(d.address, r2.address);
    BOOST_CHECK_EQUAL(d.hash, r2.hash);
    BOOST_CHECK(!d.fHashIsTxid);

    // txid
    NameRecord r3;
    r3.hash = "bf50cb9a63be0019171456252989a459a7d0a5f494735278290079d22ab704a2";
    BOOST_CHECK(EncodeRecord(r3, data, err));
    BOOST_CHECK(DecodeRecord(data, d, err));
    BOOST_CHECK(d.fHashIsTxid);
    BOOST_CHECK_EQUAL(d.hash, r3.hash);

    // Empty record (clears)
    BOOST_CHECK(EncodeRecord(NameRecord(), data, err));
    BOOST_CHECK_EQUAL(data.size(), 4U);
    BOOST_CHECK(DecodeRecord(data, d, err));
    BOOST_CHECK(d.IsEmpty());

    // Script form
    CScript script;
    BOOST_CHECK(RecordScript(r, script, err));
    std::vector<unsigned char> payload;
    BOOST_CHECK(IsRecordScript(script, payload));
    BOOST_CHECK(payload.size() + 3 <= 83);
    BOOST_CHECK(!IsRecordScript(CScript() << OP_RETURN << ParseHex("deadbeef"), payload));
    BOOST_CHECK(!IsRecordScript(GetScriptForDestination(key), payload));

    // Refused on encode
    NameRecord bad;
    bad.xaddr["btc"] = "x";
    BOOST_CHECK(!EncodeRecord(bad, data, err));
    bad = NameRecord();
    bad.xaddr["BTC"] = "has space";
    BOOST_CHECK(!EncodeRecord(bad, data, err));
    bad = NameRecord();
    bad.fHasAddress = true;
    bad.address = "notanaddress";
    BOOST_CHECK(!EncodeRecord(bad, data, err));
    bad = NameRecord();
    bad.hash = "Qmnothash";
    BOOST_CHECK(!EncodeRecord(bad, data, err));
    bad = NameRecord();
    bad.xaddr["BTC"] = std::string(40, 'b');
    bad.xaddr["SIS"] = std::string(40, 's');
    BOOST_CHECK(!EncodeRecord(bad, data, err));
    BOOST_CHECK(err.find("at most") != std::string::npos);

    // Refused on decode
    std::vector<unsigned char> raw = {'N', 'M', 'R', 2};
    BOOST_CHECK(!DecodeRecord(raw, d, err));                            // unknown version
    raw = {'N', 'M', 'R', 1, RECORD_ADDR, 21, 0};
    BOOST_CHECK(!DecodeRecord(raw, d, err));                            // cut short
    raw = {'N', 'M', 'R', 1, RECORD_XADDR, 3, 'B', 'T', 'C'};
    BOOST_CHECK(!DecodeRecord(raw, d, err));                            // no colon
    raw = {'X', 'M', 'R', 1};
    BOOST_CHECK(!DecodeRecord(raw, d, err));
    std::vector<unsigned char> two = {'N', 'M', 'R', 1};
    for (int i = 0; i < 2; i++) {
        two.push_back(RECORD_ADDR); two.push_back(21); two.push_back(0);
        for (int k = 0; k < 20; k++) two.push_back(k);
    }
    BOOST_CHECK(!DecodeRecord(two, d, err));                            // two addresses
    // Unknown entry types are skipped, not refused
    raw = {'N', 'M', 'R', 1, 0x7f, 2, 'h', 'i', RECORD_XADDR, 5, 'S', 'I', 'S', ':', 'x'};
    BOOST_CHECK_MESSAGE(DecodeRecord(raw, d, err), err);
    BOOST_CHECK_EQUAL(d.unknownTypes.size(), 1U);
    BOOST_CHECK_EQUAL(d.xaddr["SIS"], "x");
}

BOOST_AUTO_TEST_CASE(names_record_in_transaction)
{
    SelectParams(CBaseChainParams::MAIN);
    const std::string owner = N("ALICE") + "!";
    CKeyID a(uint160(ParseHex("0102030405060708090a0b0c0d0e0f1011121314")));
    CKeyID b(uint160(ParseHex("2122232425262728292a2b2c2d2e2f3031323334")));
    CKeyID target(uint160(ParseHex("4142434445464748494a4b4c4d4e4f5051525354")));

    NameRecord r;
    r.fHasAddress = true;
    r.address = EncodeDestination(target);
    CScript recordScript;
    std::string err;
    BOOST_CHECK(RecordScript(r, recordScript, err));

    CTxOut prevOwner(0, OwnerScript(owner, a));
    CTxOut prevCoin(5 * COIN, GetScriptForDestination(a));

    CMutableTransaction mtx;
    mtx.vin.resize(2);
    mtx.vin[0].prevout = COutPoint(uint256S("01"), 0);
    mtx.vin[1].prevout = COutPoint(uint256S("02"), 0);
    mtx.vout.push_back(CTxOut(4 * COIN, GetScriptForDestination(a)));
    mtx.vout.push_back(CTxOut(0, OwnerScript(owner, a)));
    mtx.vout.push_back(CTxOut(0, recordScript));
    std::vector<CTxOut> prev = {prevCoin, prevOwner};

    NameRecord got;
    std::string detail;
    // Self-move with a record: counts
    BOOST_CHECK(RecordFromTransaction(CTransaction(mtx), 1, owner, &prev, got, detail) == RecordStatus::VALID);
    BOOST_CHECK_EQUAL(got.address, r.address);

    // Spent outputs unknown
    BOOST_CHECK(RecordFromTransaction(CTransaction(mtx), 1, owner, nullptr, got, detail) == RecordStatus::UNVERIFIABLE);

    // Sent to another address with a record (a seller's record on a sale): ignored
    CMutableTransaction sale = mtx;
    sale.vout[1] = CTxOut(0, OwnerScript(owner, b));
    BOOST_CHECK(RecordFromTransaction(CTransaction(sale), 1, owner, &prev, got, detail) == RecordStatus::NOT_SELF_MOVE);
    BOOST_CHECK(got.IsEmpty());

    // The buyer pays from the receiving address in the same transaction: still not the owner token's own move
    std::vector<CTxOut> prevBuyer = {CTxOut(5 * COIN, GetScriptForDestination(b)), prevOwner};
    BOOST_CHECK(RecordFromTransaction(CTransaction(sale), 1, owner, &prevBuyer, got, detail) == RecordStatus::NOT_SELF_MOVE);

    // Owner token not among the spent outputs (issued here)
    std::vector<CTxOut> prevNoOwner = {prevCoin, prevCoin};
    BOOST_CHECK(RecordFromTransaction(CTransaction(mtx), 1, owner, &prevNoOwner, got, detail) == RecordStatus::NOT_SELF_MOVE);

    // No record
    CMutableTransaction plain = mtx;
    plain.vout.pop_back();
    BOOST_CHECK(RecordFromTransaction(CTransaction(plain), 1, owner, &prev, got, detail) == RecordStatus::NONE);

    // Two records
    CMutableTransaction tworec = mtx;
    tworec.vout.push_back(CTxOut(0, recordScript));
    BOOST_CHECK(RecordFromTransaction(CTransaction(tworec), 1, owner, &prev, got, detail) == RecordStatus::AMBIGUOUS);

    // Owner tokens of two names in one transaction
    CMutableTransaction twonames = mtx;
    twonames.vout.push_back(CTxOut(0, OwnerScript(N("BOB") + "!", a)));
    BOOST_CHECK(RecordFromTransaction(CTransaction(twonames), 1, owner, &prev, got, detail) == RecordStatus::AMBIGUOUS);

    // A sub-name issued in the same transaction: its new owner token (created, not moved) doesn't make the parent's record
    // ambiguous, so registering ALICE.RVN/PAY can carry the record of ALICE.RVN forward
    CMutableTransaction subname = mtx;
    CScript issuedOwner = GetScriptForDestination(a);
    CNewAsset(N("ALICE") + "/PAY", COIN).ConstructOwnerTransaction(issuedOwner);
    subname.vout.push_back(CTxOut(0, issuedOwner));
    BOOST_CHECK(RecordFromTransaction(CTransaction(subname), 1, owner, &prev, got, detail) == RecordStatus::VALID);
    BOOST_CHECK_EQUAL(got.address, r.address);

    // An owner token of an asset that is no name doesn't count against it
    CMutableTransaction other = mtx;
    other.vout.push_back(CTxOut(0, OwnerScript("OTHERASSET!", a)));
    BOOST_CHECK(RecordFromTransaction(CTransaction(other), 1, owner, &prev, got, detail) == RecordStatus::VALID);

    // Bad record bytes
    CMutableTransaction badrec = mtx;
    badrec.vout[2] = CTxOut(0, CScript() << OP_RETURN << std::vector<unsigned char>{'N', 'M', 'R', 1, RECORD_ADDR, 1});
    BOOST_CHECK(RecordFromTransaction(CTransaction(badrec), 1, owner, &prev, got, detail) == RecordStatus::BAD_FORMAT);

    // Moving to another address of the same wallet ends the record too (the rule sees addresses, not wallets)
    CMutableTransaction moved = plain;
    moved.vout[1] = CTxOut(0, OwnerScript(owner, b));
    BOOST_CHECK(RecordFromTransaction(CTransaction(moved), 1, owner, &prev, got, detail) == RecordStatus::NONE);
}


// names_vectors.json: the same file on both chains, "{S}" standing for the name suffix

static std::string Sub(std::string s)
{
    for (size_t pos; (pos = s.find("{S}")) != std::string::npos; ) s.replace(pos, 3, NameSuffix());
    return s;
}

static NameRecord VectorRecord(const UniValue& v)
{
    NameRecord r;
    const UniValue& a = find_value(v, "address");
    if (!a.isNull()) {
        uint160 h;
        std::vector<unsigned char> b = ParseHex(find_value(a, "hash160").get_str());
        BOOST_REQUIRE_EQUAL(b.size(), 20U);
        std::copy(b.begin(), b.end(), h.begin());
        int kind = find_value(a, "kind").get_int();
        CTxDestination dest;
        if (kind == 0) dest = CKeyID(h);
        else if (kind == 1) dest = CScriptID(h);
        else dest = CAssetAuthID(h);
        r.fHasAddress = true;
        r.address = EncodeDestination(dest);
    }
    const UniValue& x = find_value(v, "xaddr");
    if (!x.isNull())
        for (const std::string& chain : x.getKeys()) r.xaddr[chain] = x[chain].get_str();
    if (!find_value(v, "ipfs_hash").isNull()) r.hash = find_value(v, "ipfs_hash").get_str();
    if (!find_value(v, "txid").isNull()) { r.hash = find_value(v, "txid").get_str(); r.fHashIsTxid = true; }
    return r;
}

static void CheckSameRecord(const NameRecord& got, const NameRecord& want, const std::string& id)
{
    BOOST_CHECK_MESSAGE(got.fHasAddress == want.fHasAddress && got.address == want.address, id);
    BOOST_CHECK_MESSAGE(got.xaddr == want.xaddr, id);
    BOOST_CHECK_MESSAGE(got.hash == want.hash && got.fHashIsTxid == want.fHashIsTxid, id);
}

BOOST_AUTO_TEST_CASE(names_vectors)
{
    SelectParams(CBaseChainParams::MAIN);
    UniValue all;
    BOOST_REQUIRE(all.read(std::string(json_tests::names_vectors, json_tests::names_vectors + sizeof(json_tests::names_vectors))));

    for (const UniValue& v : all["parse"].getValues()) {
        std::string input = Sub(v["input"].get_str()), c, err;
        if (v.exists("canonical")) {
            BOOST_CHECK_MESSAGE(ParseName(input, c, err), input + ": " + err);
            BOOST_CHECK_EQUAL(c, Sub(v["canonical"].get_str()));
        } else {
            BOOST_CHECK_MESSAGE(!ParseName(input, c, err), input);
            BOOST_CHECK_MESSAGE(err.find(Sub(v["error_contains"].get_str())) != std::string::npos, input + ": " + err);
        }
    }

    for (const UniValue& v : all["non_ascii"].getValues()) {
        std::vector<unsigned char> b = ParseHex(v["label_hex"].get_str());
        std::string label(b.begin(), b.end()), c, err;
        int nForeign = -1;
        BOOST_CHECK_EQUAL(AsciiLookalike(label, nForeign), v["lookalike"].get_str());
        if (!v["lookalike"].get_str().empty()) BOOST_CHECK_EQUAL(nForeign, v["foreign"].get_int());
        BOOST_CHECK(!ParseName(label + NameSuffix(), c, err));
        for (const UniValue& want : v["error_contains"].getValues())
            BOOST_CHECK_MESSAGE(err.find(Sub(want.get_str())) != std::string::npos, v["comment"].get_str() + ": " + err);
        if (v.exists("error_lacks"))
            for (const UniValue& lack : v["error_lacks"].getValues())
                BOOST_CHECK_MESSAGE(err.find(lack.get_str()) == std::string::npos, v["comment"].get_str() + ": " + err);
    }

    for (const UniValue& v : all["skeleton"].getValues()) {
        const std::string a = v[0].get_str(), b = v[1].get_str();
        BOOST_CHECK_MESSAGE((Skeleton(a) == Skeleton(b)) == v[2].get_bool(), a + " / " + b);
    }
    for (const UniValue& v : all["confusable"].getValues()) {
        const std::string a = Sub(v[0].get_str()), b = Sub(v[1].get_str());
        BOOST_CHECK_MESSAGE(AreConfusable(a, b) == v[2].get_bool(), a + " / " + b);
    }

    for (const UniValue& v : all["records"].getValues()) {
        const std::string hex = v["hex"].get_str();
        NameRecord want = VectorRecord(v["record"]), got;
        std::vector<unsigned char> data;
        std::string err;
        BOOST_CHECK_MESSAGE(EncodeRecord(want, data, err), hex + ": " + err);
        BOOST_CHECK_EQUAL(HexStr(data), hex);
        BOOST_CHECK_MESSAGE(DecodeRecord(ParseHex(hex), got, err), hex + ": " + err);
        CheckSameRecord(got, want, hex);
        BOOST_CHECK(got.unknownTypes.empty());
        CScript script;
        BOOST_CHECK(RecordScript(want, script, err));
        std::vector<unsigned char> payload;
        BOOST_CHECK(IsRecordScript(script, payload));
        BOOST_CHECK_EQUAL(HexStr(payload), hex);
    }

    for (const UniValue& v : all["record_unknown_types"].getValues()) {
        const std::string hex = v["hex"].get_str();
        NameRecord got;
        std::string err;
        BOOST_CHECK_MESSAGE(DecodeRecord(ParseHex(hex), got, err), hex + ": " + err);
        CheckSameRecord(got, VectorRecord(v["record"]), hex);
        std::vector<int> want;
        for (const UniValue& t : v["unknown_types"].getValues()) want.push_back(t.get_int());
        BOOST_CHECK_MESSAGE(got.unknownTypes == want, hex);
    }

    for (const UniValue& v : all["record_decode_errors"].getValues()) {
        const std::string hex = v["hex"].get_str();
        NameRecord got;
        std::string err;
        BOOST_CHECK_MESSAGE(!DecodeRecord(ParseHex(hex), got, err), hex);
        BOOST_CHECK_EQUAL(err, v["error"].get_str());
    }

    for (const UniValue& v : all["record_encode_errors"].getValues()) {
        std::vector<unsigned char> data;
        std::string err;
        BOOST_CHECK(!EncodeRecord(VectorRecord(v["record"]), data, err));
        BOOST_CHECK_MESSAGE(err.find(v["error_contains"].get_str()) != std::string::npos, err);
    }
}

BOOST_AUTO_TEST_SUITE_END()
