// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <assets/assetdb.h>
#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/mineable.h>

#include <test/data/assets_v2_mineable.json.h>
#include <test/data/assets_v2_record.json.h>
#include <test/data/assets_v2_vectors.json.h>
#include <test/data/p2ah_vectors.json.h>
#include <test/test_raven.h>

#include <base58.h>
#include <chainparams.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <policy/policy.h>
#include <random.h>
#include <keystore.h>
#include <script/interpreter.h>
#include <script/sign.h>
#include <script/standard.h>
#include <streams.h>
#include <txmempool.h>
#include <univalue.h>
#include <utilstrencodings.h>
#include <validation.h>
#include <versionbits.h>
#include <wallet/wallet.h>

#include <boost/test/unit_test.hpp>

#include <set>

// assets_v2 as a whole: the vectors of the joint text that the tests of the features don't run, the base rules, and what
// the features do together (docs/proposals/assets-v2.md).

namespace {

UniValue Json(const unsigned char* data, size_t size)
{
    UniValue all;
    BOOST_REQUIRE(all.read(std::string(data, data + size)));
    return all;
}

//! Every vector of the joint text, by id, with its group
std::map<std::string, std::pair<std::string, UniValue> > AllVectors()
{
    std::map<std::string, std::pair<std::string, UniValue> > result;
    const UniValue all = Json(json_tests::assets_v2_vectors, sizeof(json_tests::assets_v2_vectors));
    const UniValue& groups = all["groups"];
    for (unsigned int g = 0; g < groups.size(); g++)
        for (unsigned int i = 0; i < groups[g]["vectors"].size(); i++) {
            const UniValue& v = groups[g]["vectors"][i];
            result[v["id"].get_str()] = std::make_pair(groups[g]["group"].get_str(), v);
        }
    return result;
}

//! The vectors of a group that concern Ravencoin
std::vector<UniValue> Vectors(const std::string& group)
{
    std::vector<UniValue> result;
    for (const auto& item : AllVectors())
        if (item.second.first == group && item.second.second["chain"].get_str() != "evr")
            result.push_back(item.second.second);
    return result;
}

CScript ToScript(const std::string& hex)
{
    const std::vector<unsigned char> data = ParseHex(hex);
    return CScript(data.begin(), data.end());
}

const std::vector<unsigned char> HASH20(20, 0x11);

CScript BaseK() { return GetScriptForDestination(CKeyID(uint160(HASH20))); }
CScript BaseS() { return GetScriptForDestination(CScriptID(uint160(HASH20))); }
CScript BaseA() { return GetScriptForDestination(CAssetAuthID(uint160(HASH20))); }

CScript Transfer(CScript base, const std::string& name, CAmount nAmount = OWNER_ASSET_AMOUNT)
{
    CAssetTransfer(name, nAmount).ConstructTransaction(base);
    return base;
}

CScript IssueV2(CScript base, const std::string& name, CAmount nAmount, bool fUnique = false)
{
    CNewAsset asset(name, nAmount, 0, fUnique ? 0 : 1, 0, "");
    asset.nIssueVersion = asset.nRecordVersion = 2;
    asset.nMetadataMutable = 1;
    asset.nRemintable = fUnique ? 0 : 1;
    asset.ConstructTransaction(base);
    return base;
}

CScript UpdateV2(CScript base, const std::string& name, AssetUpdateOperation op, CAmount nAmount)
{
    CReissueAsset update;
    update.strName = name;
    update.nVersion = 2;
    update.nOperation = (int8_t)op;
    update.nAmount = nAmount;
    update.nUnits = -1;
    update.nReissuable = 0;
    update.nMetadataMutable = 1;
    update.nRemintable = op == AssetUpdateOperation::REMINT ? 1 : 0;
    if (op == AssetUpdateOperation::METADATA)
        update.strIPFSHash = std::string(32, 'h');
    update.ConstructTransaction(base);
    return base;
}

std::string RejectOf(const CScript& script, CAmount nValue = 0)
{
    std::string strReject;
    const bool fValid = CheckAssetV2Output(CTxOut(nValue, script), strReject);
    BOOST_CHECK_EQUAL(fValid, strReject.empty());
    return strReject;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(assets_v2_tests, BasicTestingSetup)

//! The files of the features hold the same vectors as the one of the joint text, and together with this file they run all
BOOST_AUTO_TEST_CASE(vectors_files_agree)
{
    const auto all = AllVectors();
    BOOST_CHECK_EQUAL(all.size(), 443U);
    std::set<std::string> setIds;
    const auto Check = [&](const UniValue& groups) {
        for (unsigned int g = 0; g < groups.size(); g++)
            for (unsigned int i = 0; i < groups[g]["vectors"].size(); i++) {
                const UniValue& v = groups[g]["vectors"][i];
                const std::string id = v["id"].get_str();
                BOOST_REQUIRE_MESSAGE(all.count(id), id);
                BOOST_CHECK_MESSAGE(v["input"].write() == all.at(id).second["input"].write(), id);
                BOOST_CHECK_MESSAGE(v["expect"].write() == all.at(id).second["expect"].write(), id);
                setIds.insert(id);
            }
    };
    Check(Json(json_tests::p2ah_vectors, sizeof(json_tests::p2ah_vectors))["groups"]);
    Check(Json(json_tests::assets_v2_record, sizeof(json_tests::assets_v2_record))["groups"]);
    Check(Json(json_tests::assets_v2_mineable, sizeof(json_tests::assets_v2_mineable)));
    const std::set<std::string> setHere{"ADDR", "PREFIX", "ENV", "VERIFIER", "ACT"};
    for (const auto& item : all) {
        const bool fRun = item.second.second["chain"].get_str() == "evr" || setIds.count(item.first) || setHere.count(item.second.first);
        BOOST_CHECK_MESSAGE(fRun, item.first + " isn't run");
    }
}

BOOST_AUTO_TEST_CASE(vectors_addresses)
{
    const auto vectors = Vectors("ADDR");
    BOOST_CHECK_EQUAL(vectors.size(), 18U);
    for (const UniValue& v : vectors) {
        const std::string id = v["id"].get_str(), kind = v["input"]["kind"].get_str();
        SelectParams(v["input"]["network"].get_str() == "rvn-main" ? CBaseChainParams::MAIN : CBaseChainParams::REGTEST);
        const uint160 hash(ParseHex(v["input"]["hash"].get_str()));
        CTxDestination dest;
        if (kind == "p2pkh")
            dest = CKeyID(hash);
        else if (kind == "p2sh")
            dest = CScriptID(hash);
        else
            dest = CAssetAuthID(hash);
        BOOST_CHECK_MESSAGE(EncodeDestination(dest) == v["expect"]["address"].get_str(), id);
        BOOST_CHECK_MESSAGE(DecodeDestination(v["expect"]["address"].get_str()) == dest, id);
        BOOST_CHECK_MESSAGE(GetScriptForDestination(dest) == ToScript(v["expect"]["script"].get_str()), id);
    }
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(vectors_prefixes)
{
    const auto vectors = Vectors("PREFIX");
    BOOST_CHECK_EQUAL(vectors.size(), 9U);
    for (const UniValue& v : vectors) {
        for (const int n : {0x00, 0xff}) {
            std::vector<unsigned char> data(21, n);
            data[0] = v["input"]["version"].get_int();
            const std::string want = v["expect"][n ? "first_char_highest_hash" : "first_char_lowest_hash"].get_str();
            BOOST_CHECK_MESSAGE(EncodeBase58Check(data).substr(0, 1) == want, v["id"].get_str());
        }
    }
}

BOOST_AUTO_TEST_CASE(vectors_envelopes)
{
    SelectParams(CBaseChainParams::MAIN);
    const auto vectors = Vectors("ENV");
    BOOST_CHECK_EQUAL(vectors.size(), 32U);
    int nAssets = 0, nInvalid = 0;
    for (const UniValue& v : vectors) {
        const std::string id = v["id"].get_str() + " " + v["comment"].get_str();
        const CScript script = ToScript(v["input"]["script"].get_str());
        const std::string cls = v["expect"]["class"].get_str();
        int nType, nScriptType, nStart;
        bool fOwner = false;
        if (cls == "asset") {
            nAssets++;
            const std::string base = v["expect"]["base"].get_str(), letter = v["expect"]["letter"].get_str();
            const bool fNew = letter == "Q" || letter == "R";
            BOOST_CHECK_MESSAGE(RejectOf(script).empty(), id);
            BOOST_CHECK_MESSAGE(script.IsAssetScript(nType, nScriptType, fOwner, nStart, true), id);
            BOOST_CHECK_MESSAGE(nScriptType == (base == "K" ? TX_PUBKEYHASH : base == "S" ? TX_SCRIPTHASH : TX_ASSET_AUTH), id);
            BOOST_CHECK_MESSAGE(nStart == v["expect"]["data_offset"].get_int(), id);
            BOOST_CHECK_MESSAGE(script[nStart - 1] == (unsigned char)letter[0], id);
            BOOST_CHECK_MESSAGE(nType == (letter == "t" ? TX_TRANSFER_ASSET : letter == "r" || letter == "R" ? TX_REISSUE_ASSET : TX_NEW_ASSET), id);
            BOOST_CHECK_MESSAGE(letter != "o" || fOwner, id);
            // Before: as v4.8.0, which doesn't know the new letters and nothing on P2SH
            BOOST_CHECK_MESSAGE(script.IsAssetScript() == (base != "S" && !fNew), id);
            BOOST_CHECK_MESSAGE(script.HasAssetV2Form() == (base == "S" || fNew), id);
            BOOST_CHECK_MESSAGE(OutputNeedsAssetsV2(CTxOut(0, script)) == (base != "K" || fNew), id);
            // The holder is the base
            CTxDestination dest;
            BOOST_CHECK_MESSAGE(ExtractDestination(script, dest, true), id);
            BOOST_CHECK_MESSAGE(GetScriptForDestination(dest) == (base == "K" ? BaseK() : base == "S" ? BaseS() : BaseA()), id);
            CAssetOutputEntry data;
            BOOST_CHECK_MESSAGE(GetAssetData(script, data, true) && data.destination == dest, id);
            uint160 hash;
            std::string strName;
            CAmount nAmount;
            const int nIndex = GetAssetAddressIndexType(CTxOut(0, script), true, hash, strName, nAmount);
            BOOST_CHECK_MESSAGE(nIndex == (IsUnspendableAssetV2(script) ? 0 : base == "K" ? 1 : base == "S" ? 2 : 3), id);
        } else if (cls == "invalid") {
            nInvalid++;
            BOOST_CHECK_MESSAGE(RejectOf(script) == v["expect"]["reject"].get_str(), id + " " + RejectOf(script));
        } else {
            BOOST_CHECK_MESSAGE(RejectOf(script).empty() && !script.IsAnyAssetScript() && !script.IsAssetAuthScript(), id);
        }
    }
    BOOST_CHECK_EQUAL(nAssets, 24);
    BOOST_CHECK_EQUAL(nInvalid, 7);
}

BOOST_AUTO_TEST_CASE(vectors_verifiers)
{
    for (const UniValue& v : Vectors("VERIFIER")) {
        const std::string id = v["id"].get_str(), verifier = v["input"]["verifier"].get_str();
        const CScript script = ToScript(v["expect"]["script"].get_str());
        CScript made;
        CNullAssetTxVerifierString(verifier).ConstructTransaction(made);
        BOOST_CHECK_MESSAGE(made == script && script.size() == (size_t)v["expect"]["script_size"].get_int(), id);
        CNullAssetTxVerifierString read;
        BOOST_CHECK_MESSAGE(AssetNullVerifierDataFromScript(script, read, true) && read.verifier_string == verifier, id);
        BOOST_CHECK_MESSAGE(RejectOf(script).empty(), id);
        const bool fDirect = v["expect"]["push"].get_str() == "direct";
        BOOST_CHECK_MESSAGE(script.HasAssetV2Form() == !fDirect, id);
        CNullAssetTxVerifierString old;
        BOOST_CHECK_MESSAGE((AssetNullVerifierDataFromScript(script, old) && old.verifier_string == verifier) == fDirect, id);
        // Nothing may follow the push, and the push holds nothing but the string
        CScript bad = script;
        bad << OP_DROP;
        BOOST_CHECK_EQUAL(RejectOf(bad), "bad-txns-null-verifier-data-serialization");
        std::vector<unsigned char> data;
        CScript::const_iterator pc = script.begin() + 2;
        opcodetype op;
        BOOST_CHECK(script.GetOp(pc, op, data));
        data.push_back(0);
        BOOST_CHECK_EQUAL(RejectOf(CScript() << OP_RVN_ASSET << OP_RESERVED << data), "bad-txns-null-verifier-data-serialization");
    }
    // L-4
    txnouttype type, scriptType;
    CScript longest;
    CNullAssetTxVerifierString(std::string(80, 'A')).ConstructTransaction(longest);
    BOOST_CHECK_EQUAL(longest.size(), MAX_VERIFIER_RELAY);
    BOOST_CHECK(!IsStandard(longest, type, scriptType)); // not active here: the limit of v4.8.0
}

namespace {
class Deployment : public AbstractThresholdConditionChecker
{
public:
    int nWindow, nThreshold, nLockedIn;
    int64_t nStart, nTimeout;
    ThresholdConditionCache cache;

    bool Condition(const CBlockIndex* pindex, const Consensus::Params&) const override { return pindex->nVersion != 0; }
    int64_t BeginTime(const Consensus::Params&) const override { return nStart; }
    int64_t EndTime(const Consensus::Params&) const override { return nTimeout; }
    int Period(const Consensus::Params&) const override { return nWindow; }
    int Threshold(const Consensus::Params&) const override { return nThreshold; }
    int LockedInPeriods(const Consensus::Params&) const override { return nLockedIn; }
    ThresholdState State(const CBlockIndex* pprev) { return GetStateFor(pprev, Params().GetConsensus(), cache); }
    static const CChainParams& Params() { return GetParams(); }
};
} // namespace

BOOST_AUTO_TEST_CASE(vectors_activation)
{
    const auto vectors = Vectors("ACT");
    BOOST_CHECK_EQUAL(vectors.size(), 4U);
    for (const UniValue& v : vectors) {
        const std::string id = v["id"].get_str();
        const UniValue& input = v["input"];
        Deployment d;
        d.nWindow = input["window"].get_int();
        d.nThreshold = input["threshold"].get_int();
        d.nLockedIn = input["locked_in_periods"].get_int();
        const UniValue& changes = v["expect"]["state_changes"];
        const int nLast = changes[changes.size() - 1]["first_height"].get_int();
        const int nBlocks = nLast + 3 * d.nWindow;

        // One second per block, so that the median time past of block h is h - 5
        std::vector<CBlockIndex> chain(nBlocks);
        const auto MedianAtEndOf = [&d](int nPeriod) { return (int64_t)nPeriod * d.nWindow - 1 - 5; };
        d.nStart = MedianAtEndOf(input["start_at_period"].get_int());
        d.nTimeout = input["timeout_at_period"].isNull() ? std::numeric_limits<int64_t>::max() : MedianAtEndOf(input["timeout_at_period"].get_int());
        const UniValue& signalling = input["signalling_per_period"];
        for (int h = 0; h < nBlocks; h++) {
            chain[h].nHeight = h;
            chain[h].nTime = h;
            chain[h].pprev = h ? &chain[h - 1] : nullptr;
            chain[h].BuildSkip();
            const UniValue& n = signalling[strprintf("%d", h / d.nWindow)];
            chain[h].nVersion = !n.isNull() && h % d.nWindow < n.get_int() ? 1 : 0;
        }
        static const std::map<std::string, ThresholdState> STATES{{"defined", THRESHOLD_DEFINED}, {"started", THRESHOLD_STARTED},
            {"locked_in", THRESHOLD_LOCKED_IN}, {"active", THRESHOLD_ACTIVE}, {"failed", THRESHOLD_FAILED}};
        // Asked from the top first: the cache starts empty, the walk goes all the way down
        for (const bool fTopDown : {true, false}) {
            d.cache.clear();
            for (int n = 0; n < (int)changes.size(); n++) {
                const int k = fTopDown ? changes.size() - 1 - n : n;
                const int nFirst = changes[k]["first_height"].get_int();
                const int nEnd = k + 1 < (int)changes.size() ? changes[k + 1]["first_height"].get_int() : nBlocks;
                const ThresholdState want = STATES.at(changes[k]["state"].get_str());
                for (const int h : {nFirst, nFirst + 1, (nFirst + nEnd) / 2, nEnd - 1})
                    BOOST_CHECK_MESSAGE(d.State(h ? &chain[h - 1] : nullptr) == want, strprintf("%s height %d", id, h));
            }
        }
        BOOST_CHECK_MESSAGE(d.GetStateSinceHeightFor(&chain[nBlocks - 1], GetParams().GetConsensus(), d.cache) == nLast, id);
    }
}

BOOST_AUTO_TEST_CASE(deployment_parameters)
{
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
        SelectParams(network);
        const Consensus::BIP9Deployment& d = GetParams().GetConsensus().vDeployments[Consensus::DEPLOYMENT_ASSETS_V2];
        const bool fRegtest = network == CBaseChainParams::REGTEST;
        BOOST_CHECK_EQUAL(d.bit, 14);
        BOOST_CHECK_EQUAL(d.nOverrideMinerConfirmationWindow, fRegtest ? 144U : 2016U);
        BOOST_CHECK_EQUAL(d.nOverrideRuleChangeActivationThreshold, fRegtest ? 108U : 1815U);
        BOOST_CHECK_EQUAL(d.nLockedInPeriods, fRegtest ? 1U : 22U);
        BOOST_CHECK(fRegtest || d.nStartTime == 4102444800LL); // not scheduled
        for (int i = 0; i < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++)
            if (i != Consensus::DEPLOYMENT_ASSETS_V2) {
                const Consensus::BIP9Deployment& other = GetParams().GetConsensus().vDeployments[i];
                BOOST_CHECK(other.bit != 14);
                // the deployments from before assets_v2 keep one window; later ones (bits 15 and up) have tests of their own
                if (other.bit < 14 || other.bit == 28)
                    BOOST_CHECK_EQUAL(other.nLockedInPeriods, 1U);
            }
    }
    BOOST_CHECK_EQUAL(ASSETS_V2_VERSION, 70031);
    BOOST_CHECK(PROTOCOL_VERSION >= ASSETS_V2_VERSION);
    SelectParams(CBaseChainParams::MAIN);
}

//! S-5 and its exemption
BOOST_AUTO_TEST_CASE(asset_base)
{
    const CScript good = Transfer(BaseK(), "ACME", COIN);
    BOOST_CHECK_EQUAL(RejectOf(good), "");
    for (int n = 0; n < 25; n++) {
        if (n >= 3 && n < 23)
            continue; // the hash
        CScript bad = good;
        bad[n] = OP_NOP;
        BOOST_CHECK_MESSAGE(RejectOf(bad) == "bad-txns-asset-base", n);
        BOOST_CHECK(bad.IsAssetScript()); // coins from before keep their meaning
    }
    CScript exempt = good;
    exempt[0] = OP_RETURN;
    BOOST_CHECK_EQUAL(RejectOf(exempt), "");

    // The marker at byte 28, and without the letter
    CScript late = good;
    late[0] = OP_NOP;
    late.insert(late.begin() + 26, OP_PUSHDATA1);
    BOOST_CHECK_EQUAL(RejectOf(late), "bad-txns-asset-base");
    for (const int nSize : {30, 31, 32}) {
        CScript cut(late.begin(), late.begin() + nSize);
        BOOST_CHECK_EQUAL(RejectOf(cut), nSize < 31 ? "" : "bad-txns-asset-base");
        CScript early(good.begin(), good.begin() + nSize);
        early[0] = OP_NOP;
        BOOST_CHECK_EQUAL(RejectOf(early), "bad-txns-asset-base");
    }
    // Other markers and other places are not its business
    CScript other = good;
    other[0] = OP_NOP;
    other[27] = 'e';
    BOOST_CHECK_EQUAL(RejectOf(other), "");
    BOOST_CHECK_EQUAL(RejectOf(CScript(good.begin(), good.begin() + 29)), "");
}

//! S-1 and S-4 on every base, S-7
BOOST_AUTO_TEST_CASE(strict_envelope)
{
    const std::vector<CScript> bases{BaseS(), BaseA()};
    for (const CScript& base : bases) {
        std::vector<CScript> scripts;
        for (const std::string& name : {"ACME", "ACME/SUB", "ACME#1", "ACME!", "ACME~CHAN", "#KYC", "#KYC/#SUB", "$ACME", "&ACME"})
            scripts.push_back(Transfer(base, name));
        CScript message = base;
        CAssetTransfer("ACME!", OWNER_ASSET_AMOUNT, DecodeAssetData("QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"), 1893456000).ConstructTransaction(message);
        scripts.push_back(message);
        CScript owner = base, issue = base, reissue = base;
        CNewAsset asset("ACME", 100 * COIN, 0, 1, 1, DecodeAssetData("QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"));
        asset.ConstructOwnerTransaction(owner);
        asset.ConstructTransaction(issue);
        CReissueAsset("ACME", COIN, -1, 1, "").ConstructTransaction(reissue);
        scripts.insert(scripts.end(), {owner, issue, reissue, IssueV2(base, "ACME", COIN), IssueV2(base, "ACME#1", COIN, true),
                                       UpdateV2(base, "ACME", AssetUpdateOperation::METADATA, 0), UpdateV2(base, "ACME", AssetUpdateOperation::REMINT, COIN)});
        for (const CScript& script : scripts) {
            BOOST_CHECK_EQUAL(RejectOf(script), "");
            int nType, nScriptType, nStart;
            bool fOwner;
            BOOST_REQUIRE(script.IsAssetScript(nType, nScriptType, fOwner, nStart, true));
            const size_t nPush = base.size() + 1;
            std::vector<CScript> bad;
            CScript s = script;
            s.pop_back();
            bad.push_back(s);
            s = script;
            s.push_back(OP_DROP);
            bad.push_back(s);
            s = script;
            s.back() = OP_NOP;
            bad.push_back(s);
            s = script;
            if (s[nPush] < OP_PUSHDATA1) {
                s.insert(s.begin() + nPush, OP_PUSHDATA1);
            } else {
                s[nPush] = OP_PUSHDATA2;
                s.insert(s.begin() + nPush + 2, 0);
            }
            bad.push_back(s);
            s = script;
            s[nStart - 2] = 'm'; // marker
            bad.push_back(s);
            s = script;
            s[nStart - 1] = 'z'; // letter
            bad.push_back(s);
            s = script;
            s.insert(s.end() - 1, 0x00); // data
            s[nStart - 5]++;
            bad.push_back(s);
            for (const CScript& b : bad) {
                BOOST_CHECK_MESSAGE(RejectOf(b) == "bad-asset-v2-envelope" || RejectOf(b) == "bad-asset-v2-payload", HexStr(b.begin(), b.end()) + " " + RejectOf(b));
                if (base.size() == 23)
                    BOOST_CHECK(!b.IsP2SHAssetScript() || RejectOf(b) != "");
            }
            if (nType == TX_REISSUE_ASSET)
                BOOST_CHECK_EQUAL(RejectOf(script, 1), "bad-txns-asset-reissued-amount-isn't-zero");
            // What is only an asset with assets_v2 and has no amount is no coin
            CAssetOutputEntry data;
            BOOST_REQUIRE(GetAssetData(script, data, true));
            BOOST_CHECK_EQUAL(IsUnspendableAssetV2(script), data.nAmount == 0);
        }
    }
    // S-7 for the legacy reissue too
    CScript reissue = BaseK();
    CReissueAsset("ACME", COIN, -1, 1, "").ConstructTransaction(reissue);
    BOOST_CHECK_EQUAL(RejectOf(reissue, 1), "bad-txns-asset-reissued-amount-isn't-zero");
    // A transfer of nothing on P2SH is unspendable, as it always was on P2PKH
    BOOST_CHECK(Transfer(BaseK(), "ACME", 0).IsUnspendable());
    BOOST_CHECK(IsUnspendableAssetV2(Transfer(BaseS(), "ACME", 0)));
    BOOST_CHECK(Transfer(BaseA(), "ACME", 0).IsUnspendable());
}

//! A-5, A-6: CheckTransaction judges nothing that depends on the state, ContextualCheckAssetForm does
BOOST_AUTO_TEST_CASE(form_by_state)
{
    SelectParams(CBaseChainParams::MAIN);
    const CScript plain = GetScriptForDestination(CKeyID(uint160(std::vector<unsigned char>(20, 0x22))));
    const auto Run = [](const CMutableTransaction& mtx, bool fActive) {
        const CTransaction tx(mtx);
        CValidationState state;
        if (!CheckTransaction(tx, state, true, false, true))
            return "free:" + state.GetRejectReason();
        if (!ContextualCheckAssetForm(tx, state, fActive, false, true))
            return state.GetRejectReason();
        return std::string();
    };
    const auto Issue = [&](const std::vector<CScript>& more) {
        // A legacy issuance: burn, anything, owner token, asset
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint(uint256S("01"), 0));
        mtx.vout.emplace_back(GetIssueAssetBurnAmount(), GetScriptForDestination(DecodeDestination(GetParams().IssueAssetBurnAddress())));
        for (const CScript& script : more)
            mtx.vout.emplace_back(0, script);
        CScript owner = BaseK(), issue = BaseK();
        CNewAsset asset("ACME", 100 * COIN, 0, 1, 0, "");
        asset.ConstructOwnerTransaction(owner);
        asset.ConstructTransaction(issue);
        mtx.vout.emplace_back(0, owner);
        mtx.vout.emplace_back(0, issue);
        return mtx;
    };
    BOOST_CHECK_EQUAL(Run(Issue({}), false), "");
    BOOST_CHECK_EQUAL(Run(Issue({}), true), "");

    // Something that looks like an asset on P2SH: without meaning before (v4.8.0 takes it), a second issuance after
    CScript second = BaseS();
    CNewAsset("OTHER", COIN, 0, 1, 0, "").ConstructTransaction(second);
    BOOST_CHECK_EQUAL(Run(Issue({second}), false), "");
    BOOST_CHECK_EQUAL(Run(Issue({second}), true), "bad-txns-failed-issue-asset-formatting-check");
    BOOST_CHECK_EQUAL(Run(Issue({IssueV2(BaseK(), "OTHER", COIN)}), false), "");
    BOOST_CHECK_EQUAL(Run(Issue({IssueV2(BaseK(), "OTHER", COIN)}), true), "bad-txns-failed-issue-asset-formatting-check");
    // Not even well formed
    CScript junk = BaseS();
    junk << OP_RVN_ASSET << OP_RVN_ASSET;
    BOOST_CHECK_EQUAL(Run(Issue({junk}), false), "");
    BOOST_CHECK_EQUAL(Run(Issue({junk}), true), "bad-asset-v2-envelope");
    // A transfer is refused before, for the place of the opcode
    CMutableTransaction transfer;
    transfer.vin.emplace_back(COutPoint(uint256S("01"), 0));
    transfer.vout.emplace_back(0, Transfer(BaseS(), "ACME", COIN));
    BOOST_CHECK_EQUAL(Run(transfer, false), "bad-txns-op-rvn-asset-not-in-right-script-location");
    BOOST_CHECK_EQUAL(Run(transfer, true), "");
    // The same on P2AH: an asset before (credited to the key hash), and after
    transfer.vout[0].scriptPubKey = Transfer(BaseA(), "ACME", COIN);
    BOOST_CHECK_EQUAL(Run(transfer, false), "");
    BOOST_CHECK_EQUAL(Run(transfer, true), "");
    CTxDestination dest;
    BOOST_CHECK(ExtractDestination(transfer.vout[0].scriptPubKey, dest, false) && dest == CTxDestination(CKeyID(uint160(HASH20))));
    BOOST_CHECK(ExtractDestination(transfer.vout[0].scriptPubKey, dest, true) && dest == CTxDestination(CAssetAuthID(uint160(HASH20))));
    transfer.vout[0].scriptPubKey << OP_NOP;
    BOOST_CHECK_EQUAL(Run(transfer, false), "");
    BOOST_CHECK_EQUAL(Run(transfer, true), "bad-asset-v2-envelope");
    // S-5
    transfer.vout[0].scriptPubKey = Transfer(BaseK(), "ACME", COIN);
    transfer.vout[0].scriptPubKey[24] = OP_CHECKSIGVERIFY;
    BOOST_CHECK_EQUAL(Run(transfer, false), "");
    BOOST_CHECK_EQUAL(Run(transfer, true), "bad-txns-asset-base");

    // A coinbase
    CMutableTransaction coinbase;
    coinbase.vin.resize(1);
    coinbase.vin[0].scriptSig = CScript() << 100 << OP_0;
    coinbase.vout.emplace_back(COIN, plain);
    coinbase.vout.emplace_back(0, Transfer(BaseS(), "ACME", COIN));
    BOOST_CHECK_EQUAL(Run(coinbase, false), "bad-txns-op-rvn-asset-not-in-right-script-location");
    BOOST_CHECK_EQUAL(Run(coinbase, true), "bad-txns-coinbase-contains-asset-txes");
    coinbase.vout[1].scriptPubKey = Transfer(BaseK(), "ACME", COIN);
    BOOST_CHECK_EQUAL(Run(coinbase, true), "bad-txns-coinbase-contains-asset-txes");
    coinbase.vout[1].scriptPubKey = Transfer(BaseS(), "&ACME", COIN); // for ConnectBlock
    BOOST_CHECK_EQUAL(Run(coinbase, true), "");
    coinbase.vout[1].scriptPubKey = ToScript("c0150211111111111111111111111111111111111111110604234b594301");
    BOOST_CHECK_EQUAL(Run(coinbase, false), "");
    BOOST_CHECK_EQUAL(Run(coinbase, true), "bad-txns-coinbase-contains-asset-txes");
}

//! A-6, X-1: a coin with the form of an asset on P2SH from before assets_v2 is the hash lock it was
BOOST_AUTO_TEST_CASE(old_coins_on_p2sh)
{
    const CScript redeem = CScript() << OP_2;
    CScript script = Transfer(GetScriptForDestination(CScriptID(redeem)), "ACME", COIN);
    BOOST_CHECK(script.IsP2SHAssetScript());
    const CScript reveal = CScript() << std::vector<unsigned char>(redeem.begin(), redeem.end());
    const CScript redeemFalse = CScript() << OP_0;
    const CScript scriptFalse = Transfer(GetScriptForDestination(CScriptID(redeemFalse)), "ACME", COIN);
    const CScript revealFalse = CScript() << std::vector<unsigned char>(redeemFalse.begin(), redeemFalse.end());
    const BaseSignatureChecker checker;
    ScriptError err;
    const unsigned int flags = MANDATORY_SCRIPT_VERIFY_FLAGS;
    BOOST_CHECK(VerifyScript(reveal, script, nullptr, flags, checker, &err));
    BOOST_CHECK(!VerifyScript(revealFalse, scriptFalse, nullptr, flags, checker, &err));
    BOOST_CHECK(VerifyScript(revealFalse, scriptFalse, nullptr, flags | SCRIPT_ASSET_P2SH_OLD_COIN, checker, &err));
    // A plain P2SH coin is one at any height
    BOOST_CHECK(!VerifyScript(revealFalse, GetScriptForDestination(CScriptID(redeemFalse)), nullptr, flags | SCRIPT_ASSET_P2SH_OLD_COIN, checker, &err));

    const Coin coin(CTxOut(0, script), 100, false);
    BOOST_CHECK(coin.IsAsset(IsAssetsV2Coin(coin.nHeight, 100)));
    BOOST_CHECK(!coin.IsAsset(IsAssetsV2Coin(coin.nHeight, 101)));
    BOOST_CHECK(!coin.IsAsset(IsAssetsV2Coin(coin.nHeight, -1)));
    CTxDestination dest;
    BOOST_CHECK(!ExtractDestination(script, dest, false));
    uint160 hash;
    std::string strName;
    CAmount nAmount;
    BOOST_CHECK_EQUAL(GetAssetAddressIndexType(CTxOut(0, script), false, hash, strName, nAmount), 0);
    BOOST_CHECK(!GetAssetInfoFromScript(script, strName, nAmount, false));
}

//! X-1, X-2: witness programs in P2SH
BOOST_AUTO_TEST_CASE(wrapped_witness)
{
    SelectParams(CBaseChainParams::MAIN);
    CBasicKeyStore keystore;
    std::vector<CPubKey> pubkeys;
    for (int i = 0; i < 2; i++) {
        CKey key;
        key.MakeNewKey(true);
        keystore.AddKey(key);
        pubkeys.push_back(key.GetPubKey());
    }
    const CScript multisig = GetScriptForMultisig(2, pubkeys);
    keystore.AddCScript(multisig);
    for (const CScript& inner : {GetScriptForDestination(pubkeys[0].GetID()), multisig}) {
        const CScript program = GetScriptForWitness(inner);
        BOOST_REQUIRE(program.size() == (inner == multisig ? 34U : 22U));
        keystore.AddCScript(program);
        const CScript script = Transfer(GetScriptForDestination(CScriptID(program)), "ACME", COIN);
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint(uint256S("01"), 0));
        mtx.vout.emplace_back(0, Transfer(BaseK(), "ACME", COIN));
        SignatureData sig;
        BOOST_CHECK(ProduceSignature(MutableTransactionSignatureCreator(&keystore, &mtx, 0, 0, SIGHASH_ALL), script, sig));
        UpdateTransaction(mtx, 0, sig);
        const MutableTransactionSignatureChecker checker(&mtx, 0, 0);
        ScriptError err;
        const unsigned int flags = STANDARD_SCRIPT_VERIFY_FLAGS;
        BOOST_CHECK_MESSAGE(VerifyScript(sig.scriptSig, script, &sig.scriptWitness, flags, checker, &err), ScriptErrorString(err));
        // No witness, another witness, something before the program
        const CScriptWitness none;
        BOOST_CHECK(!VerifyScript(sig.scriptSig, script, &none, flags, checker, &err));
        CScriptWitness bad = sig.scriptWitness;
        bad.stack[bad.stack.size() - 2].back() ^= 2;
        BOOST_CHECK(!VerifyScript(sig.scriptSig, script, &bad, flags, checker, &err));
        BOOST_CHECK(!VerifyScript((CScript() << OP_1) + sig.scriptSig, script, &sig.scriptWitness, flags, checker, &err));
        BOOST_CHECK_EQUAL(err, SCRIPT_ERR_WITNESS_MALLEATED_P2SH);
        // Sigops, and none for a coin from before
        const size_t nSigOps = inner == multisig ? 2 : 1;
        BOOST_CHECK_EQUAL(CountWitnessSigOps(sig.scriptSig, script, &sig.scriptWitness, flags), nSigOps);
        BOOST_CHECK_EQUAL(CountWitnessSigOps(sig.scriptSig, script, &sig.scriptWitness, flags | SCRIPT_ASSET_P2SH_OLD_COIN), 0U);
        CCoinsView dummy;
        CCoinsViewCache coins(&dummy);
        coins.AddCoin(mtx.vin[0].prevout, Coin(CTxOut(0, script), 100, false), false);
        BOOST_CHECK(IsWitnessStandard(CTransaction(mtx), coins));
        BOOST_CHECK(AreInputsStandard(CTransaction(mtx), coins));
        BOOST_CHECK_EQUAL(GetTransactionSigOpCost(CTransaction(mtx), coins, flags, 100) - GetTransactionSigOpCost(CTransaction(mtx), coins, flags, 101), (int64_t)nSigOps);
    }
}

namespace {
struct Spend {
    CCoinsView base;
    CCoinsViewCache coins;
    CMutableTransaction mtx;

    Spend() : coins(&base) {}
    void In(const CScript& script, const CScript& scriptSig = CScript(), int nHeight = 10)
    {
        const COutPoint out(uint256S(strprintf("%064x", 0xabc000 + mtx.vin.size())), 0);
        coins.AddCoin(out, Coin(CTxOut(0, script), nHeight, false), true);
        mtx.vin.emplace_back(CTxIn(out, scriptSig));
    }
    std::string Auth(int nAssetsV2Height = 5)
    {
        std::string strError;
        CheckTxAssetAuthInputs(CTransaction(mtx), coins, nAssetsV2Height, strError);
        return strError;
    }
};

CScript RevealOf(const CAssetAuthPreimage& preimage)
{
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << preimage;
    return CScript() << std::vector<unsigned char>(ss.begin(), ss.end());
}
} // namespace

//! P2AH with the other features: what is a key
BOOST_AUTO_TEST_CASE(tca_keys)
{
    // On Ravencoin's main net the rule covers coins from before too (P-8): an old coin of the form is no hash lock there
    SelectParams(CBaseChainParams::MAIN);
    {
        const CAssetAuthPreimage preimage(1, {"ACME#KEY"});
        Spend spend;
        spend.In(GetScriptForDestination(CAssetAuthID(preimage.GetHash())), RevealOf(preimage));
        BOOST_CHECK_EQUAL(spend.Auth(11), "bad-txns-assetauth-insufficient-owner-movement");
        BOOST_CHECK_EQUAL(spend.Auth(-1), "");
    }
    SelectParams(CBaseChainParams::REGTEST);
    const CAssetAuthPreimage preimage(1, {"ACME#KEY"});
    const CScript tca = GetScriptForDestination(CAssetAuthID(preimage.GetHash()));

    // A unique issued with version 2, on every base, not spent since
    for (const CScript& base : {BaseK(), BaseS()}) {
        Spend spend;
        spend.In(tca, RevealOf(preimage));
        spend.In(IssueV2(base, "ACME#KEY", COIN, true));
        BOOST_CHECK_EQUAL(spend.Auth(), "");
        BOOST_CHECK_EQUAL(spend.Auth(11), ""); // both coins are old: no token-controlled address, no rule
        Spend mixed;
        mixed.In(tca, RevealOf(preimage), 20);
        mixed.In(IssueV2(base, "ACME#KEY", COIN, true), CScript(), 10);
        BOOST_CHECK_EQUAL(mixed.Auth(15), "bad-txns-assetauth-insufficient-owner-movement"); // Q before assets_v2 is no asset
    }
    // Behind a token-controlled address itself
    {
        const CAssetAuthPreimage outer(1, {"ACME!"});
        Spend spend;
        spend.In(tca, RevealOf(preimage));
        spend.In(Transfer(GetScriptForDestination(CAssetAuthID(outer.GetHash())), "ACME#KEY"), RevealOf(outer));
        BOOST_CHECK_EQUAL(spend.Auth(), "bad-txns-assetauth-insufficient-owner-movement");
        spend.In(Transfer(BaseS(), "ACME!"));
        BOOST_CHECK_EQUAL(spend.Auth(), "");
    }
    // A metadata update carries no token (F-6). It can't be a coin, but if it were it would be no key
    {
        Spend spend;
        spend.In(tca, RevealOf(preimage));
        CReissueAsset update;
        update.strName = "ACME#KEY";
        update.nVersion = 2;
        update.nOperation = (int8_t)AssetUpdateOperation::METADATA;
        update.nUnits = -1;
        update.nReissuable = 0;
        update.nMetadataMutable = 1;
        CScript script = BaseK();
        update.ConstructTransaction(script);
        BOOST_CHECK(IsUnspendableAssetV2(script));
        spend.In(script);
        BOOST_CHECK_EQUAL(spend.Auth(), "bad-txns-assetauth-insufficient-owner-movement");
    }
    // An asset on P2SH from before isn't one
    {
        Spend spend;
        spend.In(tca, RevealOf(preimage), 20);
        spend.In(Transfer(BaseS(), "ACME#KEY"), CScript(), 10);
        BOOST_CHECK_EQUAL(spend.Auth(15), "bad-txns-assetauth-insufficient-owner-movement");
    }
    // A mineable asset is never a key
    std::string strError;
    BOOST_CHECK(!CAssetAuthPreimage(1, {"&ACME"}).IsValid(strError));
}

//! Registration of a mineable asset whose owner token is at a script, at a token-controlled address, or was there before assets_v2
BOOST_AUTO_TEST_CASE(mineable_on_every_base)
{
    SelectParams(CBaseChainParams::REGTEST);
    CMineableAsset asset;
    asset.strName = "&ACME";
    asset.nTotal = 1000 * COIN;
    asset.nPerBlock = 100 * COIN;
    asset.nInterval = 1;
    asset.nFundAmount = 10 * COIN;
    const CScript burn = GetScriptForDestination(DecodeDestination(GetParams().IssueMineableAssetBurnAddress()));
    for (const CScript& base : {BaseK(), BaseS(), BaseA()}) {
        Spend spend;
        spend.In(Transfer(base, "ACME!"));
        spend.mtx.vout.emplace_back(asset.RegistrationCost(), burn);
        spend.mtx.vout.emplace_back(0, asset.RegistrationScript());
        spend.mtx.vout.emplace_back(0, Transfer(base, "ACME!"));
        CMineableSchedule schedule;
        std::string strError;
        BOOST_CHECK_MESSAGE(CheckMineableRegistration(CTransaction(spend.mtx), spend.coins, 5, CMineableRegistry(), nullptr, schedule, strError), strError);
        BOOST_CHECK(schedule.fundScript == base);
        const bool fOld = CheckMineableRegistration(CTransaction(spend.mtx), spend.coins, 11, CMineableRegistry(), nullptr, schedule, strError);
        BOOST_CHECK_EQUAL(fOld, base.size() == 25); // nothing on P2SH was an asset before

        // Claims: miner and fund share on every base
        CMineableRegistry registry;
        schedule.asset = asset;
        schedule.fundScript = base;
        schedule.nStartHeight = 100;
        registry.mapSchedules["&ACME"] = schedule;
        BOOST_CHECK_EQUAL(MineableDigestLine(schedule), "M|&ACME|100000000000|10000000000|1|0|1000000000||100|0|" + HexStr(base.begin(), base.end()));
        for (const CScript& miner : {BaseK(), BaseS(), BaseA()}) {
            CMutableTransaction cb;
            cb.vin.resize(1);
            for (const CTxOut& out : MineableClaimOutputs(registry, miner, 103))
                cb.vout.push_back(out);
            BOOST_CHECK_EQUAL(cb.vout.size(), 2U);
            BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(CTransaction(cb), 103, true, registry, strError), strError);
            for (const CTxOut& out : cb.vout)
                BOOST_CHECK_EQUAL(RejectOf(out.scriptPubKey), "");
            cb.vout[0].scriptPubKey << OP_NOP;
            BOOST_CHECK(!CheckCoinbaseMineableOutputs(CTransaction(cb), 103, true, registry, strError));
        }
        // In a block before assets_v2, nothing on P2SH is an asset and the rest is refused
        CMutableTransaction cb;
        cb.vin.resize(1);
        cb.vout = MineableClaimOutputs(registry, base, 103);
        BOOST_CHECK_EQUAL(CheckCoinbaseMineableOutputs(CTransaction(cb), 103, false, registry, strError), base.size() == 23);
    }
    BOOST_CHECK_EQUAL(MINEABLE_DESTINATION_TYPES.size(), 3U);
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(record_undo_on_disk)
{
    std::vector<CAssetRecordUndo> undo(5);
    for (int i = 0; i < 5; i++) {
        undo[i].nEvent = CAssetRecordUndo::UPDATE + i;
        undo[i].nTx = i;
        undo[i].prior = CNewAsset("ACME", 5 * COIN, 2, 1, 0, "");
        undo[i].prior.nBurnedTotal = i;
    }
    undo[2].strAddress = "someone";
    undo[2].fPriorSet = true;
    CDataStream ss(SER_DISK, PROTOCOL_VERSION);
    ss << undo;
    std::vector<CAssetRecordUndo> back;
    ss >> back;
    BOOST_REQUIRE_EQUAL(back.size(), 5U);
    for (int i = 0; i < 5; i++) {
        BOOST_CHECK_EQUAL(back[i].nEvent, undo[i].nEvent);
        BOOST_CHECK_EQUAL(back[i].nTx, undo[i].nTx);
        BOOST_CHECK_EQUAL(back[i].prior.nBurnedTotal, i);
        BOOST_CHECK_EQUAL(back[i].strAddress, undo[i].strAddress);
        BOOST_CHECK_EQUAL(back[i].fPriorSet, undo[i].fPriorSet);
    }
}

//! EvrLight's transfer, c0 <n+1> 13 "rvn" 't' ...: v4.8.0 takes it (its parser looks for the marker one byte later too), and so
//! does assets_v2, on P2PKH and P2SH, as the transfer it always was (Evrmore keeps it the same way)
BOOST_AUTO_TEST_CASE(evrlight_padded_transfer)
{
    // EvrLight's swap vector (HTLC on P2SH, 5 GOLD), with this chain's marker
    const std::vector<unsigned char> bytes = ParseHex("a9141560ea68776eb3a8c5d96b221c662aaa5e492f5f87c0121372766e7404474f4c440065cd1d0000000075");
    const CScript script(bytes.begin(), bytes.end());
    const CScript p2pkh = CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, 0x11) << OP_EQUALVERIFY << OP_CHECKSIG;
    CScript onK(p2pkh);
    onK.insert(onK.end(), script.begin() + 23, script.end());
    for (const CScript& s : {script, onK}) {
        const bool fP2SH = s == script;
        BOOST_CHECK(s.IsPaddedAssetTransfer());
        // v4.8.0 reads the K form as a transfer; the P2SH form is an asset only with assets_v2
        for (const bool fAssetsV2 : {false, true}) {
            if (fP2SH && !fAssetsV2)
                continue;
            int nType = 0, nScriptType = 0, nStart = 0;
            bool fIsOwner = true;
            BOOST_CHECK(s.IsAssetScript(nType, nScriptType, fIsOwner, nStart, fAssetsV2));
            BOOST_CHECK_EQUAL(nType, TX_TRANSFER_ASSET);
            BOOST_CHECK_EQUAL(nScriptType, fP2SH ? TX_SCRIPTHASH : TX_PUBKEYHASH);
            BOOST_CHECK_EQUAL(nStart, fP2SH ? 30 : 32); // after the letter
            // The data of the K form is read from where the marker is only with transfer_script (active on main net since
            // 2020); this test's chain doesn't have it, and before it v4.8.0 read from byte 31
            if (!fP2SH && !AreTransferScriptsSizeDeployed())
                continue;
            CAssetTransfer transfer;
            std::string strAddress;
            BOOST_CHECK(TransferAssetFromScript(s, transfer, strAddress, fAssetsV2));
            BOOST_CHECK(transfer.strName == "GOLD" && transfer.nAmount == 5 * COIN);
        }
        if (!fP2SH && !AreTransferScriptsSizeDeployed())
            continue;
        std::string strReject;
        BOOST_CHECK_MESSAGE(CheckAssetV2Output(CTxOut(0, s), strReject), strReject);
        BOOST_CHECK_MESSAGE(IsStrictAssetScript(s, strReject), strReject);
    }
    BOOST_CHECK(script.IsP2SHAssetScript());

    // That byte only, the transfer only, P2PKH and P2SH only
    std::vector<CScript> others;
    CScript other(script);
    other[25] = 0x12;
    others.push_back(other);
    other = script;
    other[29] = 'o';
    others.push_back(other);
    other = script;
    other[24] = 0x13; // push one byte longer than the data
    others.push_back(other);
    CScript onA = CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, 0x11) << OP_EQUAL << OP_NIP;
    onA.insert(onA.end(), script.begin() + 23, script.end());
    others.push_back(onA);
    for (const CScript& s : others) {
        std::string strReject;
        BOOST_CHECK(!s.IsPaddedAssetTransfer());
        BOOST_CHECK(!IsStrictAssetScript(s, strReject));
    }
}

//! Burns count from every base to the burn-mint holder, and only there
BOOST_AUTO_TEST_CASE(burn_holder)
{
    SelectParams(CBaseChainParams::REGTEST);
    const CScript holder = GetScriptForDestination(DecodeDestination(GetParams().BurnMintAddress()));
    std::string name;
    CAmount amount = 0;
    BOOST_CHECK(AssetBurnFromOutput(CTxOut(0, Transfer(holder, "ACME", 7)), name, amount));
    BOOST_CHECK_EQUAL(amount, 7);
    // The same 20 bytes on the other bases are other holders
    const uint160 hash(std::vector<unsigned char>(holder.begin() + 3, holder.begin() + 23));
    BOOST_CHECK(!AssetBurnFromOutput(CTxOut(0, Transfer(GetScriptForDestination(CScriptID(hash)), "ACME", 7)), name, amount));
    BOOST_CHECK(!AssetBurnFromOutput(CTxOut(0, Transfer(GetScriptForDestination(CAssetAuthID(hash)), "ACME", 7)), name, amount));
    for (const std::string& other : {"&ACME", "ACME!", "ACME#1", "#KYC", "ACME~CHAN"})
        BOOST_CHECK(!AssetBurnFromOutput(CTxOut(0, Transfer(holder, other)), name, amount));
    SelectParams(CBaseChainParams::MAIN);
}

namespace {
//! CScript::IsAssetScript of v4.8.0
bool OldIsAssetScript(const CScript& script, int& nType, bool& fIsOwner, int& nStartingIndex)
{
    if (script.size() > 31) {
        if (script[25] == OP_RVN_ASSET) {
            int index = -1;
            if (script[27] == RVN_R) {
                if (script[28] == RVN_V)
                    if (script[29] == RVN_N)
                        index = 30;
            } else {
                if (script[28] == RVN_R)
                    if (script[29] == RVN_V)
                        if (script[30] == RVN_N)
                            index = 31;
            }
            if (index > 0) {
                nStartingIndex = index + 1;
                if (script[index] == RVN_T) {
                    nType = TX_TRANSFER_ASSET;
                    return true;
                } else if (script[index] == RVN_Q && script.size() > 39) {
                    nType = TX_NEW_ASSET;
                    fIsOwner = false;
                    return true;
                } else if (script[index] == RVN_O) {
                    nType = TX_NEW_ASSET;
                    fIsOwner = true;
                    return true;
                } else if (script[index] == RVN_R) {
                    nType = TX_REISSUE_ASSET;
                    return true;
                }
            }
        }
    }
    return false;
}
} // namespace

//! Every parser of the new forms on bytes that are almost right, and the reading of v4.8.0 for what comes before
BOOST_AUTO_TEST_CASE(parsers_on_mutated_bytes)
{
    SelectParams(CBaseChainParams::MAIN);
    std::vector<std::vector<unsigned char> > seeds;
    for (const auto& item : AllVectors()) {
        const UniValue& input = item.second.second["input"];
        for (const std::string& key : {"script", "preimage", "data", "payload"})
            if (input.isObject() && input.exists(key) && input[key].isStr() && IsHex(input[key].get_str()))
                seeds.push_back(ParseHex(input[key].get_str()));
    }
    for (const CScript& base : {BaseK(), BaseS(), BaseA()})
        for (const CScript& script : {Transfer(base, "ACME"), IssueV2(base, "ACME", COIN), IssueV2(base, "ACME#1", COIN, true),
                                      UpdateV2(base, "ACME", AssetUpdateOperation::METADATA, 0), UpdateV2(base, "ACME", AssetUpdateOperation::REMINT, COIN)})
            seeds.emplace_back(script.begin(), script.end());
    CMineableAsset registration;
    registration.strName = "&ACME";
    registration.nTotal = 1000 * COIN;
    registration.nPerBlock = 100 * COIN;
    registration.nInterval = 1;
    const CScript registrationScript = registration.RegistrationScript();
    seeds.emplace_back(registrationScript.begin(), registrationScript.end());
    CScript verifier;
    CNullAssetTxVerifierString(std::string(80, 'A')).ConstructTransaction(verifier);
    seeds.emplace_back(verifier.begin(), verifier.end());
    BOOST_CHECK(seeds.size() > 100);

    FastRandomContext random(true);
    const unsigned char SPECIAL[] = {0x00, 0x01, 0x14, 0x15, 0x21, 0x4b, 0x4c, 0x4d, 0x4e, 0x50, 0x52, 0x51, 0x6a, 0x72, 0x75, 0x76, 0x77, 0x7f, 0x80, 0x87, 0x88, 0xa9, 0xac, 0xc0, 0xfd, 0xff};
    int nAccepted = 0, nAssets = 0;
    for (const auto& seed : seeds) {
        for (int n = 0; n < 400; n++) {
            std::vector<unsigned char> bytes = seed;
            for (int changes = random.randrange(4); changes > 0 && !bytes.empty(); changes--) {
                const size_t pos = random.randrange(bytes.size());
                const unsigned char value = random.randbool() ? SPECIAL[random.randrange(sizeof(SPECIAL))] : (unsigned char)random.randbits(8);
                switch (random.randrange(5)) {
                case 0: bytes[pos] = value; break;
                case 1: bytes[pos] ^= 1 << random.randrange(8); break;
                case 2: bytes.insert(bytes.begin() + pos, value); break;
                case 3: bytes.erase(bytes.begin() + pos); break;
                case 4: bytes.resize(pos); break;
                }
            }
            const CScript script(bytes.begin(), bytes.end());

            // Before: v4.8.0's reading, for every script there is
            int nType = -1, nOldType = -1, nStart = -1, nOldStart = -1, nScriptType;
            bool fOwner = false, fOldOwner = false;
            const bool fOld = OldIsAssetScript(script, nOldType, fOldOwner, nOldStart);
            BOOST_CHECK_EQUAL(script.IsAssetScript(nType, nScriptType, fOwner, nStart, false), fOld);
            if (fOld)
                BOOST_CHECK(nType == nOldType && nStart == nOldStart && fOwner == fOldOwner);
            // What isn't of a new form is read the same way after
            if (!script.HasAssetV2Form()) {
                BOOST_CHECK_EQUAL(script.IsAssetScript(nType, nScriptType, fOwner, nStart, true), fOld);
                if (fOld)
                    BOOST_CHECK(nType == nOldType && nStart == nOldStart && fOwner == fOldOwner);
            }

            // After: whatever passes is the one encoding of what it decodes to
            std::string strReject, strName, strAddress;
            CAmount nAmount;
            const bool fValid = CheckAssetV2Output(CTxOut(0, script), strReject);
            BOOST_CHECK_EQUAL(fValid, strReject.empty());
            int nBaseType;
            size_t nBaseSize;
            if (fValid && script.GetAssetBase(nBaseType, nBaseSize) && (nBaseType != TX_PUBKEYHASH || script.HasAssetV2Letter())) {
                nAccepted++;
                BOOST_CHECK(script.IsAssetScript(nType, nScriptType, fOwner, nStart, true) && nScriptType == nBaseType);
                CAssetOutputEntry data;
                BOOST_CHECK(GetAssetData(script, data, true));
                BOOST_CHECK(GetScriptForDestination(data.destination) == CScript(script.begin(), script.begin() + nBaseSize));
                CNewAsset issue;
                CReissueAsset update;
                CScript again(script.begin(), script.begin() + nBaseSize);
                if (script[nStart - 1] == RVN_ISSUE_V2) {
                    BOOST_CHECK(IssueV2FromScript(script, issue, strReject));
                    issue.ConstructTransaction(again);
                    BOOST_CHECK(again == script);
                } else if (script[nStart - 1] == RVN_UPDATE_V2) {
                    BOOST_CHECK(UpdateV2FromScript(script, update, strReject));
                    update.ConstructTransaction(again);
                    BOOST_CHECK(again == script);
                }
            }

            // Nothing here may throw or read past the end (run it with the sanitizers)
            nAssets += script.IsAnyAssetScript();
            GetAssetInfoFromScript(script, strName, nAmount, true);
            GetAssetInfoFromScript(script, strName, nAmount, false);
            IsUnspendableAssetV2(script);
            script.IsUnspendable();
            OutputNeedsAssetsV2(CTxOut(0, script));
            uint160 hash;
            GetAssetAddressIndexType(CTxOut(0, script), true, hash, strName, nAmount);
            CTxDestination dest;
            ExtractDestination(script, dest, true);
            ExtractDestination(script, dest, false);
            CNullAssetTxData nullData;
            AnyAssetNullDataFromScript(script, nullData, strAddress, true);
            CNullAssetTxVerifierString text;
            AssetNullVerifierDataFromScript(script, text, true);
            AssetNullVerifierDataFromScript(script, text, false);
            CMineableAsset mineable;
            if (MineableRegistrationFromScript(script, mineable))
                BOOST_CHECK(mineable.RegistrationScript() == script);
            IsMineableTransferScript(script, true);
            AssetBurnFromOutput(CTxOut(0, script), strName, nAmount);
            CAssetAuthPreimage preimage;
            if (AssetAuthPreimageStrictFromRaw(bytes, preimage, strReject)) {
                CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
                ss << preimage;
                BOOST_CHECK(std::vector<unsigned char>(ss.begin(), ss.end()) == bytes);
            }
            CNewAsset issue;
            CReissueAsset update;
            if (DecodeIssueV2(bytes, issue, strReject))
                BOOST_CHECK(EncodeIssueV2(issue) == bytes);
            if (DecodeUpdateV2(bytes, update, strReject))
                BOOST_CHECK(EncodeUpdateV2(update) == bytes);
            CMutableTransaction mtx;
            mtx.vin.emplace_back(COutPoint(uint256S("01"), 0), script);
            mtx.vout.emplace_back(0, script);
            for (const bool fActive : {false, true}) {
                CValidationState state;
                ContextualCheckAssetForm(CTransaction(mtx), state, fActive, false, true);
            }
        }
    }
    BOOST_CHECK(nAccepted > 1000 && nAssets > nAccepted);
}

BOOST_AUTO_TEST_SUITE_END()
