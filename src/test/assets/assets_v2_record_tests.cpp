// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <assets/assetdb.h>
#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/restricteddb.h>

#include <test/data/assets_v2_record.json.h>
#include <test/test_raven.h>

#include <amount.h>
#include <base58.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <policy/policy.h>
#include <script/standard.h>
#include <streams.h>
#include <univalue.h>
#include <utilstrencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <limits>

namespace {

const std::string HASH_A(32, 'a');
const std::string HASH_B(32, 'b');

//! Vectors of one group of the joint specification
UniValue Group(const std::string& name)
{
    UniValue all;
    BOOST_REQUIRE(all.read(std::string(json_tests::assets_v2_record, json_tests::assets_v2_record + sizeof(json_tests::assets_v2_record))));
    const UniValue& groups = find_value(all.get_obj(), "groups");
    for (unsigned int i = 0; i < groups.size(); i++)
        if (find_value(groups[i].get_obj(), "group").get_str() == name)
            return find_value(groups[i].get_obj(), "vectors");
    return UniValue(UniValue::VARR);
}

std::string Reject(const UniValue& expect)
{
    const UniValue& valid = find_value(expect.get_obj(), "valid");
    return valid.isBool() && valid.get_bool() ? "" : find_value(expect.get_obj(), "reject").get_str();
}

CScript KeyScript(unsigned char c = 0x11)
{
    return GetScriptForDestination(CKeyID(uint160(std::vector<unsigned char>(20, c))));
}

CNewAsset Record(int nIssueVersion = 2, bool fReissuable = true, bool fMetadataMutable = true, bool fRemintable = true)
{
    CNewAsset asset("ACME", 100 * COIN, 0, fReissuable ? 1 : 0, 0, "");
    asset.nIssueVersion = nIssueVersion;
    asset.nRecordVersion = nIssueVersion;
    if (nIssueVersion == 2) {
        asset.nMetadataMutable = fMetadataMutable ? 1 : 0;
        asset.nRemintable = fRemintable ? 1 : 0;
    }
    return asset;
}

CReissueAsset Update(const CNewAsset& record, AssetUpdateOperation op, CAmount nAmount = 0)
{
    CReissueAsset update;
    update.strName = record.strName;
    update.nVersion = 2;
    update.nOperation = (int8_t)op;
    update.nAmount = nAmount;
    update.nUnits = -1;
    update.nReissuable = record.IsReissuable();
    update.nMetadataMutable = record.IsMetadataMutable();
    update.nRemintable = record.IsRemintable();
    return update;
}

std::string Apply(const CNewAsset& record, const CReissueAsset& update, CNewAsset* result = nullptr)
{
    CNewAsset after;
    std::string reject;
    const bool ok = ApplyAssetUpdate(record, update, after, reject);
    BOOST_CHECK_EQUAL(ok, reject.empty());
    if (result)
        *result = after;
    return reject;
}

CTxOut UpdateOut(const CReissueAsset& update, CAmount nValue = 0)
{
    CScript script = KeyScript();
    update.ConstructTransaction(script);
    return CTxOut(nValue, script);
}

CTxOut IssueOut(const CNewAsset& asset, CAmount nValue = 0)
{
    CScript script = KeyScript();
    asset.ConstructTransaction(script);
    return CTxOut(nValue, script);
}

CTxOut OwnerOut(const std::string& name)
{
    CScript script = KeyScript();
    CNewAsset(name, COIN).ConstructOwnerTransaction(script);
    return CTxOut(0, script);
}

CTxOut TransferOut(const std::string& name, CAmount nAmount, const CScript& base = KeyScript())
{
    CScript script = base;
    CAssetTransfer(name, nAmount).ConstructTransaction(script);
    return CTxOut(0, script);
}

CTxOut BurnOut(const std::string& address, CAmount nValue)
{
    return CTxOut(nValue, GetScriptForDestination(DecodeDestination(address)));
}

CTransaction Tx(const std::vector<CTxOut>& vout)
{
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint(uint256S("01"), 0));
    tx.vout = vout;
    return CTransaction(tx);
}

std::string Form(const std::vector<CTxOut>& vout, bool fAssetsV2)
{
    const CTransaction tx = Tx(vout);
    CValidationState state;
    BOOST_CHECK_EQUAL(CheckTransaction(tx, state), true); // context free: both readings are possible
    if (ContextualCheckAssetForm(tx, state, fAssetsV2, false, true))
        return "";
    return state.GetRejectReason();
}

std::vector<CTxOut> ReissueTx(const CReissueAsset& update, CAmount nBurn, const std::string& owner)
{
    return {BurnOut(GetParams().ReissueAssetBurnAddress(), nBurn), TransferOut(owner, COIN), UpdateOut(update)};
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(assets_v2_record_tests, TestingSetup)

BOOST_AUTO_TEST_CASE(vectors_issue)
{
    const UniValue vectors = Group("ISSUE");
    BOOST_CHECK_EQUAL(vectors.size(), 24U);
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i].get_obj();
        const std::string id = find_value(v, "id").get_str();
        const std::vector<unsigned char> data = ParseHex(find_value(find_value(v, "input").get_obj(), "payload").get_str());
        CNewAsset asset;
        std::string reject;
        const bool ok = DecodeIssueV2(data, asset, reject);
        BOOST_CHECK_MESSAGE(ok == reject.empty(), id);
        BOOST_CHECK_MESSAGE(reject == Reject(find_value(v, "expect")), id + ": " + reject);
        if (ok) {
            BOOST_CHECK_MESSAGE(EncodeIssueV2(asset) == data, id);
            BOOST_CHECK_MESSAGE(asset.nIssueVersion == 2 && asset.nRecordVersion == 2, id);
        }
    }
}

BOOST_AUTO_TEST_CASE(vectors_update)
{
    const UniValue vectors = Group("UPDATE");
    BOOST_CHECK_EQUAL(vectors.size(), 17U);
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i].get_obj();
        const std::string id = find_value(v, "id").get_str();
        const std::vector<unsigned char> data = ParseHex(find_value(find_value(v, "input").get_obj(), "payload").get_str());
        CReissueAsset update;
        std::string reject;
        const bool ok = DecodeUpdateV2(data, update, reject);
        BOOST_CHECK_MESSAGE(ok == reject.empty(), id);
        BOOST_CHECK_MESSAGE(reject == Reject(find_value(v, "expect")), id + ": " + reject);
        if (ok)
            BOOST_CHECK_MESSAGE(EncodeUpdateV2(update) == data, id);
    }
}

BOOST_AUTO_TEST_CASE(vectors_flags)
{
    const UniValue vectors = Group("FLAGS");
    BOOST_CHECK_EQUAL(vectors.size(), 8U);
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i].get_obj();
        const std::string id = find_value(v, "id").get_str();
        const UniValue& input = find_value(v, "input").get_obj();
        const UniValue& before = find_value(input, "before").get_obj();
        const UniValue& after = find_value(input, "update_flags").get_obj();
        const CNewAsset record = Record(find_value(input, "issue_version").get_int(), find_value(before, "reissuable").get_int(),
                                        find_value(before, "metadata_mutable").get_int(), find_value(before, "remintable").get_int());
        BOOST_CHECK_MESSAGE(record.IsMetadataMutable() == (find_value(before, "metadata_mutable").get_int() != 0), id);
        BOOST_CHECK_MESSAGE(record.IsRemintable() == (find_value(before, "remintable").get_int() != 0), id);
        // The vector is about flags only. A reissue of 0 units is the operation without other conditions, except that the
        // asset is reissuable; a metadata update wants a change. The flag rules come first.
        CReissueAsset update = Update(record, record.IsReissuable() ? AssetUpdateOperation::REISSUE : AssetUpdateOperation::METADATA);
        update.nReissuable = find_value(after, "reissuable").get_int();
        update.nMetadataMutable = find_value(after, "metadata_mutable").get_int();
        update.nRemintable = find_value(after, "remintable").get_int();
        CNewAsset result;
        const std::string reject = Apply(record, update, &result);
        BOOST_CHECK_MESSAGE(reject == Reject(find_value(v, "expect")), id + ": " + reject);
        if (reject.empty()) {
            BOOST_CHECK_EQUAL((int)result.nRecordVersion, 2);
            BOOST_CHECK_EQUAL((int)result.nIssueVersion, (int)record.nIssueVersion);
            BOOST_CHECK_EQUAL((int)result.nMetadataMutable, (int)update.nMetadataMutable);
        }
    }
}

BOOST_AUTO_TEST_CASE(vectors_remint)
{
    const UniValue vectors = Group("REMINT");
    BOOST_CHECK_EQUAL(vectors.size(), 7U);
    CNewAsset record;
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i].get_obj();
        const std::string id = find_value(v, "id").get_str();
        const UniValue& input = find_value(v, "input").get_obj();
        const UniValue& expect = find_value(v, "expect").get_obj();
        const std::string operation = find_value(input, "operation").get_str();
        const CAmount amount = find_value(input, "amount").get_int64();
        std::string reject;
        if (operation == "issue") {
            record = Record();
            record.nAmount = amount;
        } else if (operation == "burn") {
            ApplyAssetBurn(record, amount);
        } else {
            CNewAsset result;
            reject = Apply(record, Update(record, AssetUpdateOperation::REMINT, amount), &result);
            if (reject.empty())
                record = result;
        }
        BOOST_CHECK_MESSAGE(reject == Reject(find_value(v, "expect")), id + ": " + reject);
        BOOST_CHECK_MESSAGE(record.nAmount == find_value(expect, "total").get_int64(), id);
        BOOST_CHECK_MESSAGE(record.nBurnedTotal == find_value(expect, "burned_total").get_int64(), id);
        BOOST_CHECK_MESSAGE(record.nCurrentlyBurned == find_value(expect, "currently_burned").get_int64(), id);
        BOOST_CHECK_MESSAGE(record.nBurnedTotal - record.nCurrentlyBurned == find_value(expect, "reminted_total").get_int64(), id);
        BOOST_CHECK_MESSAGE(record.nAmount - record.nCurrentlyBurned == find_value(expect, "circulating").get_int64(), id);
    }
}

//! P2PKH vectors. S and A bases with any letter are the business of the branches that add those outputs
BOOST_AUTO_TEST_CASE(vectors_envelope)
{
    const UniValue vectors = Group("ENV");
    BOOST_CHECK_EQUAL(vectors.size(), 32U);
    int nChecked = 0, nRefused = 0;
    for (unsigned int i = 0; i < vectors.size(); i++) {
        const UniValue& v = vectors[i].get_obj();
        const std::string id = find_value(v, "id").get_str();
        const std::vector<unsigned char> bytes = ParseHex(find_value(find_value(v, "input").get_obj(), "script").get_str());
        const CScript script(bytes.begin(), bytes.end());
        const UniValue& expect = find_value(v, "expect").get_obj();
        const std::string cls = find_value(expect, "class").get_str();
        const std::string letter = cls == "asset" ? find_value(expect, "letter").get_str() : "";
        const bool fV2 = letter == "Q" || letter == "R";
        std::string reject;
        if (cls == "asset" && find_value(expect, "base").get_str() != "K") {
            if (fV2) {
                // Not enabled on this branch: refused when active, never read as an asset
                BOOST_CHECK_MESSAGE(script.HasAssetV2Letter() && !script.IsAssetV2Script(), id);
                BOOST_CHECK_MESSAGE(!CheckAssetV2Output(CTxOut(0, script), reject) && reject == "bad-asset-v2-envelope", id);
                nRefused++;
            }
            continue;
        }
        if (cls != "asset")
            continue;
        int nType = 0, nStart = 0;
        bool fOwner = false;
        BOOST_CHECK_MESSAGE(script.HasAssetV2Letter() == fV2, id);
        BOOST_CHECK_MESSAGE(script.IsAssetScript(nType, fOwner, nStart) == !fV2, id); // legacy parser
        BOOST_CHECK_MESSAGE(script.IsAssetScript(nType, fOwner, nStart, true), id);
        BOOST_CHECK_MESSAGE(nStart == find_value(expect, "data_offset").get_int(), id);
        BOOST_CHECK_MESSAGE(CheckAssetV2Output(CTxOut(0, script), reject), id);
        BOOST_CHECK_MESSAGE(script.IsAnyAssetScript(), id);
        nChecked++;
    }
    BOOST_CHECK_EQUAL(nChecked, 8);
    BOOST_CHECK_EQUAL(nRefused, 4);
}

BOOST_AUTO_TEST_CASE(vectors_burn_addresses)
{
    const UniValue vectors = Group("BURN");
    for (const std::string& network : {std::string("rvn"), std::string("test")}) {
        SelectParams(network == "rvn" ? CBaseChainParams::MAIN : CBaseChainParams::REGTEST);
        std::set<std::string> addresses;
        for (unsigned int i = 0; i < vectors.size(); i++) {
            const UniValue& v = vectors[i].get_obj();
            if (find_value(find_value(v, "input").get_obj(), "network").get_str() != network)
                continue;
            const std::string address = find_value(find_value(v, "expect").get_obj(), "address").get_str();
            BOOST_CHECK_MESSAGE(GetParams().IsBurnAddress(address), address);
            BOOST_CHECK_MESSAGE(IsValidDestinationString(address, GetParams()), address);
            addresses.insert(address);
            const UniValue& script = find_value(find_value(v, "expect").get_obj(), "script");
            if (script.isStr()) {
                const CScript s = GetScriptForDestination(DecodeDestination(address));
                BOOST_CHECK_EQUAL(HexStr(s.begin(), s.end()), script.get_str());
            }
        }
        BOOST_CHECK(addresses.count(GetParams().BurnMintAddress()));
        BOOST_CHECK(addresses.count(GetParams().IssueMineableAssetBurnAddress()));
        BOOST_CHECK_EQUAL(addresses.size(), 12U);
    }
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(vectors_digest)
{
    const UniValue vectors = Group("DIGEST");
    BOOST_CHECK_EQUAL(vectors.size(), 1U);
    const UniValue& v = vectors[0].get_obj();
    const UniValue& array = find_value(find_value(v, "input").get_obj(), "lines");
    std::vector<std::string> lines;
    for (unsigned int i = 0; i < array.size(); i++)
        lines.push_back(array[i].get_str());
    BOOST_CHECK_EQUAL(AssetStateDigest(lines), find_value(find_value(v, "expect").get_obj(), "sha256").get_str());

    // The asset line of the vector, from a record
    CNewAsset asset("ACME", 100000000000, 0, 1, 1, "");
    const std::vector<unsigned char> hash = ParseHex("122051c87ba0b5f1bc07f19513007f22f4a9dd9211560d416094cd15de1e5080f311");
    asset.strIPFSHash.assign(hash.begin(), hash.end());
    asset.nIssueVersion = asset.nRecordVersion = 2;
    asset.nMetadataMutable = asset.nRemintable = 1;
    asset.nBurnedTotal = 5000000000;
    asset.nCurrentlyBurned = 1000000000;
    BOOST_CHECK_EQUAL(AssetDigestLine(asset), lines[0]);
}

BOOST_AUTO_TEST_CASE(hash_fields)
{
    const std::string cid0 = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E";
    const std::string txid = "00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f";
    std::string hash = DecodeAssetHashText(cid0);
    BOOST_CHECK_EQUAL(hash.size(), 34U);
    BOOST_CHECK_EQUAL(EncodeAssetHashText(hash), cid0);
    BOOST_CHECK_EQUAL(EncodeAssetHashField(hash).size(), 34U);
    hash = DecodeAssetHashText(txid);
    BOOST_CHECK_EQUAL(hash.size(), 32U);
    BOOST_CHECK_EQUAL(EncodeAssetHashText(hash), txid);
    BOOST_CHECK_EQUAL(HexStr(EncodeAssetHashField(hash)), "5420" + txid);

    // CIDv1, both codecs and hash functions
    for (const char* prefix : {"01551220", "01701220", "01551e20", "01701e20"}) {
        const std::vector<unsigned char> bytes = ParseHex(std::string(prefix) + txid);
        hash.assign(bytes.begin(), bytes.end());
        BOOST_CHECK(IsAssetHashV2(hash));
        const std::string text = EncodeAssetHashText(hash);
        BOOST_CHECK_EQUAL(text.size(), 59U);
        BOOST_CHECK(text[0] == 'b' && text.find('=') == std::string::npos);
        BOOST_CHECK(DecodeAssetHashText(text) == hash);
        BOOST_CHECK_EQUAL(HexStr(EncodeAssetHashField(hash)), "0124" + std::string(prefix) + txid);
        std::string upper = text;
        for (char& c : upper) c = toupper(c);
        BOOST_CHECK_EQUAL(DecodeAssetHashText(upper), "");
    }
    for (const char* prefix : {"00551220", "01711220", "01551320", "0155121f"}) {
        const std::vector<unsigned char> bytes = ParseHex(std::string(prefix) + txid);
        hash.assign(bytes.begin(), bytes.end());
        BOOST_CHECK(!IsAssetHashV2(hash));
        BOOST_CHECK_EQUAL(EncodeAssetHashText(hash), "");
    }
    // A known CIDv1 (raw, sha2-256 of "hello world")
    hash = DecodeAssetHashText("bafkreifzjut3te2nhyekklss27nh3k72ysco7y32koao5eei66wof36n5e");
    BOOST_CHECK_EQUAL(HexStr(hash), "01551220b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9");
    for (const std::string& bad : {std::string(), std::string("Qm"), std::string(46, '1'), std::string(64, 'x'), "b" + std::string(58, '1'), "b" + std::string(58, 'a')})
        BOOST_CHECK_EQUAL(DecodeAssetHashText(bad), "");
}

BOOST_AUTO_TEST_CASE(envelope_bytes)
{
    // Every length the data can have, the push length 0x72 included: the legacy parser takes it for the "r" of the marker
    bool fSeen114 = false, fSeenLong = false;
    for (size_t nName = 3; nName <= 30; nName++) {
        for (int nHashes = 0; nHashes < 16; nHashes++) {
            CReissueAsset update = Update(Record(), AssetUpdateOperation::METADATA);
            update.strName = std::string(nName, 'A');
            const std::vector<std::string> hashes = {"", HASH_A, std::string("\x12\x20") + HASH_A, std::string("\x01\x55\x12\x20") + HASH_A};
            update.strIPFSHash = hashes[nHashes % 4];
            update.strPermanentIPFSHash = hashes[nHashes / 4];
            const CScript script = UpdateOut(update).scriptPubKey;
            CReissueAsset back;
            std::string reject;
            BOOST_CHECK_MESSAGE(script.IsAssetV2Script(), strprintf("%d %d", nName, nHashes));
            BOOST_CHECK_MESSAGE(UpdateV2FromScript(script, back, reject), reject);
            BOOST_CHECK(back.strName == update.strName && back.strIPFSHash == update.strIPFSHash && back.strPermanentIPFSHash == update.strPermanentIPFSHash);
            BOOST_CHECK(!script.IsAssetScript());
            fSeen114 = fSeen114 || (script[26] == OP_PUSHDATA1 && script[27] == 0x72);
            fSeenLong = fSeenLong || script[26] == OP_PUSHDATA1;
        }
    }
    BOOST_CHECK(fSeen114 && fSeenLong);

    // Anything but the one encoding has the letter but isn't the script
    const CScript good = UpdateOut(Update(Record(), AssetUpdateOperation::REISSUE)).scriptPubKey;
    std::vector<CScript> bad;
    bad.emplace_back(good.begin(), good.end() - 1); // no OP_DROP
    CScript script = good;
    script << OP_DROP;
    bad.push_back(script);
    script = good;
    script.back() = OP_NOP;
    bad.push_back(script);
    const std::vector<unsigned char> data(good.begin() + 27, good.end() - 1);
    for (int nPush : {1, 2, 4}) { // longer pushes of the same data
        script = KeyScript();
        script.push_back(OP_RVN_ASSET);
        script.push_back(nPush == 1 ? OP_PUSHDATA1 : nPush == 2 ? OP_PUSHDATA2 : OP_PUSHDATA4);
        for (int i = 0; i < nPush; i++)
            script.push_back(i == 0 ? data.size() : 0);
        script.insert(script.end(), data.begin(), data.end());
        script.push_back(OP_DROP);
        bad.push_back(script);
    }
    script = good;
    script[26] += 1; // push over the end
    bad.push_back(script);
    script = good;
    script[23] = OP_EQUAL; // P2AH base
    script[24] = OP_NIP;
    bad.push_back(script);
    for (const CScript& s : bad) {
        std::string reject;
        BOOST_CHECK_MESSAGE(s.HasAssetV2Letter(), HexStr(s.begin(), s.end()));
        BOOST_CHECK(!s.IsAssetV2Script() && !s.IsAnyAssetScript());
        BOOST_CHECK(!CheckAssetV2Output(CTxOut(0, s), reject));
        BOOST_CHECK_EQUAL(reject, "bad-asset-v2-envelope");
    }

    // Bytes that only look like it behind something else are not ours
    for (unsigned char first : {(unsigned char)OP_RETURN, (unsigned char)OP_NOP}) {
        script = good;
        script[0] = first;
        BOOST_CHECK(!script.HasAssetV2Letter());
    }
    // Truncation never reads past the end
    for (size_t n = 0; n < good.size(); n++) {
        script = CScript(good.begin(), good.begin() + n);
        BOOST_CHECK(!script.IsAssetV2Script());
        script.HasAssetV2Letter();
    }
}

//! The reading before activation is that of the base release, and no burn counts through the letters
BOOST_AUTO_TEST_CASE(form_by_state)
{
    const CNewAsset record = Record();
    const CReissueAsset update = Update(record, AssetUpdateOperation::REISSUE, COIN);
    const std::vector<CTxOut> vout = ReissueTx(update, 100 * COIN, "ACME!");
    BOOST_CHECK_EQUAL(Form(vout, true), "");
    BOOST_CHECK_EQUAL(Form(vout, false), "bad-txns-op-rvn-asset-not-in-right-script-location");

    // Without the letters there is nothing to check
    CValidationState state;
    BOOST_CHECK(ContextualCheckAssetForm(Tx({TransferOut("ACME", COIN)}), state, true, false, true));
    BOOST_CHECK(ContextualCheckAssetForm(Tx({TransferOut("ACME", COIN)}), state, false, false, true));

    // A legacy issuance never looked at what else is in the transaction: before activation an output with the letter is
    // a coin there. After it, it is a second issuance
    const CNewAsset legacy("ACME", 100 * COIN, 0, 1, 0, "");
    std::vector<CTxOut> issue = {BurnOut(GetParams().IssueAssetBurnAddress(), 500 * COIN), IssueOut(record, 5 * COIN), OwnerOut("ACME"), IssueOut(legacy)};
    BOOST_CHECK_EQUAL(Form(issue, false), "");
    BOOST_CHECK_EQUAL(Form(issue, true), "bad-txns-asset-issued-amount-isn't-zero");
    issue[1].nValue = 0;
    BOOST_CHECK_EQUAL(Form(issue, true), "bad-txns-failed-issue-asset-formatting-check");

    // The burn itself can't have the letter, although the script starts with the burn address
    CScript script = GetScriptForDestination(DecodeDestination(GetParams().IssueAssetBurnAddress()));
    record.ConstructTransaction(script);
    issue = {CTxOut(500 * COIN, script), OwnerOut("ACME"), IssueOut(legacy)};
    BOOST_CHECK_EQUAL(Form(issue, false), "bad-txns-issue-burn-not-found");

    // That coin of before activation is no asset afterwards
    const Coin coin(CTxOut(5 * COIN, IssueOut(record).scriptPubKey), 99, false);
    BOOST_CHECK(!coin.IsAsset(IsAssetsV2Coin(coin.nHeight, 100)));
    BOOST_CHECK(!coin.IsAsset(IsAssetsV2Coin(coin.nHeight, -1)));
    BOOST_CHECK(coin.IsAsset(IsAssetsV2Coin(coin.nHeight, 99)));
    BOOST_CHECK(!IsAssetsV2Coin(0x7FFFFFFF, -1));
    BOOST_CHECK(IsAssetsV2Coin(0x7FFFFFFF, 100));
}

BOOST_AUTO_TEST_CASE(form_issue)
{
    CNewAsset root = Record();
    std::vector<CTxOut> vout = {BurnOut(GetParams().IssueAssetBurnAddress(), 500 * COIN), OwnerOut("ACME"), IssueOut(root)};
    BOOST_CHECK_EQUAL(Form(vout, true), "");
    vout[0].nValue++;
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-issue-burn-not-found");
    vout[0].nValue--;
    vout[2].nValue = 1;
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-asset-issued-amount-isn't-zero");
    vout[2].nValue = 0;
    vout[1] = OwnerOut("ACMEX");
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-issue-owner-name-doesn't-match");
    vout[1] = TransferOut("ACME!", COIN);
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-bad-asset-transaction");

    // Sub-asset: the parent's owner token
    CNewAsset sub = Record();
    sub.strName = "ACME/SUB";
    vout = {BurnOut(GetParams().IssueSubAssetBurnAddress(), 100 * COIN), TransferOut("ACME!", COIN), OwnerOut("ACME/SUB"), IssueOut(sub)};
    BOOST_CHECK_EQUAL(Form(vout, true), "");
    vout[1] = TransferOut("OTHER!", COIN);
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-issue-new-asset-missing-owner-asset");

    // Uniques: one letter for all of them
    CNewAsset unique = Record();
    unique.strName = "ACME#1";
    unique.nAmount = COIN;
    unique.nReissuable = unique.nRemintable = 0;
    CNewAsset unique2 = unique;
    unique2.strName = "ACME#2";
    vout = {BurnOut(GetParams().IssueUniqueAssetBurnAddress(), 10 * COIN), TransferOut("ACME!", COIN), IssueOut(unique), IssueOut(unique2)};
    BOOST_CHECK_EQUAL(Form(vout, true), "");
    unique2.nIssueVersion = unique2.nRecordVersion = 1;
    vout[3] = IssueOut(unique2);
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-failed-unique-asset-formatting-check");
    std::swap(vout[2], vout[3]);
    BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-failed-unique-asset-formatting-check");

    // Restricted: verifier and the root's owner token
    CNewAsset restricted = Record();
    restricted.strName = "$ACME";
    CScript verifier;
    CNullAssetTxVerifierString("true").ConstructTransaction(verifier);
    vout = {BurnOut(GetParams().IssueRestrictedAssetBurnAddress(), 1500 * COIN), TransferOut("ACME!", COIN), CTxOut(0, verifier), IssueOut(restricted)};
    BOOST_CHECK_EQUAL(Form(vout, true), "");
    vout[2] = CTxOut(0, KeyScript());
    BOOST_CHECK_EQUAL(Form(vout, true), "Verifier string not found");

    // Coinbase
    CMutableTransaction cb;
    cb.vin.resize(1);
    cb.vin[0].scriptSig = CScript() << 1 << 1;
    cb.vout = {CTxOut(COIN, KeyScript()), OwnerOut("ACME"), IssueOut(root)};
    CValidationState state;
    BOOST_CHECK(!ContextualCheckAssetForm(CTransaction(cb), state, true, false, true));
    BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-coinbase-contains-asset-txes");
}

BOOST_AUTO_TEST_CASE(form_update)
{
    const CAmount burns[] = {100 * COIN, COIN, COIN / 10};
    for (int op = 1; op <= 3; op++) {
        CReissueAsset update = Update(Record(), (AssetUpdateOperation)op, op == 3 ? COIN : 0);
        BOOST_CHECK_EQUAL(AssetUpdateBurnAmount(op), burns[op - 1]);
        BOOST_CHECK_EQUAL(Form(ReissueTx(update, burns[op - 1], "ACME!"), true), "");
        // Exactly the burn (one unit more or less, and the burns of the other operations)
        for (CAmount burn : {burns[op - 1] - 1, burns[op - 1] + 1, burns[op % 3], burns[(op + 1) % 3]})
            BOOST_CHECK_EQUAL(Form(ReissueTx(update, burn, "ACME!"), true), "bad-txns-reissue-burn-outpoint-not-found");
        BOOST_CHECK_EQUAL(Form(ReissueTx(update, burns[op - 1], "OTHER!"), true), "bad-txns-reissue-owner-outpoint-not-found");

        std::vector<CTxOut> vout = ReissueTx(update, burns[op - 1], "ACME!");
        vout[2].nValue = 1;
        BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-asset-reissued-amount-isn't-zero");
        vout[2].nValue = 0;
        vout.push_back(CTxOut(COIN, KeyScript())); // not last
        BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-bad-asset-transaction");
        vout = ReissueTx(update, burns[op - 1], "ACME!");
        vout.insert(vout.begin(), vout.back()); // two of them
        BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-failed-reissue-asset-formatting-check");
        vout = ReissueTx(update, burns[op - 1], "ACME!");
        vout.insert(vout.begin(), UpdateOut(update));
        CReissueAsset legacy("ACME", 0, -1, 1, "");
        vout.back() = UpdateOut(legacy); // the last one a legacy one
        if (op == 1)
            BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-failed-reissue-asset-formatting-check");
        vout = {TransferOut("ACME!", COIN), UpdateOut(update)};
        BOOST_CHECK_EQUAL(Form(vout, true), "bad-txns-vout-size-to-small");
    }

    // Unique: the root's owner token. Restricted: without the $
    CReissueAsset update = Update(Record(), AssetUpdateOperation::METADATA);
    update.strName = "ACME/SUB#1";
    update.nReissuable = update.nRemintable = 0;
    BOOST_CHECK_EQUAL(AssetUpdateOwnerToken(update.strName), "ACME/SUB!");
    BOOST_CHECK_EQUAL(Form(ReissueTx(update, COIN, "ACME/SUB!"), true), "");
    BOOST_CHECK_EQUAL(Form(ReissueTx(update, COIN, "ACME!"), true), "bad-txns-reissue-owner-outpoint-not-found");
    update = Update(Record(), AssetUpdateOperation::METADATA);
    update.strName = "$ACME";
    BOOST_CHECK_EQUAL(AssetUpdateOwnerToken(update.strName), "ACME!");
    BOOST_CHECK_EQUAL(Form(ReissueTx(update, COIN, "ACME!"), true), "");
}

BOOST_AUTO_TEST_CASE(record_rules)
{
    CNewAsset result;

    // M-4
    for (AssetUpdateOperation op : {AssetUpdateOperation::REISSUE, AssetUpdateOperation::METADATA}) {
        CReissueAsset update = Update(Record(2, true, false), op);
        update.strIPFSHash = HASH_A;
        BOOST_CHECK_EQUAL(Apply(Record(2, true, false), update), "bad-asset-v2-metadata-immutable");
        update = Update(Record(), op);
        update.strIPFSHash = HASH_A;
        BOOST_CHECK_EQUAL(Apply(Record(), update, &result), "");
        BOOST_CHECK(result.GetMetadataHash() == HASH_A && result.strPermanentIPFSHash.empty());
        // the last change may lock it
        update.nMetadataMutable = 0;
        BOOST_CHECK_EQUAL(Apply(Record(), update, &result), "");
        BOOST_CHECK(result.GetMetadataHash() == HASH_A && !result.IsMetadataMutable());
    }
    // Mutable metadata with a fixed supply: only for assets issued so
    CReissueAsset update = Update(Record(2, false, true, false), AssetUpdateOperation::METADATA);
    update.strIPFSHash = HASH_B;
    BOOST_CHECK_EQUAL(Apply(Record(2, false, true, false), update), "");
    update = Update(Record(1, false), AssetUpdateOperation::METADATA);
    update.strIPFSHash = HASH_B;
    BOOST_CHECK_EQUAL(Apply(Record(1, false), update), "bad-asset-v2-metadata-immutable");

    // M-5
    CNewAsset record = Record(2, false, false, false);
    update = Update(record, AssetUpdateOperation::METADATA);
    update.strPermanentIPFSHash = HASH_A;
    BOOST_CHECK_EQUAL(Apply(record, update, &result), ""); // whatever the flags
    BOOST_CHECK(result.strPermanentIPFSHash == HASH_A && result.GetMetadataHash().empty());
    update.strPermanentIPFSHash = HASH_B;
    BOOST_CHECK_EQUAL(Apply(result, update), "bad-asset-v2-permanent");
    update.strPermanentIPFSHash = HASH_A;
    BOOST_CHECK_EQUAL(Apply(result, update), "bad-asset-v2-permanent"); // the same one neither
    record = Record(1, false);
    BOOST_CHECK_EQUAL(Apply(record, update), "bad-asset-v2-permanent"); // no current hash
    record.nHasIPFS = 1;
    record.strIPFSHash = HASH_B;
    BOOST_CHECK_EQUAL(Apply(record, update), "bad-asset-v2-permanent");
    update.strPermanentIPFSHash = HASH_B;
    BOOST_CHECK_EQUAL(Apply(record, update, &result), "");
    BOOST_CHECK(result.strPermanentIPFSHash == HASH_B && result.nRecordVersion == 2 && result.nIssueVersion == 1);
    BOOST_CHECK(!result.IsReissuable() && !result.IsMetadataMutable() && !result.IsRemintable());
    record = Record(1, true);
    update = Update(record, AssetUpdateOperation::METADATA);
    update.strPermanentIPFSHash = HASH_A;
    BOOST_CHECK_EQUAL(Apply(record, update), ""); // not fixed yet

    // M-6
    BOOST_CHECK_EQUAL(Apply(Record(), Update(Record(), AssetUpdateOperation::METADATA)), "bad-asset-v2-no-change");
    BOOST_CHECK_EQUAL(Apply(Record(1), Update(Record(1), AssetUpdateOperation::METADATA)), "bad-asset-v2-no-change");
    record = Record();
    record.nHasIPFS = 1;
    record.strIPFSHash = HASH_A;
    update = Update(record, AssetUpdateOperation::METADATA);
    update.strIPFSHash = HASH_A;
    BOOST_CHECK_EQUAL(Apply(record, update), "bad-asset-v2-no-change");
    update.strIPFSHash.clear();
    update.nRemintable = 0;
    BOOST_CHECK_EQUAL(Apply(record, update), "");

    // M-7
    update = Update(Record(2, false), AssetUpdateOperation::REISSUE, COIN);
    BOOST_CHECK_EQUAL(Apply(Record(2, false), update), "bad-asset-v2-not-reissuable");
    BOOST_CHECK_EQUAL(Apply(Record(), Update(Record(), AssetUpdateOperation::REISSUE, COIN / 10)), "bad-asset-v2-amount");
    update = Update(Record(), AssetUpdateOperation::REISSUE, COIN / 10);
    update.nUnits = 1; // the new units
    BOOST_CHECK_EQUAL(Apply(Record(), update, &result), "");
    BOOST_CHECK(result.units == 1 && result.nAmount == 100 * COIN + COIN / 10);
    update = Update(result, AssetUpdateOperation::REISSUE);
    update.nUnits = 0;
    BOOST_CHECK_EQUAL(Apply(result, update), "bad-asset-v2-operation");
    record = Record();
    record.nAmount = MAX_MONEY - COIN;
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REISSUE, COIN)), "");
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REISSUE, 2 * COIN)), "bad-asset-v2-amount");

    // R-2
    record = Record(2, true, true, false);
    record.nBurnedTotal = record.nCurrentlyBurned = 10 * COIN;
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REMINT, COIN)), "bad-asset-v2-not-remintable");
    record.nRemintable = 1;
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REMINT, 11 * COIN)), "bad-asset-v2-remint-amount");
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REMINT, COIN + 1)), "bad-asset-v2-amount");
    update = Update(record, AssetUpdateOperation::REMINT, COIN);
    update.nMetadataMutable = 0;
    BOOST_CHECK_EQUAL(Apply(record, update), "bad-asset-v2-operation");
    update = Update(record, AssetUpdateOperation::REMINT, COIN);
    update.nReissuable = 0;
    BOOST_CHECK_EQUAL(Apply(record, update), "bad-asset-v2-operation");
    update = Update(record, AssetUpdateOperation::REMINT, 10 * COIN);
    update.nRemintable = 0; // may be the last one
    BOOST_CHECK_EQUAL(Apply(record, update, &result), "");
    BOOST_CHECK(result.nCurrentlyBurned == 0 && result.nBurnedTotal == 10 * COIN && result.nAmount == record.nAmount && !result.IsRemintable());
    BOOST_CHECK_EQUAL(Apply(result, Update(result, AssetUpdateOperation::REMINT, COIN)), "bad-asset-v2-not-remintable");
    // a v1 asset through reissuable (M-2), without an update before
    record = Record(1, true);
    ApplyAssetBurn(record, 5 * COIN);
    BOOST_CHECK_EQUAL((int)record.nRecordVersion, 1); // R-1
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REMINT, 5 * COIN), &result), "");
    BOOST_CHECK(result.nRecordVersion == 2 && result.IsReissuable() && result.IsMetadataMutable());
    record = Record(1, false);
    ApplyAssetBurn(record, 5 * COIN);
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REMINT, 5 * COIN)), "bad-asset-v2-not-remintable");
}

//! Units can go round for ever, the counter can't
BOOST_AUTO_TEST_CASE(burn_counter_range)
{
    CNewAsset record = Record();
    record.nAmount = MAX_MONEY;
    int nCycles = 0;
    for (;; nCycles++) {
        ApplyAssetBurn(record, MAX_MONEY);
        BOOST_CHECK_EQUAL(record.nBurnedTotal, (nCycles + 1) * MAX_MONEY);
        CNewAsset result;
        const std::string reject = Apply(record, Update(record, AssetUpdateOperation::REMINT, MAX_MONEY), &result);
        if (!reject.empty()) {
            BOOST_CHECK_EQUAL(reject, "bad-asset-v2-remint-amount");
            break;
        }
        record = result;
        BOOST_REQUIRE(nCycles < 10);
    }
    BOOST_CHECK_EQUAL(nCycles, 3);
    // What still fits can be reminted, and then burned again without overflow
    const CAmount nRoom = (std::numeric_limits<CAmount>::max() - record.nBurnedTotal) / COIN * COIN;
    CNewAsset result;
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REMINT, nRoom), &result), "");
    ApplyAssetBurn(result, nRoom);
    BOOST_CHECK(result.nBurnedTotal > record.nBurnedTotal && result.nCurrentlyBurned == MAX_MONEY);
    // Units that shouldn't exist don't overflow it either
    ApplyAssetBurn(result, MAX_MONEY);
    BOOST_CHECK_EQUAL(result.nBurnedTotal, std::numeric_limits<CAmount>::max());
    BOOST_CHECK_EQUAL(Apply(result, Update(result, AssetUpdateOperation::REISSUE, 0)), "");
    record = Record();
    record.nAmount = COIN;
    record.nBurnedTotal = std::numeric_limits<CAmount>::max() - COIN;
    BOOST_CHECK_EQUAL(Apply(record, Update(record, AssetUpdateOperation::REISSUE, COIN)), "bad-asset-v2-amount");
}

BOOST_AUTO_TEST_CASE(burn_outputs)
{
    const CScript burnMint = GetScriptForDestination(DecodeDestination(GetParams().BurnMintAddress()));
    std::string name;
    CAmount amount;
    for (const std::string& counted : {std::string("ACME"), std::string("ACME/SUB"), std::string("$ACME")}) {
        BOOST_CHECK(AssetBurnFromOutput(TransferOut(counted, 5 * COIN, burnMint), name, amount));
        BOOST_CHECK(name == counted && amount == 5 * COIN);
    }
    for (const std::string& lost : {std::string("ACME!"), std::string("ACME#1"), std::string("#KYC"), std::string("ACME~CH")})
        BOOST_CHECK(!AssetBurnFromOutput(TransferOut(lost, COIN, burnMint), name, amount));
    BOOST_CHECK(!AssetBurnFromOutput(TransferOut("ACME", COIN), name, amount));
    BOOST_CHECK(!AssetBurnFromOutput(TransferOut("ACME", COIN, GetScriptForDestination(DecodeDestination(GetParams().GlobalBurnAddress()))), name, amount));
    BOOST_CHECK(!AssetBurnFromOutput(CTxOut(COIN, burnMint), name, amount));
    CScript script = burnMint;
    Update(Record(), AssetUpdateOperation::REMINT, COIN).ConstructTransaction(script);
    BOOST_CHECK(!AssetBurnFromOutput(CTxOut(0, script), name, amount)); // reminted to it: not a transfer
}

BOOST_AUTO_TEST_CASE(database_form)
{
    // Without version 2 data: the legacy bytes
    CNewAsset v1 = Record(1);
    v1.nHasIPFS = 1;
    v1.strIPFSHash = HASH_A;
    CDataStream legacy(SER_DISK, CLIENT_VERSION), now(SER_DISK, CLIENT_VERSION);
    legacy << v1 << (int)7 << uint256S("ab");
    now << CDatabasedAssetData(v1, 7, uint256S("ab"));
    BOOST_CHECK(std::string(legacy.begin(), legacy.end()) == std::string(now.begin(), now.end()));
    CDatabasedAssetData back;
    now >> back;
    BOOST_CHECK(now.empty() && back.asset.strName == "ACME" && back.asset.strIPFSHash == HASH_A && back.nHeight == 7 && back.asset.nRecordVersion == 1);

    // With it: everything, and nothing the legacy reader takes for a record
    CNewAsset v2 = Record();
    v2.strPermanentIPFSHash = std::string("\x01\x55\x12\x20") + HASH_B;
    v2.nRemintable = 0;
    ApplyAssetBurn(v2, 3 * COIN);
    v2.nCurrentlyBurned = COIN;
    CNewAsset burned = Record(1); // a v1 record that was burned
    ApplyAssetBurn(burned, COIN);
    for (const CNewAsset& asset : {v2, burned}) {
        CDataStream ss(SER_DISK, CLIENT_VERSION);
        ss << CDatabasedAssetData(asset, 8, uint256S("cd"));
        CDataStream old(ss);
        CNewAsset dummy;
        BOOST_CHECK_THROW(old >> dummy, std::ios_base::failure);
        ss >> back;
        BOOST_CHECK(ss.empty());
        BOOST_CHECK_EQUAL(AssetDigestLine(back.asset), AssetDigestLine(asset));
        BOOST_CHECK(back.asset.nIssueVersion == asset.nIssueVersion && back.nHeight == 8 && back.blockHash == uint256S("cd"));
        // another version
        CDataStream other(SER_DISK, CLIENT_VERSION);
        other << CDatabasedAssetData(asset, 8, uint256S("cd"));
        other[8] = 3;
        BOOST_CHECK_THROW(other >> back, std::ios_base::failure);
    }

    // Undo entries
    std::vector<CAssetRecordUndo> vUndo(2), vBack;
    vUndo[0].nEvent = CAssetRecordUndo::UPDATE;
    vUndo[0].nTx = 5;
    vUndo[0].prior = v1;
    vUndo[0].fVerifierChanged = true;
    vUndo[0].strPriorVerifier = "KYC";
    vUndo[1].nEvent = CAssetRecordUndo::BURN;
    vUndo[1].prior = v2;
    CDataStream ss(SER_DISK, CLIENT_VERSION);
    ss << vUndo;
    ss >> vBack;
    BOOST_CHECK(ss.empty() && vBack.size() == 2);
    BOOST_CHECK(vBack[0].nTx == 5 && vBack[0].nEvent == CAssetRecordUndo::UPDATE && vBack[0].strPriorVerifier == "KYC" && vBack[0].fVerifierChanged);
    BOOST_CHECK_EQUAL(AssetDigestLine(vBack[0].prior), AssetDigestLine(v1));
    BOOST_CHECK_EQUAL(AssetDigestLine(vBack[1].prior), AssetDigestLine(v2));

    CAssetsDB db(1 << 20, true);
    BOOST_CHECK(db.ReadBlockRecordUndo(uint256S("11"), vBack) && vBack.empty());
    BOOST_CHECK(db.WriteBlockRecordUndo(uint256S("11"), vUndo));
    BOOST_CHECK(db.ReadBlockRecordUndo(uint256S("11"), vBack) && vBack.size() == 2);
    BOOST_CHECK(!db.HasFlushMarker());
    BOOST_CHECK(db.WriteFlushMarker(uint256S("12")) && db.HasFlushMarker());
    BOOST_CHECK(db.EraseFlushMarker() && !db.HasFlushMarker());
}

//! Layers: what this cache did comes after what is in passets
BOOST_AUTO_TEST_CASE(cache_layers)
{
    CAssetsDB* saved = passetsdb;
    const bool savedIndex = fAssetIndex;
    fAssetIndex = false;
    passetsdb = new CAssetsDB(1 << 20, true);
    CRestrictedDB* savedRestricted = prestricteddb;
    prestricteddb = new CRestrictedDB(1 << 20, true);
    auto* savedCache = passetsCache;
    passetsCache = new CLRUCache<std::string, CDatabasedAssetData>(100);
    passets->ClearDirtyCache();

    CNewAsset asset = Record();
    asset.strName = "LAYERS";
    {
        CAssetsCache cache;
        BOOST_CHECK(cache.AddNewAsset(asset, "addr", 10, uint256S("aa")));
        CAssetRecordUndo undo;
        BOOST_CHECK(cache.AddAssetBurn("LAYERS", 4 * COIN, undo));
        BOOST_CHECK_EQUAL(undo.prior.nBurnedTotal, 0);
        CNewAsset found;
        int nHeight;
        uint256 hash;
        BOOST_CHECK(cache.GetAssetMetaDataIfExists("LAYERS", found, nHeight, hash));
        BOOST_CHECK(found.nBurnedTotal == 4 * COIN && nHeight == 10 && hash == uint256S("aa"));
        // remint in the same block, after the burn; and undo of both
        CReissueAsset update = Update(found, AssetUpdateOperation::REMINT, 3 * COIN);
        const COutPoint out(uint256S("bb"), 2);
        CAssetRecordUndo undo2;
        undo2.prior = found;
        BOOST_CHECK(cache.AddReissueAsset(update, "addr", out));
        BOOST_CHECK(cache.GetAssetMetaDataIfExists("LAYERS", found));
        BOOST_CHECK(found.nCurrentlyBurned == COIN && found.nAmount == 100 * COIN);
        BOOST_CHECK(!cache.AddReissueAsset(Update(found, AssetUpdateOperation::REMINT, 2 * COIN), "addr", out));
        BOOST_CHECK(cache.RemoveAssetUpdate(update, "addr", out, undo2));
        BOOST_CHECK(cache.GetAssetMetaDataIfExists("LAYERS", found) && found.nCurrentlyBurned == 4 * COIN);
        BOOST_CHECK(cache.RemoveAssetBurn(undo));
        BOOST_CHECK(cache.GetAssetMetaDataIfExists("LAYERS", found) && found.nBurnedTotal == 0);
        BOOST_CHECK(cache.AddAssetBurn("LAYERS", 2 * COIN, undo));
        BOOST_CHECK(cache.Flush());
    }
    // Issuance and burn in one flush
    BOOST_CHECK(passets->DumpCacheToDatabase());
    CNewAsset found;
    int nHeight;
    uint256 hash;
    BOOST_CHECK(passetsdb->ReadAssetData("LAYERS", found, nHeight, hash));
    BOOST_CHECK(found.nBurnedTotal == 2 * COIN && nHeight == 10 && hash == uint256S("aa"));
    {
        // A later burn keeps the height of the issuance
        CAssetsCache cache;
        CAssetRecordUndo undo;
        BOOST_CHECK(cache.AddAssetBurn("LAYERS", COIN, undo));
        BOOST_CHECK(cache.GetAssetMetaDataIfExists("LAYERS", found, nHeight, hash) && nHeight == 10);
        BOOST_CHECK(cache.Flush());
        BOOST_CHECK(passets->DumpCacheToDatabase());
        BOOST_CHECK(passetsdb->ReadAssetData("LAYERS", found, nHeight, hash));
        BOOST_CHECK(found.nBurnedTotal == 3 * COIN && nHeight == 10 && hash == uint256S("aa"));
    }
    {
        // Issuance undone, name issued again before anything is written: nothing of the first asset is left
        CAssetsCache cache;
        CAssetRecordUndo undo;
        BOOST_CHECK(cache.AddAssetBurn("LAYERS", COIN, undo));
        BOOST_CHECK(cache.Flush());
        CAssetsCache disconnect;
        BOOST_CHECK(disconnect.RemoveNewAsset(asset, "addr"));
        BOOST_CHECK(!disconnect.GetAssetMetaDataIfExists("LAYERS", found));
        BOOST_CHECK(disconnect.Flush());
        BOOST_CHECK(!passets->GetAssetMetaDataIfExists("LAYERS", found));
        CAssetsCache connect;
        BOOST_CHECK(!connect.CheckIfAssetExists("LAYERS"));
        CNewAsset again = Record(2, false, true, false);
        again.strName = "LAYERS";
        BOOST_CHECK(connect.AddNewAsset(again, "addr", 12, uint256S("cc")));
        BOOST_CHECK(connect.CheckIfAssetExists("LAYERS"));
        BOOST_CHECK(connect.GetAssetMetaDataIfExists("LAYERS", found, nHeight, hash));
        BOOST_CHECK(found.nBurnedTotal == 0 && !found.IsReissuable() && nHeight == 12);
        BOOST_CHECK(connect.Flush() && passets->DumpCacheToDatabase());
        BOOST_CHECK(passetsdb->ReadAssetData("LAYERS", found, nHeight, hash));
        BOOST_CHECK(found.nBurnedTotal == 0 && !found.IsReissuable() && nHeight == 12);
    }

    passets->ClearDirtyCache();
    delete passetsdb;
    passetsdb = saved;
    delete prestricteddb;
    prestricteddb = savedRestricted;
    delete passetsCache;
    passetsCache = savedCache;
    fAssetIndex = savedIndex;
}

//! Update outputs with amount 0 are no coins (F-6), from the height of activation on
BOOST_AUTO_TEST_CASE(amount_zero_updates)
{
    const CReissueAsset zero = Update(Record(), AssetUpdateOperation::METADATA);
    const CReissueAsset one = Update(Record(), AssetUpdateOperation::REMINT, COIN);
    BOOST_CHECK(IsUnspendableAssetUpdate(UpdateOut(zero).scriptPubKey));
    BOOST_CHECK(!IsUnspendableAssetUpdate(UpdateOut(one).scriptPubKey));
    BOOST_CHECK(!IsUnspendableAssetUpdate(IssueOut(Record()).scriptPubKey));

    const CTransaction tx = Tx({UpdateOut(zero), UpdateOut(one)});
    for (int nAssetsV2Height : {-1, 100, 101}) {
        CCoinsView dummy;
        CCoinsViewCache view(&dummy);
        AddCoins(view, tx, 100, uint256(), false, nullptr, nullptr, nAssetsV2Height);
        BOOST_CHECK_EQUAL(view.HaveCoin(COutPoint(tx.GetHash(), 0)), nAssetsV2Height != 100);
        BOOST_CHECK(view.HaveCoin(COutPoint(tx.GetHash(), 1)));
    }

    // The mempool's view has it, the rule refuses it
    CCoinsView dummy;
    CCoinsViewCache view(&dummy);
    view.AddCoin(COutPoint(uint256S("01"), 0), Coin(UpdateOut(zero), 0x7FFFFFFF, false), true);
    CValidationState state;
    std::vector<std::pair<std::string, uint256> > vReissue;
    BOOST_CHECK(!Consensus::CheckTxAssets(Tx({CTxOut(0, KeyScript())}), state, view, nullptr, false, vReissue, 100, true));
    BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-inputs-missing-or-spent");

    // Units of a version 2 output are conserved like any other
    CCoinsViewCache view2(&dummy);
    view2.AddCoin(COutPoint(uint256S("01"), 0), Coin(UpdateOut(one), 100, false), true);
    for (int nAssetsV2Height : {100, 101}) {
        CValidationState state2;
        const bool ok = Consensus::CheckTxAssets(Tx({TransferOut("ACME", COIN)}), state2, view2, nullptr, false, vReissue, nAssetsV2Height, true);
        BOOST_CHECK_MESSAGE(ok == (nAssetsV2Height == 100), state2.GetRejectReason());
    }
}

//! Random bytes: what decodes encodes to the same, and nothing crashes
BOOST_AUTO_TEST_CASE(random_payloads)
{
    const UniValue issues = Group("ISSUE"), updates = Group("UPDATE");
    for (int i = 0; i < 20000; i++) {
        const UniValue& group = i % 2 ? issues : updates;
        std::vector<unsigned char> data = ParseHex(find_value(find_value(group[InsecureRandRange(group.size())].get_obj(), "input").get_obj(), "payload").get_str());
        for (unsigned int n = InsecureRandRange(4); n > 0 && !data.empty(); n--) {
            switch (InsecureRandRange(3)) {
            case 0: data[InsecureRandRange(data.size())] = InsecureRandBits(8); break;
            case 1: data.erase(data.begin() + InsecureRandRange(data.size())); break;
            case 2: data.insert(data.begin() + InsecureRandRange(data.size()), InsecureRandBits(8)); break;
            }
        }
        CNewAsset asset;
        CReissueAsset update;
        std::string reject;
        if (DecodeIssueV2(data, asset, reject))
            BOOST_CHECK(EncodeIssueV2(asset) == data && reject.empty());
        else
            BOOST_CHECK(!reject.empty());
        if (DecodeUpdateV2(data, update, reject))
            BOOST_CHECK(EncodeUpdateV2(update) == data && reject.empty());
        else
            BOOST_CHECK(!reject.empty());
    }
}

BOOST_AUTO_TEST_SUITE_END()
