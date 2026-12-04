// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Tolls: the shared vectors (test/data/toll_vectors.json, the same file on Ravencoin) and what they can't say.

#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/tolls.h>
#include <base58.h>
#include <script/standard.h>
#include <test/data/toll_vectors.json.h>
#include <test/test_raven.h>

#include <amount.h>
#include <arith_uint256.h>
#include <chainparams.h>
#include <consensus/params.h>
#include <primitives/transaction.h>
#include <random.h>
#include <streams.h>
#include <univalue.h>
#include <utilstrencodings.h>

#include <boost/test/unit_test.hpp>

namespace {

const UniValue& Vectors()
{
    static UniValue all;
    if (all.isNull())
        BOOST_REQUIRE(all.read(std::string(json_tests::toll_vectors, json_tests::toll_vectors + sizeof(json_tests::toll_vectors))));
    return all;
}

const UniValue& Group(const std::string& name) { return find_value(Vectors().get_obj(), name); }

std::string Bytes(const std::string& hex)
{
    const std::vector<unsigned char> v = ParseHex(hex);
    return std::string(v.begin(), v.end());
}

std::vector<unsigned char> Data(const UniValue& v) { return ParseHex(find_value(v, "data").get_str()); }

std::string Id(const UniValue& v) { return find_value(v, "id").get_str() + " " + find_value(v, "comment").get_str(); }

CAssetToll Terms(const UniValue& t)
{
    CAssetToll toll;
    toll.nAmount = find_value(t, "amount").get_int64();
    toll.holder = Bytes(find_value(t, "holder").get_str());
    const UniValue& am = find_value(t, "am");
    const UniValue& hm = find_value(t, "hm");
    toll.fAmountMutable = am.isBool() && am.get_bool();
    toll.fHolderMutable = hm.isBool() && hm.get_bool();
    return toll;
}

std::vector<CTollAssetAmount> Amounts(const UniValue& list)
{
    std::vector<CTollAssetAmount> out;
    for (const UniValue& e : list.getValues())
        out.push_back({e[0].get_str(), e[1].get_int64(), Bytes(e[2].get_str()), e.size() > 3 && e[3].get_bool()});
    return out;
}

//! The reference: floor(t * a / COIN) with 256 bit integers, clamped
CAmount ReferenceToll(CAmount t, CAmount a)
{
    arith_uint256 product = arith_uint256((uint64_t)t) * arith_uint256((uint64_t)a);
    product /= arith_uint256((uint64_t)COIN);
    if (product > arith_uint256((uint64_t)MAX_TOLL_AMOUNT))
        return MAX_TOLL_AMOUNT;
    const CAmount toll = (CAmount)product.GetLow64();
    return toll < MIN_TOLL_AMOUNT ? MIN_TOLL_AMOUNT : toll;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(toll_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(toll_vectors_calculate)
{
    const UniValue& vectors = Group("calculate_toll");
    BOOST_REQUIRE(vectors.size() > 50);
    for (const UniValue& v : vectors.getValues()) {
        const CAmount t = find_value(v, "tollable").get_int64(), a = find_value(v, "toll_amount").get_int64();
        BOOST_CHECK_MESSAGE(CalculateToll(t, a) == find_value(v, "toll").get_int64(), Id(v));
        BOOST_CHECK_MESSAGE(ReferenceToll(t, a) == find_value(v, "toll").get_int64(), Id(v));
    }
}

//! Every branch and rounding step against 256 bit arithmetic, and the bounds of the arguments
BOOST_AUTO_TEST_CASE(toll_bounds_and_rounding)
{
    FastRandomContext rng(true);
    const CAmount edges[] = {1, 2, COIN - 1, COIN, COIN + 1, 2 * COIN - 1, 31622 * COIN, 31623 * COIN, MAX_TOLL_AMOUNT / COIN,
                             MAX_TOLL_AMOUNT - 1, MAX_TOLL_AMOUNT, MAX_TOLL_AMOUNT + 1, MAX_MONEY - 1, MAX_MONEY};
    for (CAmount t : edges)
        for (CAmount a : edges)
            BOOST_CHECK_EQUAL(CalculateToll(t, a), ReferenceToll(t, a));
    for (int i = 0; i < 100000; i++) {
        const CAmount t = 1 + (CAmount)(rng.rand64() % (uint64_t)MAX_MONEY);
        const CAmount a = 1 + (CAmount)(rng.rand64() % (uint64_t)(i % 3 == 0 ? COIN : i % 3 == 1 ? 1000 * COIN : MAX_MONEY));
        BOOST_CHECK_EQUAL(CalculateToll(t, a), ReferenceToll(t, a));
        BOOST_CHECK_EQUAL(CalculateToll(1 + t % COIN, a), ReferenceToll(1 + t % COIN, a));
    }
    // Out of the domain: no toll
    BOOST_CHECK_EQUAL(CalculateToll(0, COIN), 0);
    BOOST_CHECK_EQUAL(CalculateToll(COIN, 0), 0);
    BOOST_CHECK_EQUAL(CalculateToll(-1, COIN), 0);
    BOOST_CHECK_EQUAL(CalculateToll(MAX_MONEY + 1, COIN), 0);
    BOOST_CHECK_EQUAL(CalculateToll(COIN, MAX_MONEY + 1), 0);
    // Monotone in both arguments
    for (int i = 0; i < 10000; i++) {
        const CAmount t = 1 + (CAmount)(rng.rand64() % (uint64_t)(MAX_MONEY - 1));
        const CAmount a = 1 + (CAmount)(rng.rand64() % (uint64_t)(MAX_MONEY - 1));
        BOOST_CHECK(CalculateToll(t + 1, a) >= CalculateToll(t, a));
        BOOST_CHECK(CalculateToll(t, a + 1) >= CalculateToll(t, a));
    }
}

BOOST_AUTO_TEST_CASE(toll_vectors_issue)
{
    for (const UniValue& v : Group("issue").getValues()) {
        CNewAsset asset;
        std::string strReject;
        const bool fValid = DecodeIssueV2(Data(v), asset, strReject);
        const std::string expected = find_value(v, "reject").get_str();
        BOOST_CHECK_MESSAGE(fValid == expected.empty() && strReject == expected, Id(v) + ": " + strReject);
        if (!fValid)
            continue;
        const UniValue& e = find_value(v, "expect");
        BOOST_CHECK_MESSAGE(asset.strName == find_value(e, "name").get_str(), Id(v));
        BOOST_CHECK_MESSAGE(asset.nAmount == find_value(e, "amount").get_int64(), Id(v));
        BOOST_CHECK_MESSAGE(asset.nTollAmount == find_value(e, "toll_amount").get_int64(), Id(v));
        BOOST_CHECK_MESSAGE(asset.strTollHolder == Bytes(find_value(e, "toll_holder").get_str()), Id(v));
        BOOST_CHECK_MESSAGE((asset.nTollAmountMutable != 0) == find_value(e, "toll_amount_mutable").get_bool(), Id(v));
        BOOST_CHECK_MESSAGE((asset.nTollHolderMutable != 0) == find_value(e, "toll_holder_mutable").get_bool(), Id(v));
        BOOST_CHECK_MESSAGE(asset.HasTollData() && asset.nIssueVersion == 2 && asset.nRecordVersion == 2, Id(v));
        BOOST_CHECK_MESSAGE(EncodeIssueV2(asset) == Data(v), Id(v)); // one encoding
    }
}

BOOST_AUTO_TEST_CASE(toll_vectors_update)
{
    for (const UniValue& v : Group("update").getValues()) {
        CReissueAsset update;
        std::string strReject;
        const bool fValid = DecodeUpdateV2(Data(v), update, strReject);
        const std::string expected = find_value(v, "reject").get_str();
        BOOST_CHECK_MESSAGE(fValid == expected.empty() && strReject == expected, Id(v) + ": " + strReject);
        if (!fValid)
            continue;
        const UniValue& e = find_value(v, "expect");
        BOOST_CHECK_MESSAGE(update.fToll && update.nVersion == 2, Id(v));
        BOOST_CHECK_MESSAGE(update.strName == find_value(e, "name").get_str(), Id(v));
        BOOST_CHECK_MESSAGE(update.nOperation == find_value(e, "operation").get_int(), Id(v));
        BOOST_CHECK_MESSAGE(update.nTollAmount == find_value(e, "toll_amount").get_int64(), Id(v));
        BOOST_CHECK_MESSAGE(update.strTollHolder == Bytes(find_value(e, "toll_holder").get_str()), Id(v));
        BOOST_CHECK_MESSAGE((update.nTollAmountMutable != 0) == find_value(e, "toll_amount_mutable").get_bool(), Id(v));
        BOOST_CHECK_MESSAGE((update.nTollHolderMutable != 0) == find_value(e, "toll_holder_mutable").get_bool(), Id(v));
        BOOST_CHECK_MESSAGE(EncodeUpdateV2(update) == Data(v), Id(v));
    }
}

BOOST_AUTO_TEST_CASE(toll_vectors_record)
{
    for (const UniValue& v : Group("record").getValues()) {
        // A reissuable record with the vector's terms, updated by a reissue of 0 units that carries the new terms: the
        // toll rules alone (a metadata update that changes nothing is refused by M-6 besides)
        CNewAsset record("TOLLED", 1000 * COIN, 0, 1, 0, "");
        record.nIssueVersion = 2;
        record.nRecordVersion = 2;
        const UniValue& r = find_value(v, "record");
        if (!r.isNull()) {
            const CAssetToll terms = Terms(r);
            record.nTollAmount = terms.nAmount;
            record.strTollHolder = terms.holder;
            record.nTollAmountMutable = terms.fAmountMutable;
            record.nTollHolderMutable = terms.fHolderMutable;
        }
        const CAssetToll next = Terms(find_value(v, "update"));
        CReissueAsset update;
        update.strName = record.strName;
        update.nVersion = 2;
        update.nOperation = (int8_t)AssetUpdateOperation::REISSUE;
        update.nUnits = -1;
        update.nReissuable = 1;
        update.fToll = true;
        update.nTollAmount = next.nAmount;
        update.strTollHolder = next.holder;
        update.nTollAmountMutable = next.fAmountMutable;
        update.nTollHolderMutable = next.fHolderMutable;

        CNewAsset result;
        std::string strReject;
        const bool fValid = ApplyAssetUpdate(record, update, result, strReject);
        const std::string expected = find_value(v, "reject").get_str();
        BOOST_CHECK_MESSAGE(fValid == expected.empty() && strReject == expected, Id(v) + ": " + strReject);
        if (fValid) {
            const CAssetToll want = Terms(find_value(v, "result"));
            CAssetToll got;
            BOOST_CHECK_MESSAGE(GetAssetTollTerms(result, got) && got == want, Id(v));
        }
    }
}

BOOST_AUTO_TEST_CASE(toll_vectors_tx)
{
    for (const UniValue& v : Group("tx").getValues()) {
        std::map<std::string, CAssetToll> mapTerms;
        const UniValue& terms = find_value(v, "terms");
        for (const std::string& name : terms.getKeys())
            mapTerms[name] = Terms(terms[name]);
        const TollLookup lookup = [&mapTerms](const std::string& name, CAssetToll& toll) {
            auto it = mapTerms.find(name);
            if (it == mapTerms.end())
                return false;
            toll = it->second;
            return true;
        };
        std::map<std::string, CAmount> mapRequired;
        std::string strReject;
        const bool fRange = GetRequiredTolls(Amounts(find_value(v, "inputs")), Amounts(find_value(v, "outputs")), lookup,
                                             {Bytes(find_value(v, "burn").get_str()), Bytes(find_value(v, "burn_mint").get_str())},
                                             mapRequired, strReject);
        std::vector<CTxOut> vout;
        for (const UniValue& c : find_value(v, "coins").getValues()) {
            const std::vector<unsigned char> script = ParseHex(c[0].get_str());
            vout.emplace_back(c[1].get_int64(), CScript(script.begin(), script.end()));
        }
        if (fRange) {
            const UniValue& required = find_value(v, "required");
            BOOST_CHECK_MESSAGE(required.size() == mapRequired.size(), Id(v));
            for (const std::string& holder : required.getKeys())
                BOOST_CHECK_MESSAGE(mapRequired[Bytes(holder)] == required[holder].get_int64(), Id(v));
            for (const auto& req : mapRequired)
                if (GetTollPaid(vout, req.first) < req.second) {
                    strReject = "bad-txns-toll-insufficient";
                    break;
                }
        }
        BOOST_CHECK_MESSAGE(strReject == find_value(v, "reject").get_str(), Id(v) + ": " + strReject);
    }
}

BOOST_AUTO_TEST_CASE(toll_holders)
{
    const std::string k = Bytes("76a914" + std::string(40, '1') + "88ac");
    const std::string s = Bytes("a914" + std::string(40, '2') + "87");
    const std::string a = Bytes("76a914" + std::string(40, '3') + "8777");
    BOOST_CHECK(IsTollHolderScript(k) && IsTollHolderScript(s) && IsTollHolderScript(a));
    BOOST_CHECK(!IsTollHolderScript("") && !IsTollHolderScript(k + "x") && !IsTollHolderScript(k.substr(1)));
    for (const std::string& holder : {k, s, a})
        BOOST_CHECK(TollHolderFromString(TollHolderToString(holder)) == holder);
    BOOST_CHECK(TollHolderFromString(HexStr(k)) == k);
    BOOST_CHECK(TollHolderFromString("6a") == "");
    BOOST_CHECK(TollHolderFromString("not an address") == "");
    // Names: no tolls for qualifiers, channels, owner tokens, mineable assets
    BOOST_CHECK(IsTollableAssetName("ROOT") && IsTollableAssetName("ROOT/SUB") && IsTollableAssetName("ROOT#TAG") && IsTollableAssetName("$ROOT"));
    BOOST_CHECK(!IsTollableAssetName("#QUAL") && !IsTollableAssetName("ROOT~CHANNEL") && !IsTollableAssetName("ROOT!") && !IsTollableAssetName("&ROOT"));
}

//! The record with toll data: version 3 in the database, the full form in undo data, a toll part in the digest line
BOOST_AUTO_TEST_CASE(toll_record_forms)
{
    CNewAsset asset("TOLLED", 1000 * COIN, 0, 1, 0, "");
    asset.nIssueVersion = 2;
    asset.nRecordVersion = 2;
    const std::string before = AssetDigestLine(asset);
    asset.nTollAmount = COIN / 10;
    asset.strTollHolder = Bytes("76a914" + std::string(40, '4') + "88ac");
    asset.nTollAmountMutable = 1;
    asset.nTollHolderMutable = 0;

    CDataStream ss(SER_DISK, 0);
    ReadWriteAssetRecord(ss, CSerActionSerialize(), asset);
    BOOST_CHECK_EQUAL(HexStr(ss.begin(), ss.begin() + 9), "ffffffffffffffff03");
    CNewAsset read;
    ReadWriteAssetRecord(ss, CSerActionUnserialize(), read);
    BOOST_CHECK(read.nTollAmount == asset.nTollAmount && read.strTollHolder == asset.strTollHolder &&
                read.nTollAmountMutable == 1 && read.nTollHolderMutable == 0 && read.nAmount == asset.nAmount);
    BOOST_CHECK(ss.empty());

    // The full form (undo data) keeps the toll too
    CDataStream full(SER_DISK, 0);
    ReadWriteFullAssetRecord(full, CSerActionSerialize(), asset);
    CNewAsset prior;
    ReadWriteAssetRecord(full, CSerActionUnserialize(), prior);
    BOOST_CHECK(prior.strTollHolder == asset.strTollHolder && prior.nTollAmount == asset.nTollAmount);

    // A record of version 4 is refused, as one of version 3 is by a release without tolls
    CDataStream bad(SER_DISK, 0);
    ReadWriteAssetRecord(bad, CSerActionSerialize(), asset);
    std::string bytes(bad.begin(), bad.end());
    bytes[8] = 0x04;
    CDataStream bad4(bytes.data(), bytes.data() + bytes.size(), SER_DISK, 0);
    BOOST_CHECK_THROW(ReadWriteAssetRecord(bad4, CSerActionUnserialize(), read), std::ios_base::failure);

    // Digest: unchanged without toll data, a toll part with it
    BOOST_CHECK_EQUAL(AssetDigestLineV2(asset), before);
    BOOST_CHECK_EQUAL(AssetDigestLine(asset), before + "|T|10000000|76a914" + std::string(40, '4') + "88ac|1|0");

    // Version 3 issue data is only accepted with the deployment; the output says so
    CScript script = GetScriptForDestination(CKeyID(uint160(std::vector<unsigned char>(20, 0x11))));
    std::vector<unsigned char> data{'r', 'v', 'n', 'Q'};
    const std::vector<unsigned char> issue = EncodeIssueV2(asset);
    data.insert(data.end(), issue.begin(), issue.end());
    script << OP_RVN_ASSET << data << OP_DROP;
    BOOST_CHECK(OutputNeedsTolls(CTxOut(0, script)));
    CNewAsset decoded;
    std::string strReject;
    BOOST_CHECK(IssueV2FromScript(script, decoded, strReject) && decoded.HasActiveToll());
    asset.strTollHolder.clear();
    CScript plain = GetScriptForDestination(CKeyID(uint160(std::vector<unsigned char>(20, 0x11))));
    std::vector<unsigned char> data2{'r', 'v', 'n', 'Q'};
    const std::vector<unsigned char> issue2 = EncodeIssueV2(asset);
    data2.insert(data2.end(), issue2.begin(), issue2.end());
    plain << OP_RVN_ASSET << data2 << OP_DROP;
    BOOST_CHECK(!OutputNeedsTolls(CTxOut(0, plain)));
}

namespace {
std::vector<unsigned char> Push(size_t n, unsigned char fill) { return std::vector<unsigned char>(n, fill); }

//! asset-offers.md 2.1 and 2.2
CScript HTLCScript(bool fSisyphus, const CScript& lock)
{
    CScript s;
    if (fSisyphus)
        s << OP_IF << OP_SIZE << Push(1, 32) << OP_EQUALVERIFY << OP_SHA256 << Push(32, 0xaa) << OP_EQUALVERIFY << Push(33, 0x02);
    else
        s << OP_SIZE << Push(1, 32) << OP_EQUALVERIFY << OP_SHA256 << Push(32, 0xaa) << OP_EQUAL << OP_IF << Push(33, 0x02);
    s << OP_ELSE;
    s += lock;
    s << OP_CHECKLOCKTIMEVERIFY << OP_DROP << Push(33, 0x03) << OP_ENDIF << OP_CHECKSIG;
    return s;
}

std::string P2SHBase(const CScript& redeem)
{
    const CScript s = GetScriptForDestination(CScriptID(redeem));
    return std::string(s.begin(), s.end());
}
} // namespace

BOOST_AUTO_TEST_CASE(toll_htlc_templates)
{
    for (bool fSisyphus : {false, true}) {
        BOOST_CHECK(IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << CScriptNum(2880))));
        BOOST_CHECK(IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << CScriptNum(1700000000))));
        BOOST_CHECK(IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << OP_16)));
        // OP_0, negative, not minimal, more than 5 bytes, not a number
        BOOST_CHECK(!IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << OP_0)));
        BOOST_CHECK(!IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << CScriptNum(-5))));
        BOOST_CHECK(!IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << std::vector<unsigned char>{0x05, 0x00})));
        BOOST_CHECK(!IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << Push(6, 0x01))));
        BOOST_CHECK(!IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << OP_DUP)));
        // one more opcode; the hash pushed with OP_PUSHDATA1 (runs the same, other bytes)
        BOOST_CHECK(!IsHTLCTemplateScript(HTLCScript(fSisyphus, CScript() << CScriptNum(2880)) << OP_NOP));
        CScript script = HTLCScript(fSisyphus, CScript() << CScriptNum(2880));
        std::vector<unsigned char> bytes(script.begin(), script.end());
        const size_t at = fSisyphus ? 6 : 5;
        BOOST_REQUIRE(bytes[at] == 32);
        bytes.insert(bytes.begin() + at, OP_PUSHDATA1);
        BOOST_CHECK(!IsHTLCTemplateScript(CScript(bytes.begin(), bytes.end())));
        // the size check must be 32
        bytes.assign(script.begin(), script.end());
        bytes[at - 3] = 33;
        BOOST_CHECK(!IsHTLCTemplateScript(CScript(bytes.begin(), bytes.end())));

        // a spend: the last push is the redeem script of the base
        const std::string base = P2SHBase(script);
        const std::vector<unsigned char> redeem(script.begin(), script.end());
        BOOST_CHECK(IsHTLCSpend(base, CScript() << Push(71, 0x30) << Push(32, 0x11) << redeem));
        BOOST_CHECK(IsHTLCSpend(base, CScript() << Push(71, 0x30) << OP_0 << redeem));
        BOOST_CHECK(!IsHTLCSpend(base, CScript() << Push(71, 0x30) << redeem << OP_1));
        BOOST_CHECK(!IsHTLCSpend(base, CScript() << OP_DUP << redeem));
        BOOST_CHECK(!IsHTLCSpend(P2SHBase(CScript() << OP_TRUE), CScript() << redeem));
        // a script that hashes to the base but is no template
        const CScript other = CScript() << OP_TRUE;
        BOOST_CHECK(!IsHTLCSpend(P2SHBase(other), CScript() << std::vector<unsigned char>(other.begin(), other.end())));
        // only P2SH bases
        const CScript k = GetScriptForDestination(CKeyID(uint160(Push(20, 0x11))));
        BOOST_CHECK(!IsHTLCSpend(std::string(k.begin(), k.end()), CScript() << redeem));
    }
}

BOOST_AUTO_TEST_CASE(toll_free_burns)
{
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
        SelectParams(network);
        const std::set<std::string> free = GetTollFreeBurnBases();
        BOOST_CHECK_EQUAL(free.size(), 2U);
        for (const std::string& address : {GetParams().GlobalBurnAddress(), GetParams().BurnMintAddress()}) {
            const CScript s = GetScriptForDestination(DecodeDestination(address));
            BOOST_CHECK(free.count(std::string(s.begin(), s.end())));
        }
    }
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(toll_add_outputs)
{
    SelectParams(CBaseChainParams::REGTEST);
    const CScript holder = GetScriptForDestination(CKeyID(uint160(Push(20, 0x44))));
    CAssetToll terms;
    terms.nAmount = COIN / 10;
    terms.holder = std::string(holder.begin(), holder.end());
    const TollLookup lookup = [&terms](const std::string& name, CAssetToll& toll) {
        if (name != "TOLLED")
            return false;
        toll = terms;
        return true;
    };
    const auto Transfer = [](const CScript& base, CAmount nAmount) {
        CScript s = base;
        CAssetTransfer("TOLLED", nAmount).ConstructTransaction(s);
        return s;
    };
    const CScript a = GetScriptForDestination(CKeyID(uint160(Push(20, 0x11))));
    const CScript b = GetScriptForDestination(CKeyID(uint160(Push(20, 0x22))));
    CMutableTransaction mtx;
    mtx.vin.resize(2);
    mtx.vout.emplace_back(0, Transfer(b, 10 * COIN));
    const std::vector<CTxOut> prevouts{CTxOut(0, Transfer(a, 10 * COIN)), CTxOut(COIN, a)};
    CAmount nAdded;
    std::string strError;
    std::vector<CTollLine> vLines;
    BOOST_CHECK(AddTollOutputs(mtx, prevouts, lookup, nAdded, strError, nullptr, &vLines));
    BOOST_CHECK_EQUAL(nAdded, COIN);
    BOOST_REQUIRE_EQUAL(mtx.vout.size(), 2U);
    BOOST_CHECK(mtx.vout[1].scriptPubKey == holder && mtx.vout[1].nValue == COIN);
    BOOST_REQUIRE_EQUAL(vLines.size(), 1U);
    BOOST_CHECK_EQUAL(vLines[0].nOutput, 0U);
    // paid now: nothing more
    BOOST_CHECK(AddTollOutputs(mtx, prevouts, lookup, nAdded, strError));
    BOOST_CHECK_EQUAL(nAdded, 0);
    BOOST_CHECK_EQUAL(mtx.vout.size(), 2U);
    // partly paid: tops up with a second output
    mtx.vout[1].nValue = COIN / 4;
    BOOST_CHECK(AddTollOutputs(mtx, prevouts, lookup, nAdded, strError));
    BOOST_CHECK_EQUAL(nAdded, 3 * COIN / 4);
    // to the burn-mint address: nothing
    CMutableTransaction burn;
    burn.vin.resize(1);
    burn.vout.emplace_back(0, Transfer(GetScriptForDestination(DecodeDestination(GetParams().BurnMintAddress())), 10 * COIN));
    BOOST_CHECK(AddTollOutputs(burn, prevouts, lookup, nAdded, strError));
    BOOST_CHECK_EQUAL(nAdded, 0);
    // out of an HTLC, by its redeem script before signing or by the signed input: nothing
    const CScript htlc = HTLCScript(false, CScript() << CScriptNum(2880));
    const CScript p2sh = GetScriptForDestination(CScriptID(htlc));
    CMutableTransaction claim;
    claim.vin.resize(1);
    claim.vout.emplace_back(0, Transfer(b, 10 * COIN));
    const std::vector<CTxOut> locked{CTxOut(0, Transfer(p2sh, 10 * COIN))};
    BOOST_CHECK(AddTollOutputs(claim, locked, lookup, nAdded, strError));
    BOOST_CHECK_EQUAL(nAdded, COIN); // unknown yet: the toll
    claim.vout.pop_back();
    const std::vector<CScript> redeem{htlc};
    BOOST_CHECK(AddTollOutputs(claim, locked, lookup, nAdded, strError, &redeem));
    BOOST_CHECK_EQUAL(nAdded, 0);
    claim.vin[0].scriptSig = CScript() << Push(71, 0x30) << Push(32, 0x11) << std::vector<unsigned char>(htlc.begin(), htlc.end());
    BOOST_CHECK(AddTollOutputs(claim, locked, lookup, nAdded, strError));
    BOOST_CHECK_EQUAL(nAdded, 0);
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(toll_deployment)
{
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
        SelectParams(network);
        const Consensus::BIP9Deployment& d = GetParams().GetConsensus().vDeployments[Consensus::DEPLOYMENT_TOLLS];
        const bool fRegtest = network == CBaseChainParams::REGTEST;
        BOOST_CHECK_EQUAL(d.bit, 16);
        BOOST_CHECK_EQUAL(d.nOverrideMinerConfirmationWindow, fRegtest ? 144U : 2016U);
        BOOST_CHECK_EQUAL(d.nOverrideRuleChangeActivationThreshold, fRegtest ? 108U : 1815U);
        BOOST_CHECK_EQUAL(d.nLockedInPeriods, fRegtest ? 1U : 22U);
        BOOST_CHECK(fRegtest || d.nStartTime == 4102444800LL); // not scheduled
        for (int i = 0; i < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++)
            if (i != Consensus::DEPLOYMENT_TOLLS)
                BOOST_CHECK(GetParams().GetConsensus().vDeployments[i].bit != 16);
    }
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_SUITE_END()
