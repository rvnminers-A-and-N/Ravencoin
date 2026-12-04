// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Mineable assets (assets_v2, docs/proposals/mineable-assets.md)

#include <assets/assets.h>
#include <assets/mineable.h>

#include <test/test_raven.h>

#include <boost/test/unit_test.hpp>

#include <arith_uint256.h>
#include <base58.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <core_io.h>
#include <hash.h>
#include <policy/policy.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/standard.h>
#include <univalue.h>
#include <utilstrencodings.h>
#include <validation.h>

#include "data/assets_v2_mineable.json.h"
#include "data/mineable_coinbase.json.h"
#include "data/mineable_invalid.json.h"
#include "data/mineable_valid.json.h"

extern UniValue read_json(const std::string& jsondata);

namespace {

CMineableAsset ExampleAsset()
{
    CMineableAsset asset;
    asset.strName = "&MYCOIN";
    asset.nTotal = 1000 * COIN;
    asset.nPerBlock = 100 * COIN;
    asset.nInterval = 5;
    asset.nUnits = 0;
    asset.nFundAmount = 10 * COIN;
    return asset;
}

CScript TransferTo(const CKeyID& key, const std::string& name, CAmount amount)
{
    CScript script = GetScriptForDestination(key);
    CAssetTransfer(name, amount).ConstructTransaction(script);
    return script;
}

CScript MineableOutput(const CScript& base, const std::string& name, CAmount amount)
{
    CScript script = base;
    const CScript suffix = MineableTransferSuffix(name, amount);
    script.insert(script.end(), suffix.begin(), suffix.end());
    return script;
}

/** The burn address construction: pad with X to 34 characters, keep 21 bytes, recompute the checksum */
std::string BurnAddressFromText(std::string text)
{
    text.resize(34, 'X');
    std::vector<unsigned char> raw;
    BOOST_CHECK(DecodeBase58(text, raw));
    BOOST_CHECK_EQUAL(raw.size(), 25U);
    raw.resize(21);
    uint256 hash = Hash(raw.begin(), raw.end());
    raw.insert(raw.end(), hash.begin(), hash.begin() + 4);
    return EncodeBase58(raw);
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(mineable_tests, BasicTestingSetup)

    BOOST_AUTO_TEST_CASE(mineable_name_test)
    {
        AssetType type;
        BOOST_CHECK(IsAssetNameValid("&MYCOIN", type));
        BOOST_CHECK(type == AssetType::MINEABLE);
        BOOST_CHECK(!IsAssetNameValid("&MY", type));
        BOOST_CHECK(!IsAssetNameValid("&my", type));
        BOOST_CHECK(!IsAssetNameValid("&RVN", type));
        BOOST_CHECK(!IsAssetNameValid("&_ABC", type));
        BOOST_CHECK(!IsAssetNameValid("&", type));
        BOOST_CHECK(!IsAssetNameValid("&MYCOIN!", type));

        // Sub-assets, at any depth
        BOOST_CHECK(IsAssetNameValid("&MYCOIN/SUB", type));
        BOOST_CHECK(type == AssetType::MINEABLE);
        BOOST_CHECK(IsAssetNameValid("&MYCOIN/A/B.C/D_E", type));
        BOOST_CHECK(type == AssetType::MINEABLE);
        for (const std::string& bad : {"&MYCOIN/", "&/SUB", "&MYCOIN//SUB", "&MYCOIN/sub", "&MYCOIN/.SUB", "&MYCOIN/SUB!", "&MYCOIN/SUB#1",
                                       "&MYCOIN/SUB~CHAN", "&MYCOIN/&SUB", "&&MYCOIN", "&#MYCOIN", "&$MYCOIN", "MYCOIN/&SUB", "&MYCOIN^VOTE"})
            BOOST_CHECK_MESSAGE(!IsAssetNameValid(bad, type), bad);
        // Every other asset type keeps its names: no "&" name is one, whatever the type
        for (const std::string& other : {"MYCOIN", "MYCOIN/SUB", "MYCOIN!", "MYCOIN/SUB!", "MYCOIN#&", "MYCOIN~CHAN", "#MYCOIN", "#MYCOIN/#SUB", "$MYCOIN"}) {
            BOOST_CHECK_MESSAGE(IsAssetNameValid(other, type), other);
            BOOST_CHECK_MESSAGE(type != AssetType::MINEABLE, other);
        }

        // Length: what follows the "&" is at most 30 characters, so its owner token name fits 31
        const std::string root30(30, 'A');
        BOOST_CHECK(IsAssetNameValid(root30 + "!", type));
        BOOST_CHECK(IsAssetNameValid("&" + root30, type));
        BOOST_CHECK(!IsAssetNameValid("&" + root30 + "A", type));
        const std::string sub30 = "ROOT/" + std::string(25, 'B');
        BOOST_CHECK(IsAssetNameValid("&" + sub30, type));
        BOOST_CHECK(!IsAssetNameValid("&" + sub30 + "B", type));

        // Owner tokens: the one named like the asset gets the fund share; a sub-asset also needs the root's
        BOOST_CHECK_EQUAL(MineableFundToken("&MYCOIN"), "MYCOIN!");
        BOOST_CHECK_EQUAL(MineableFundToken("&MYCOIN/A/B"), "MYCOIN/A/B!");
        BOOST_CHECK(MineableRequiredTokens("&MYCOIN") == std::vector<std::string>({"MYCOIN!"}));
        BOOST_CHECK(MineableRequiredTokens("&MYCOIN/A/B") == std::vector<std::string>({"MYCOIN/A/B!", "MYCOIN!"}));

        // A plain issue of an "&" name is refused
        std::string strError;
        BOOST_CHECK(!CheckNewAsset(CNewAsset("&MYCOIN", 1000 * COIN), strError));
        BOOST_CHECK(!CheckNewAsset(CNewAsset("&MYCOIN/SUB", 1000 * COIN), strError));
    }

    BOOST_AUTO_TEST_CASE(mineable_params_test)
    {
        std::string strError;
        CMineableAsset asset = ExampleAsset();
        BOOST_CHECK_MESSAGE(asset.IsValid(strError), strError);
        BOOST_CHECK_EQUAL(asset.Payouts(), 10);
        BOOST_CHECK_EQUAL(asset.RegistrationCost(), 500 * COIN);

        asset.nPerBlock = 1 * COIN; // 1000 issuance blocks: 1000 RVN
        asset.nFundAmount = 0;
        BOOST_CHECK(asset.IsValid(strError));
        BOOST_CHECK_EQUAL(asset.RegistrationCost(), 1000 * COIN);

        CMineableAsset bad = ExampleAsset();
        bad.nPerBlock = 300 * COIN;
        BOOST_CHECK(!bad.IsValid(strError));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-total-not-multiple-of-per-block");

        bad = ExampleAsset();
        bad.nFundAmount = bad.nPerBlock;
        BOOST_CHECK(!bad.IsValid(strError));

        bad = ExampleAsset();
        bad.nInterval = 0;
        BOOST_CHECK(!bad.IsValid(strError));
        bad.nInterval = 10081;
        BOOST_CHECK(!bad.IsValid(strError));

        bad = ExampleAsset();
        bad.nPerBlock = 100 * COIN + 1; // not a whole unit with 0 decimals
        bad.nTotal = bad.nPerBlock * 10;
        BOOST_CHECK(!bad.IsValid(strError));

        bad = ExampleAsset();
        bad.strName = "MYCOIN";
        BOOST_CHECK(!bad.IsValid(strError));

        // Quantity: 1 to 21 billion (issue #1120)
        CMineableAsset qty = ExampleAsset();
        qty.nFundAmount = 0;
        qty.nTotal = qty.nPerBlock = 1 * COIN;
        BOOST_CHECK(qty.IsValid(strError));
        qty.nTotal = qty.nPerBlock = 21000000000 * COIN;
        BOOST_CHECK(qty.IsValid(strError));
        qty.nTotal = qty.nPerBlock = 21000000000 * COIN + 1;
        qty.nUnits = 8;
        BOOST_CHECK(!qty.IsValid(strError));
        qty.nTotal = qty.nPerBlock = COIN - 1;
        BOOST_CHECK(!qty.IsValid(strError));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-amounts");

        // The worked examples in issue #1120 (21 million units)
        CMineableAsset example;
        example.strName = "&MYCORPCOIN";
        example.nTotal = 21000000 * COIN;
        for (const auto& option : std::vector<std::pair<std::pair<int, int>, int>>{{{100, 1}, 210000}, {{6000, 60}, 3500}, {{1000, 60}, 21000}}) {
            example.nPerBlock = option.first.first * COIN;
            example.nInterval = option.first.second;
            BOOST_CHECK(example.IsValid(strError));
            BOOST_CHECK_EQUAL(example.RegistrationCost(), option.second * COIN);
        }

        // A cost above MAX_MONEY can't be paid, and doesn't overflow
        example.nUnits = 8;
        example.nTotal = 21000000000 * COIN;
        example.nPerBlock = 1;
        BOOST_CHECK(example.RegistrationCost() > MAX_MONEY);

        // Hash: none, an IPFS multihash or a txid
        CMineableAsset hash = ExampleAsset();
        hash.strHash = DecodeAssetData("QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E");
        BOOST_CHECK(hash.IsValid(strError));
        hash.strHash = std::string(32, 'x');
        BOOST_CHECK(hash.IsValid(strError));
        hash.strHash = std::string(34, 'x');
        BOOST_CHECK(!hash.IsValid(strError));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-hash");
        hash.strHash = std::string(33, 'x');
        BOOST_CHECK(!hash.IsValid(strError));
    }

    BOOST_AUTO_TEST_CASE(mineable_valid_vectors_test)
    {
        UniValue tests = read_json(std::string(json_tests::mineable_valid, json_tests::mineable_valid + sizeof(json_tests::mineable_valid)));
        BOOST_CHECK(tests.size() >= 9);
        for (unsigned int i = 0; i < tests.size(); i++) {
            const UniValue& t = tests[i];
            const std::string comment = t["comment"].get_str();
            CMineableAsset asset;
            asset.strName = t["name"].get_str();
            asset.nTotal = t["total"].get_int64();
            asset.nPerBlock = t["per_block"].get_int64();
            asset.nInterval = t["nth_block"].get_int();
            asset.nUnits = t["units"].get_int();
            asset.nFundAmount = t["fund_amount"].get_int64();
            asset.strHash = DecodeAssetData(t["ipfs_hash"].get_str());
            std::string strError;
            BOOST_CHECK_MESSAGE(asset.IsValid(strError), comment + ": " + strError);
            BOOST_CHECK_MESSAGE(asset.RegistrationCost() == t["cost"].get_int64(), comment);
            const std::vector<unsigned char> payload = asset.EncodePayload();
            BOOST_CHECK_EQUAL(HexStr(payload.begin(), payload.end()), t["payload"].get_str());
            const CScript script = asset.RegistrationScript();
            BOOST_CHECK_EQUAL(HexStr(script.begin(), script.end()), t["script"].get_str());

            CMineableAsset parsed;
            BOOST_CHECK_MESSAGE(MineableRegistrationFromScript(script, parsed), comment);
            BOOST_CHECK_EQUAL(parsed.strName, asset.strName);
            BOOST_CHECK_EQUAL(parsed.nTotal, asset.nTotal);
            BOOST_CHECK_EQUAL(parsed.nPerBlock, asset.nPerBlock);
            BOOST_CHECK_EQUAL(parsed.nInterval, asset.nInterval);
            BOOST_CHECK_EQUAL(parsed.nUnits, asset.nUnits);
            BOOST_CHECK_EQUAL(parsed.nFundAmount, asset.nFundAmount);
            BOOST_CHECK(parsed.strHash == asset.strHash);
            BOOST_CHECK_EQUAL(EncodeAssetData(parsed.strHash), t["ipfs_hash"].get_str());

            // Standard whatever its size, and relayed with -datacarrier=0
            txnouttype type, scriptType;
            BOOST_CHECK_MESSAGE(IsStandard(script, type, scriptType), comment);
            BOOST_CHECK(type == TX_NULL_DATA);
            fAcceptDatacarrier = false;
            BOOST_CHECK_MESSAGE(IsStandard(script, type, scriptType), comment);
            fAcceptDatacarrier = true;
            BOOST_CHECK(script.size() <= 102);
        }
    }

    BOOST_AUTO_TEST_CASE(mineable_invalid_vectors_test)
    {
        UniValue tests = read_json(std::string(json_tests::mineable_invalid, json_tests::mineable_invalid + sizeof(json_tests::mineable_invalid)));
        BOOST_CHECK(tests.size() >= 30);
        for (unsigned int i = 0; i < tests.size(); i++) {
            const std::string comment = tests[i][0].get_str();
            const std::vector<unsigned char> raw = ParseHex(tests[i][1].get_str());
            const CScript script(raw.begin(), raw.end());
            // The node sees a registration, and refuses it
            BOOST_CHECK_MESSAGE(IsMineableRegistrationAttempt(script), comment);
            CMutableTransaction mtx;
            mtx.vout.emplace_back(0, script);
            CMineableAsset asset;
            BOOST_CHECK_MESSAGE(MineableRegistrationFromTx(CTransaction(mtx), asset), comment);
            CCoinsView dummy;
            CCoinsViewCache view(&dummy);
            CMineableSchedule schedule;
            std::string strError;
            BOOST_CHECK_MESSAGE(!CheckMineableRegistration(CTransaction(mtx), view, 0, CMineableRegistry(), nullptr, schedule, strError), comment);
            BOOST_CHECK_MESSAGE(strError == tests[i][2].get_str(), comment + ": " + strError);
        }

        // Too large for a data carrier and not a registration: not standard
        txnouttype type, scriptType;
        std::vector<unsigned char> data = ExampleAsset().EncodePayload();
        data.resize(90);
        BOOST_CHECK(!IsStandard(CScript() << OP_RETURN << data, type, scriptType));
    }

    BOOST_AUTO_TEST_CASE(mineable_burn_address_test)
    {
        // The construction reproduces every existing burn address ...
        SelectParams(CBaseChainParams::MAIN);
        BOOST_CHECK_EQUAL(GetParams().IssueAssetBurnAddress(), BurnAddressFromText("RXissueAsset"));
        BOOST_CHECK_EQUAL(GetParams().ReissueAssetBurnAddress(), BurnAddressFromText("RXReissueAsset"));
        BOOST_CHECK_EQUAL(GetParams().IssueSubAssetBurnAddress(), BurnAddressFromText("RXissueSubAsset"));
        BOOST_CHECK_EQUAL(GetParams().IssueUniqueAssetBurnAddress(), BurnAddressFromText("RXissueUniqueAsset"));
        BOOST_CHECK_EQUAL(GetParams().IssueMsgChannelAssetBurnAddress(), BurnAddressFromText("RXissueMsgChanneLAsset"));
        BOOST_CHECK_EQUAL(GetParams().IssueQualifierAssetBurnAddress(), BurnAddressFromText("RXissueQuaLifier"));
        BOOST_CHECK_EQUAL(GetParams().IssueSubQualifierAssetBurnAddress(), BurnAddressFromText("RXissueSubQuaLifier"));
        BOOST_CHECK_EQUAL(GetParams().IssueRestrictedAssetBurnAddress(), BurnAddressFromText("RXissueRestricted"));
        BOOST_CHECK_EQUAL(GetParams().AddNullQualifierTagBurnAddress(), BurnAddressFromText("RXaddTagBurn"));
        BOOST_CHECK_EQUAL(GetParams().GlobalBurnAddress(), BurnAddressFromText("RXBurn"));
        // ... and gives the one for mineable registrations (base58 has no lower case L)
        BOOST_CHECK_EQUAL(GetParams().IssueMineableAssetBurnAddress(), BurnAddressFromText("RXissueMineabLeAsset"));
        BOOST_CHECK_EQUAL(GetParams().IssueMineableAssetBurnAddress(), "RXissueMineabLeAssetXXXXXXXXaxx3ut");
        BOOST_CHECK(IsValidDestinationString(GetParams().IssueMineableAssetBurnAddress()));
        BOOST_CHECK(GetParams().IsBurnAddress(GetParams().IssueMineableAssetBurnAddress()));
        BOOST_CHECK_EQUAL(GetBurnAddress(AssetType::MINEABLE), GetParams().IssueMineableAssetBurnAddress());
        for (const std::string& chain : {CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
            SelectParams(chain);
            BOOST_CHECK_EQUAL(GetParams().IssueAssetBurnAddress(), BurnAddressFromText("n1issueAsset"));
            BOOST_CHECK_EQUAL(GetParams().IssueMineableAssetBurnAddress(), BurnAddressFromText("n1issueMineabLeAsset"));
            BOOST_CHECK_EQUAL(GetParams().IssueMineableAssetBurnAddress(), "n1issueMineabLeAssetXXXXXXXXYecPzM");
            BOOST_CHECK(IsValidDestinationString(GetParams().IssueMineableAssetBurnAddress()));
            BOOST_CHECK(GetParams().IsBurnAddress(GetParams().IssueMineableAssetBurnAddress()));
        }
    }

    BOOST_AUTO_TEST_CASE(mineable_coinbase_vector_test)
    {
        // The first is the example in docs/proposals/mineable-assets-pools.md; the others claim a backlog
        SelectParams(CBaseChainParams::MAIN);
        UniValue tests = read_json(std::string(json_tests::mineable_coinbase, json_tests::mineable_coinbase + sizeof(json_tests::mineable_coinbase)));
        BOOST_CHECK_EQUAL(tests.size(), 3U);
        for (unsigned int n = 0; n < tests.size(); n++) {
            const UniValue& t = tests[n];
            auto script = [&](const std::string& key) {
                std::vector<unsigned char> raw = ParseHex(t[key].get_str());
                return CScript(raw.begin(), raw.end());
            };
            CMineableSchedule schedule;
            schedule.asset.strName = t["name"].get_str();
            schedule.asset.nTotal = t["total"].get_int64();
            schedule.asset.nPerBlock = t["per_block"].get_int64();
            schedule.asset.nInterval = t["nth_block"].get_int();
            schedule.asset.nUnits = t["units"].get_int();
            schedule.asset.nFundAmount = t["fund_amount"].get_int64();
            schedule.nStartHeight = t["start_height"].get_int();
            schedule.nClaimed = t["payouts_claimed"].get_int64();
            schedule.fundScript = script("owner_script");
            CMineableRegistry registry;
            registry.mapSchedules[schedule.asset.strName] = schedule;
            const int nHeight = t["height"].get_int();
            BOOST_CHECK_EQUAL(schedule.Backlog(nHeight), t["backlog"].get_int64());
            BOOST_CHECK_EQUAL(schedule.ClaimablePayouts(nHeight), t["claim_payouts"].get_int64());

            CMutableTransaction mtx;
            BOOST_CHECK(DecodeHexTx(mtx, t["coinbase"].get_str(), true));
            const CTransaction coinbase(mtx);
            BOOST_CHECK(coinbase.IsCoinBase());
            CValidationState state;
            BOOST_CHECK_MESSAGE(CheckTransaction(coinbase, state), state.GetRejectReason());
            const CScript expect = CScript() << nHeight;
            BOOST_CHECK(std::equal(expect.begin(), expect.end(), coinbase.vin[0].scriptSig.begin()));
            std::string strError;
            BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase, nHeight, true, registry, strError), strError);
            registry.mapSchedules[schedule.asset.strName].nClaimed = schedule.asset.Payouts();
            BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase, nHeight, true, registry, strError));
            registry.mapSchedules[schedule.asset.strName].nClaimed = schedule.nClaimed;

            // The node's own claim is byte for byte the same
            const std::vector<CTxOut> outs = MineableClaimOutputs(registry, script("miner_script"), nHeight);
            BOOST_CHECK_EQUAL(outs.size(), 2U);
            BOOST_CHECK(coinbase.vout.size() == 3 && coinbase.vout[0].scriptPubKey == script("miner_script"));
            BOOST_CHECK(coinbase.vout[1] == outs[0]);
            BOOST_CHECK(coinbase.vout[2] == outs[1]);
            BOOST_CHECK(coinbase.vout[2].scriptPubKey == script("fund_script"));
            const CScript suffix = MineableTransferSuffix(schedule.asset.strName, (schedule.asset.nPerBlock - schedule.asset.nFundAmount) * t["claim_payouts"].get_int64());
            BOOST_CHECK(suffix == script("miner_script_suffix"));
        }
        SelectParams(CBaseChainParams::REGTEST);
    }

    BOOST_AUTO_TEST_CASE(mineable_spec_vectors_test)
    {
        // The groups of the joint assets_v2 specification's vectors that concern mineable assets: names (Ravencoin's),
        // burn addresses, claims and costs
        UniValue groups = read_json(std::string(json_tests::assets_v2_mineable, json_tests::assets_v2_mineable + sizeof(json_tests::assets_v2_mineable)));
        const std::map<std::string, AssetType> types{{"ROOT", AssetType::ROOT}, {"SUB", AssetType::SUB}, {"UNIQUE", AssetType::UNIQUE},
            {"OWNER", AssetType::OWNER}, {"MSGCHANNEL", AssetType::MSGCHANNEL}, {"VOTE", AssetType::VOTE}, {"QUALIFIER", AssetType::QUALIFIER},
            {"SUB_QUALIFIER", AssetType::SUB_QUALIFIER}, {"RESTRICTED", AssetType::RESTRICTED}, {"MINEABLE", AssetType::MINEABLE}};
        unsigned int nRun = 0;
        for (unsigned int g = 0; g < groups.size(); g++) {
            const std::string group = groups[g]["group"].get_str();
            const UniValue& vectors = groups[g]["vectors"];
            for (unsigned int i = 0; i < vectors.size(); i++, nRun++) {
                const std::string id = vectors[i]["id"].get_str();
                const UniValue& input = vectors[i]["input"];
                const UniValue& expect = vectors[i]["expect"];
                if (group == "NAME") {
                    AssetType type = AssetType::INVALID;
                    const bool fValid = IsAssetNameValid(input["name"].get_str(), type);
                    const std::string want = expect["type"].get_str();
                    BOOST_CHECK_MESSAGE(fValid == (want != "INVALID"), id);
                    if (want != "INVALID") {
                        BOOST_CHECK_MESSAGE(types.count(want) && types.at(want) == type, id);
                    }
                } else if (group == "BURN") {
                    BOOST_CHECK_EQUAL(BurnAddressFromText(input["text"].get_str()), expect["address"].get_str());
                } else if (group == "COST") {
                    CMineableAsset asset;
                    asset.nTotal = input["total"].get_int64();
                    asset.nPerBlock = input["per_block"].get_int64();
                    BOOST_CHECK_MESSAGE(asset.RegistrationCost() == expect["cost"].get_int64(), id);
                } else if (group == "CLAIM") {
                    const UniValue& s = input["schedule"];
                    CMineableSchedule schedule;
                    schedule.asset.strName = input["asset"].get_str();
                    schedule.asset.nTotal = s["total"].get_int64();
                    schedule.asset.nPerBlock = s["per_block"].get_int64();
                    schedule.asset.nInterval = s["nth_block"].get_int();
                    schedule.asset.nFundAmount = s["fund"].get_int64();
                    schedule.nStartHeight = s["start_height"].get_int();
                    schedule.nClaimed = s["payouts_claimed"].get_int64();
                    const int nHeight = input["height"].get_int();
                    BOOST_CHECK_MESSAGE(schedule.MaturedPayouts(nHeight) == expect["matured"].get_int64(), id);
                    BOOST_CHECK_MESSAGE(schedule.Backlog(nHeight) == expect["backlog"].get_int64(), id);
                    const int64_t nPayouts = schedule.ClaimablePayouts(nHeight);
                    BOOST_CHECK_MESSAGE(nPayouts == expect["payouts"].get_int64(), id);
                    const CAmount nMiner = nPayouts * (schedule.asset.nPerBlock - schedule.asset.nFundAmount);
                    const CAmount nFund = nPayouts * schedule.asset.nFundAmount;
                    BOOST_CHECK_MESSAGE(nMiner == expect["miner_amount"].get_int64(), id);
                    BOOST_CHECK_MESSAGE(nFund == expect["fund_amount"].get_int64(), id);
                    if (nPayouts == 0 || vectors[i]["chain"].get_str() != "rvn")
                        continue; // Evrmore's outputs differ in the marker
                    const CScript suffix = MineableTransferSuffix(schedule.asset.strName, nMiner);
                    BOOST_CHECK_EQUAL(HexStr(suffix.begin(), suffix.end()), expect["miner_script_suffix"].get_str());
                    for (const std::string& minerType : {"p2pkh", "p2sh", "p2ah"}) {
                        const std::vector<std::string> fundTypes = nFund > 0 ? std::vector<std::string>{"p2pkh", "p2sh", "p2ah"} : std::vector<std::string>{""};
                        for (const std::string& fundType : fundTypes) {
                            CMutableTransaction cb;
                            cb.vin.resize(1);
                            const std::vector<unsigned char> miner = ParseHex(expect["miner_outputs"][minerType].get_str());
                            cb.vout.emplace_back(0, CScript(miner.begin(), miner.end()));
                            if (nFund > 0) {
                                const std::vector<unsigned char> fund = ParseHex(expect["fund_outputs"][fundType].get_str());
                                cb.vout.emplace_back(0, CScript(fund.begin(), fund.end()));
                                schedule.fundScript = MineableDestination(cb.vout[1].scriptPubKey);
                            }
                            CMineableRegistry registry;
                            registry.mapSchedules[schedule.asset.strName] = schedule;
                            std::string strError;
                            BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(CTransaction(cb), nHeight, true, registry, strError), id + " " + minerType + " " + fundType + " " + strError);
                        }
                    }
                }
            }
        }
        BOOST_CHECK(nRun >= 120);
    }

    BOOST_AUTO_TEST_CASE(mineable_check_registration_test)
    {
        SelectParams(CBaseChainParams::REGTEST);
        CKey issuer;
        issuer.MakeNewKey(true);
        const CKeyID issuerId = issuer.GetPubKey().GetID();
        CCoinsView dummy;
        CCoinsViewCache view(&dummy);
        auto addCoin = [&](const std::string& hash, const std::string& name) {
            COutPoint out(uint256S(hash), 0);
            view.AddCoin(out, Coin(CTxOut(0, TransferTo(issuerId, name, OWNER_ASSET_AMOUNT)), 1, false), false);
            return out;
        };
        const COutPoint rootCoin = addCoin("01", "MYCOIN!"), subCoin = addCoin("02", "MYCOIN/SUB!"), otherCoin = addCoin("03", "OTHER!");
        const CScript burn = GetScriptForDestination(DecodeDestination(GetParams().IssueMineableAssetBurnAddress()));

        CMineableAsset asset = ExampleAsset();
        asset.strHash = DecodeAssetData("QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E");
        auto build = [&](const CMineableAsset& a, const std::vector<std::pair<COutPoint, std::string>>& tokens) {
            CMutableTransaction mtx;
            for (const auto& token : tokens) {
                mtx.vin.emplace_back(token.first);
                mtx.vout.emplace_back(0, TransferTo(issuerId, token.second, OWNER_ASSET_AMOUNT));
            }
            mtx.vout.emplace_back(a.RegistrationCost(), burn);
            mtx.vout.emplace_back(0, a.RegistrationScript());
            return mtx;
        };
        CMineableRegistry registry;
        CMineableSchedule schedule;
        std::string strError;
        auto check = [&](const CMutableTransaction& mtx) {
            strError = "";
            return CheckMineableRegistration(CTransaction(mtx), view, 0, registry, nullptr, schedule, strError);
        };

        // Root asset
        CMutableTransaction mtx = build(asset, {{rootCoin, "MYCOIN!"}});
        BOOST_CHECK_MESSAGE(check(mtx), strError);
        BOOST_CHECK(schedule.fundScript == GetScriptForDestination(issuerId));
        BOOST_CHECK(schedule.asset.strHash == asset.strHash);
        BOOST_CHECK_EQUAL(schedule.asset.ToNewAsset().nHasIPFS, 1);
        BOOST_CHECK(!check(build(asset, {{otherCoin, "OTHER!"}})));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-missing-owner-token");

        // Two payloads, a payload with a value, a malformed second payload
        mtx = build(asset, {{rootCoin, "MYCOIN!"}});
        mtx.vout.emplace_back(0, asset.RegistrationScript());
        BOOST_CHECK(!check(mtx));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-multiple-registrations");
        CMineableAsset fromTx;
        BOOST_CHECK(MineableRegistrationFromTx(CTransaction(mtx), fromTx));
        BOOST_CHECK(fromTx.strName.empty());
        mtx.vout.back().scriptPubKey = CScript() << OP_RETURN << std::vector<unsigned char>{'M', 'N', 'B', 'L'};
        BOOST_CHECK(!check(mtx));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-payload");
        mtx = build(asset, {{rootCoin, "MYCOIN!"}});
        mtx.vout.back().nValue = 1;
        BOOST_CHECK(!check(mtx));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-payload-value");

        // The burn: the mineable address only, at least the cost
        mtx = build(asset, {{rootCoin, "MYCOIN!"}});
        mtx.vout[1].nValue -= 1;
        BOOST_CHECK(!check(mtx));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-burn-amount");
        mtx.vout[1].nValue += 1;
        mtx.vout[1].scriptPubKey = GetScriptForDestination(DecodeDestination(GetParams().IssueAssetBurnAddress()));
        BOOST_CHECK(!check(mtx));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-burn-amount");

        // Sub-asset: its own owner token and the root's
        CMineableAsset sub = asset;
        sub.strName = "&MYCOIN/SUB";
        BOOST_CHECK(!check(build(sub, {{rootCoin, "MYCOIN!"}})));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-missing-owner-token");
        BOOST_CHECK(!check(build(sub, {{subCoin, "MYCOIN/SUB!"}})));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-missing-owner-token");
        mtx = build(sub, {{rootCoin, "MYCOIN!"}, {subCoin, "MYCOIN/SUB!"}});
        CKey subOwner;
        subOwner.MakeNewKey(true);
        mtx.vout[1].scriptPubKey = TransferTo(subOwner.GetPubKey().GetID(), "MYCOIN/SUB!", OWNER_ASSET_AMOUNT);
        BOOST_CHECK_MESSAGE(check(mtx), strError);
        // The fund share follows the sub-asset's token, not the root's
        BOOST_CHECK(schedule.fundScript == GetScriptForDestination(subOwner.GetPubKey().GetID()));
        BOOST_CHECK(schedule.ownerOutpoint == COutPoint(mtx.GetHash(), 1));

        // Registered already; the root and the sub are different names
        registry.mapSchedules["&MYCOIN"] = schedule;
        BOOST_CHECK(!check(build(asset, {{rootCoin, "MYCOIN!"}})));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-already-exists");
        BOOST_CHECK(check(mtx));
        const std::set<std::string> inBlock{"&MYCOIN/SUB"};
        BOOST_CHECK(!CheckMineableRegistration(CTransaction(mtx), view, 0, registry, &inBlock, schedule, strError));
        BOOST_CHECK_EQUAL(strError, "bad-mineable-already-exists");
    }

    BOOST_AUTO_TEST_CASE(mineable_drain_undo_test)
    {
        // Partial drains, undone and applied again with other claims
        SelectParams(CBaseChainParams::REGTEST);
        CKey miner, owner;
        miner.MakeNewKey(true);
        owner.MakeNewKey(true);
        const CScript minerScript = GetScriptForDestination(miner.GetPubKey().GetID());
        CMineableRegistry registry;
        CMineableSchedule s;
        s.asset = ExampleAsset();
        s.asset.nTotal = 2500 * COIN; // 25 payouts
        s.asset.nInterval = 1;
        s.fundScript = GetScriptForDestination(owner.GetPubKey().GetID());
        s.nStartHeight = 100;
        registry.mapSchedules["&MYCOIN"] = s;
        auto claimBlock = [&](int h) {
            CMutableTransaction cb;
            cb.vin.resize(1);
            cb.vout = MineableClaimOutputs(registry, minerScript, h);
            CBlock block;
            block.vtx.push_back(MakeTransactionRef(cb));
            return block;
        };
        auto claimed = [&]() { return registry.mapSchedules["&MYCOIN"].nClaimed; };
        CMineableBlockUndo undo1, undo2, undo3;
        registry.ApplyBlock(claimBlock(122), 122, uint256S("01"), undo1); // 22 matured: 10
        BOOST_CHECK_EQUAL(claimed(), 10);
        registry.ApplyBlock(claimBlock(123), 123, uint256S("02"), undo2); // 13 left: 10
        BOOST_CHECK_EQUAL(claimed(), 20);
        registry.ApplyBlock(claimBlock(124), 124, uint256S("03"), undo3); // 4
        BOOST_CHECK_EQUAL(claimed(), 24);
        BOOST_CHECK_EQUAL(claimBlock(124).vtx[0]->vout.size(), 0U);
        registry.ApplyUndo(undo3, uint256S("02"));
        BOOST_CHECK_EQUAL(claimed(), 20);
        registry.ApplyUndo(undo2, uint256S("01"));
        BOOST_CHECK_EQUAL(claimed(), 10);
        // The other branch skips 123 and 124: 15 at 125 (the end), then 10 and 5
        CMineableBlockUndo a, b;
        registry.ApplyBlock(claimBlock(125), 125, uint256S("12"), a);
        BOOST_CHECK_EQUAL(claimed(), 20);
        registry.ApplyBlock(claimBlock(126), 126, uint256S("13"), b);
        BOOST_CHECK_EQUAL(claimed(), 25);
        BOOST_CHECK(registry.mapSchedules["&MYCOIN"].IsComplete());
        BOOST_CHECK(registry.DueClaims(1000).empty());
        registry.ApplyUndo(b, uint256S("12"));
        registry.ApplyUndo(a, uint256S("01"));
        registry.ApplyUndo(undo1, uint256());
        BOOST_CHECK_EQUAL(claimed(), 0);
    }

    BOOST_AUTO_TEST_CASE(mineable_sub_fund_follow_test)
    {
        // A root and a sub-asset of it, both mineable: each fund share follows its own token
        SelectParams(CBaseChainParams::REGTEST);
        CKey a, b, c;
        a.MakeNewKey(true);
        b.MakeNewKey(true);
        c.MakeNewKey(true);
        auto reg = [&](const std::string& name, const CKey& key, const uint256& prev) {
            CMineableAsset asset = ExampleAsset();
            asset.strName = name;
            CMutableTransaction mtx;
            mtx.vin.emplace_back(COutPoint(prev, 0));
            mtx.vout.emplace_back(0, TransferTo(key.GetPubKey().GetID(), MineableFundToken(name), OWNER_ASSET_AMOUNT));
            mtx.vout.emplace_back(0, asset.RegistrationScript());
            return mtx;
        };
        const CMutableTransaction regRoot = reg("&MYCOIN", a, uint256S("01")), regSub = reg("&MYCOIN/SUB", a, uint256S("02"));
        CBlock block;
        block.vtx.push_back(MakeTransactionRef(CMutableTransaction()));
        block.vtx.push_back(MakeTransactionRef(regRoot));
        block.vtx.push_back(MakeTransactionRef(regSub));
        CMineableRegistry registry;
        CMineableBlockUndo undo;
        registry.ApplyBlock(block, 100, uint256S("64"), undo);

        CMutableTransaction move;
        move.vin.emplace_back(COutPoint(regSub.GetHash(), 0));
        move.vout.emplace_back(0, TransferTo(b.GetPubKey().GetID(), "MYCOIN/SUB!", OWNER_ASSET_AMOUNT));
        CMutableTransaction again; // moved twice in one block: the last place counts
        again.vin.emplace_back(COutPoint(move.GetHash(), 0));
        again.vout.emplace_back(0, TransferTo(c.GetPubKey().GetID(), "MYCOIN/SUB!", OWNER_ASSET_AMOUNT));
        CBlock next;
        next.vtx.push_back(MakeTransactionRef(CMutableTransaction()));
        next.vtx.push_back(MakeTransactionRef(move));
        next.vtx.push_back(MakeTransactionRef(again));
        registry.ApplyBlock(next, 101, uint256S("65"), undo);
        BOOST_CHECK(registry.mapSchedules["&MYCOIN"].fundScript == GetScriptForDestination(a.GetPubKey().GetID()));
        BOOST_CHECK(registry.mapSchedules["&MYCOIN/SUB"].fundScript == GetScriptForDestination(c.GetPubKey().GetID()));
        registry.ApplyUndo(undo, uint256S("64"));
        BOOST_CHECK(registry.mapSchedules["&MYCOIN/SUB"].fundScript == GetScriptForDestination(a.GetPubKey().GetID()));
    }

    BOOST_AUTO_TEST_CASE(mineable_registration_script_test)
    {
        CMineableAsset parsed;
        CMutableTransaction plain;
        plain.vout.emplace_back(0, CScript() << OP_RETURN << std::vector<unsigned char>{'h', 'i'});
        plain.vout.emplace_back(0, CScript() << OP_RETURN);
        plain.vout.emplace_back(0, CScript() << std::vector<unsigned char>{'M', 'N', 'B', 'L'});
        // The magic of other proposals is not ours
        plain.vout.emplace_back(0, CScript() << OP_RETURN << std::vector<unsigned char>{'R', 'V', 'N', 'M', 1, 0});
        // A push that runs past the end
        std::vector<unsigned char> bad{OP_RETURN, 10, 'M', 'N', 'B', 'L'};
        plain.vout.emplace_back(0, CScript(bad.begin(), bad.end()));
        BOOST_CHECK(!MineableRegistrationFromTx(CTransaction(plain), parsed));

        // Without a hash every registration fits the default OP_RETURN relay limit
        CMineableAsset asset = ExampleAsset();
        asset.strName = "&" + std::string(30, 'A');
        BOOST_CHECK(asset.RegistrationScript().size() <= MAX_OP_RETURN_RELAY);
        // With one, up to 102 bytes
        asset.strHash = std::string(32, 'x');
        BOOST_CHECK_EQUAL(asset.RegistrationScript().size(), 102U);

        // Round trip through the database form too
        CDataStream ss(SER_DISK, PROTOCOL_VERSION);
        ss << asset;
        ss >> parsed;
        BOOST_CHECK(parsed.RegistrationScript() == asset.RegistrationScript());
    }

    BOOST_AUTO_TEST_CASE(mineable_schedule_test)
    {
        CMineableSchedule schedule;
        schedule.asset = ExampleAsset();
        schedule.nStartHeight = 100;

        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(50), 0);
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(100), 0); // not in the registration block
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(104), 0);
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(105), 1);
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(112), 2);
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(149), 9);
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(150), 10); // 10th and last
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(1000), 10);
        BOOST_CHECK_EQUAL(schedule.LastHeight(), 150);
        BOOST_CHECK_EQUAL(schedule.NextHeight(50), 105);
        BOOST_CHECK_EQUAL(schedule.NextHeight(100), 105);
        BOOST_CHECK_EQUAL(schedule.NextHeight(104), 105);
        BOOST_CHECK_EQUAL(schedule.NextHeight(105), 110);
        BOOST_CHECK_EQUAL(schedule.NextHeight(149), 150);
        BOOST_CHECK_EQUAL(schedule.NextHeight(150), -1);

        // The longest affordable schedule ends far beyond 32-bit heights
        schedule.asset.nTotal = 21000000000 * COIN;
        schedule.asset.nPerBlock = COIN;
        schedule.asset.nFundAmount = 0;
        schedule.asset.nInterval = 10080;
        BOOST_CHECK_EQUAL(schedule.LastHeight(), 100 + 21000000000LL * 10080);
        BOOST_CHECK_EQUAL(schedule.MaturedPayouts(100 + 10080), 1);
        BOOST_CHECK_EQUAL(schedule.NextHeight(std::numeric_limits<int>::max() - 20000) % 10080, 100);
        // 10 payouts of a tenth of the largest quantity each: the largest claim is the whole asset, no overflow
        schedule.asset.nPerBlock = 2100000000 * COIN;
        schedule.asset.nInterval = 1;
        BOOST_CHECK_EQUAL(schedule.ClaimablePayouts(200) * schedule.asset.nPerBlock, MAX_MONEY);
    }

    BOOST_AUTO_TEST_CASE(mineable_claim_rule_test)
    {
        // Unclaimed payouts roll over without expiry; a claim pays min(backlog, 10)
        BOOST_CHECK_EQUAL(MINEABLE_MAX_PAYOUTS_PER_CLAIM, 10);
        CMineableSchedule s;
        s.asset = ExampleAsset();
        s.asset.nTotal = 40 * s.asset.nPerBlock; // 40 payouts, every 5 blocks
        s.nStartHeight = 100;

        // Cap boundary: backlogs of 9, 10, 11
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(104), 0);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(105), 1);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(106), 1); // any block, not only scheduled ones
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(145), 9);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(150), 10);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(155), 10);
        BOOST_CHECK_EQUAL(s.Backlog(155), 11);

        // Drain: nobody claims until long after the end, then four claims take the full quantity
        for (int i = 0; i < 4; i++) {
            BOOST_CHECK_EQUAL(s.Backlog(100000 + i), 40 - 10 * i);
            BOOST_CHECK_EQUAL(s.ClaimablePayouts(100000 + i), 10);
            BOOST_CHECK(!s.IsComplete());
            s.nClaimed += s.ClaimablePayouts(100000 + i);
            BOOST_CHECK_EQUAL(s.Minted() + s.Remaining(), s.asset.nTotal);
        }
        BOOST_CHECK(s.IsComplete());
        BOOST_CHECK_EQUAL(s.Minted(), s.asset.nTotal);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(200000), 0);

        // Drain while the schedule runs: 23 behind at 215, one payout more every 5 blocks
        s.nClaimed = 0;
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(215), 10);
        s.nClaimed += 10;
        BOOST_CHECK_EQUAL(s.Backlog(216), 13);
        s.nClaimed += s.ClaimablePayouts(216);
        BOOST_CHECK_EQUAL(s.Backlog(220), 4);
        s.nClaimed += s.ClaimablePayouts(220);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(221), 0);
        BOOST_CHECK_EQUAL(s.ClaimablePayouts(225), 1);
    }

    BOOST_AUTO_TEST_CASE(mineable_many_schedules_test)
    {
        // 60 schedules with different terms, mined to the end with some blocks claiming nothing; then all undone.
        // Every one completes, although more than 16 have a backlog most of the time.
        // (Many schedules at once, mining to completion and restart are from the test matrix of upstream PR #1292.)
        SelectParams(CBaseChainParams::REGTEST);
        CKey miner, owner;
        miner.MakeNewKey(true);
        owner.MakeNewKey(true);
        const CScript minerScript = GetScriptForDestination(miner.GetPubKey().GetID());
        CMineableRegistry registry;
        for (int i = 0; i < 60; i++) {
            CMineableSchedule s;
            s.asset = ExampleAsset();
            s.asset.strName = "&ASSET" + std::to_string(i);
            s.asset.nPerBlock = (i + 1) * COIN;
            s.asset.nTotal = s.asset.nPerBlock * (5 + i % 7);
            s.asset.nInterval = 1 + i % 13;
            s.asset.nFundAmount = i % 2 ? 0 : COIN / 2;
            s.asset.nUnits = 1;
            s.fundScript = GetScriptForDestination(owner.GetPubKey().GetID());
            s.nStartHeight = 100 + i % 5;
            std::string strError;
            BOOST_CHECK_MESSAGE(s.asset.IsValid(strError), strError);
            registry.mapSchedules[s.asset.strName] = s;
        }
        const CMineableRegistry before = registry;
        std::vector<CMineableBlockUndo> undos;
        std::map<std::string, CAmount> minted;
        for (int h = 101; h <= 300; h++) {
            CMutableTransaction cb;
            cb.vin.resize(1);
            cb.vout.emplace_back(COIN, minerScript);
            if (h > 180 && h % 4 != 0) { // nobody claims at first
                const std::vector<CTxOut> outs = MineableClaimOutputs(registry, minerScript, h);
                cb.vout.insert(cb.vout.end(), outs.begin(), outs.end());
            }
            std::string strError;
            BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(CTransaction(cb), h, true, registry, strError), strError);
            for (const CTxOut& out : cb.vout) {
                CAssetTransfer transfer;
                std::string address;
                if (TransferAssetFromScript(out.scriptPubKey, transfer, address))
                    minted[transfer.strName] += transfer.nAmount;
            }
            CBlock block;
            block.vtx.push_back(MakeTransactionRef(cb));
            undos.emplace_back();
            registry.ApplyBlock(block, h, ArithToUint256(arith_uint256(h)), undos.back());
        }
        for (const auto& item : registry.mapSchedules) {
            const CMineableSchedule& s = item.second;
            BOOST_CHECK_EQUAL(s.Minted(), minted[item.first]); // the supply is what the coinbases paid
            BOOST_CHECK_EQUAL(s.Minted(), s.asset.nTotal);
            BOOST_CHECK(s.IsComplete());
        }
        for (int h = 300; h >= 101; h--)
            registry.ApplyUndo(undos[h - 101], ArithToUint256(arith_uint256(h - 1)));
        for (const auto& item : before.mapSchedules) {
            BOOST_CHECK_EQUAL(registry.mapSchedules[item.first].nClaimed, 0);
        }
    }

    BOOST_AUTO_TEST_CASE(mineable_coinbase_test)
    {
        SelectParams(CBaseChainParams::REGTEST);

        CKey miner, fund;
        miner.MakeNewKey(true);
        fund.MakeNewKey(true);

        CMineableSchedule schedule;
        schedule.asset = ExampleAsset();
        schedule.nStartHeight = 100;
        schedule.fundScript = GetScriptForDestination(fund.GetPubKey().GetID());
        CMineableRegistry registry;
        registry.mapSchedules[schedule.asset.strName] = schedule;

        auto coinbase = [&](std::vector<CTxOut> extra) {
            CMutableTransaction mtx;
            mtx.vin.resize(1);
            mtx.vin[0].prevout.SetNull();
            mtx.vout.emplace_back(5000 * COIN, GetScriptForDestination(miner.GetPubKey().GetID()));
            for (auto& out : extra)
                mtx.vout.push_back(out);
            return CTransaction(mtx);
        };
        const CTxOut minerOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 90 * COIN));
        const CTxOut fundOut(0, TransferTo(fund.GetPubKey().GetID(), "&MYCOIN", 10 * COIN));
        std::string strError;

        // The miner's own helper produces a valid claim (a bare pay-to-pubkey miner script is converted)
        std::vector<CTxOut> claim = MineableClaimOutputs(registry, GetScriptForRawPubKey(miner.GetPubKey()), 105);
        BOOST_CHECK_EQUAL(claim.size(), 2U);
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase(claim), 105, true, registry, strError), strError);
        BOOST_CHECK(MineableClaimOutputs(registry, GetScriptForDestination(miner.GetPubKey().GetID()), 104).empty());
        // The GBT suffix appended to the miner's P2PKH script gives the same output
        CScript viaSuffix = GetScriptForDestination(miner.GetPubKey().GetID());
        CScript suffix = MineableTransferSuffix("&MYCOIN", 90 * COIN);
        viaSuffix.insert(viaSuffix.end(), suffix.begin(), suffix.end());
        BOOST_CHECK(viaSuffix == minerOut.scriptPubKey);

        // Claim when it matures
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, true, registry, strError), strError);
        // Not claiming is allowed
        BOOST_CHECK(CheckCoinbaseMineableOutputs(coinbase({}), 105, true, registry, strError));
        // Nothing matured yet, and the next block again: a backlog can be claimed in any block
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 104, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-no-backlog");
        BOOST_CHECK(CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 106, true, registry, strError));
        // Claimed already
        registry.mapSchedules["&MYCOIN"].nClaimed = 1;
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 106, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-no-backlog");
        registry.mapSchedules["&MYCOIN"].nClaimed = 0;
        // Exactly min(backlog, 10) payouts, the fund share in proportion. Backlog 2 at 112
        const CTxOut miner2(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 180 * COIN));
        const CTxOut fund2(0, TransferTo(fund.GetPubKey().GetID(), "&MYCOIN", 20 * COIN));
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({miner2, fund2}), 112, true, registry, strError), strError);
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 112, true, registry, strError)); // less
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({miner2, fund2}), 109, true, registry, strError));     // more
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({miner2, fundOut}), 112, true, registry, strError));   // fund part short
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, minerOut, fund2}), 112, true, registry, strError)); // split
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut, minerOut, fundOut}), 112, true, registry, strError)); // two claims
        // The cap: 10 payouts whether the backlog is 10 or 11
        CMineableRegistry longer = registry;
        longer.mapSchedules["&MYCOIN"].asset.nTotal = 4000 * COIN;
        const CTxOut miner10(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 900 * COIN));
        const CTxOut fund10(0, TransferTo(fund.GetPubKey().GetID(), "&MYCOIN", 100 * COIN));
        const CTxOut miner11(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 990 * COIN));
        const CTxOut fund11(0, TransferTo(fund.GetPubKey().GetID(), "&MYCOIN", 110 * COIN));
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({miner10, fund10}), 149, true, longer, strError));
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({miner10, fund10}), 150, true, longer, strError), strError);
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({miner10, fund10}), 155, true, longer, strError), strError);
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({miner11, fund11}), 155, true, longer, strError));
        // Complete: nothing more, ever
        registry.mapSchedules["&MYCOIN"].nClaimed = 10;
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 155, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-no-backlog");
        registry.mapSchedules["&MYCOIN"].nClaimed = 0;
        // Fund part missing, or paid elsewhere
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut}), 105, true, registry, strError));
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 10 * COIN))}), 105, true, registry, strError));
        // Too much for the miner
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 91 * COIN)), fundOut}), 105, true, registry, strError));
        // Claimed twice
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut, minerOut}), 105, true, registry, strError));
        // Before activation, none at all
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, false, registry, strError));
        BOOST_CHECK_EQUAL(strError, "assets-v2-not-active");
        // Other assets stay out of the coinbase
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "MYCOIN", COIN))}), 105, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-asset-not-mineable");
        // Miner and fund outputs on P2SH, in any combination; another script or another encoding is refused
        const CScript script1 = GetScriptForDestination(CScriptID(CScript() << OP_1)), script2 = GetScriptForDestination(CScriptID(CScript() << OP_2));
        const CTxOut minerP2SH(0, MineableOutput(script1, "&MYCOIN", 90 * COIN)), fundP2SH(0, MineableOutput(script2, "&MYCOIN", 10 * COIN));
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({minerP2SH, fundOut}), 105, true, registry, strError), strError);
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerP2SH, fundP2SH}), 105, true, registry, strError)); // not the holder
        CMineableRegistry heldByScript = registry;
        heldByScript.mapSchedules["&MYCOIN"].fundScript = script2;
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({minerP2SH, fundP2SH}), 105, true, heldByScript, strError), strError);
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({minerOut, fundP2SH}), 105, true, heldByScript, strError), strError);
        CTxOut trailing = minerOut;
        trailing.scriptPubKey << OP_DROP;
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({trailing, fundOut}), 105, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-destination");
        // Unknown mineable asset
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&OTHER", 90 * COIN))}), 105, true, registry, strError));
        // The fund share goes where the owner token is: after it moves, the old address is refused
        CKey buyer;
        buyer.MakeNewKey(true);
        registry.mapSchedules["&MYCOIN"].fundScript = GetScriptForDestination(buyer.GetPubKey().GetID());
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, true, registry, strError));
        BOOST_CHECK(CheckCoinbaseMineableOutputs(coinbase({minerOut, CTxOut(0, TransferTo(buyer.GetPubKey().GetID(), "&MYCOIN", 10 * COIN))}), 105, true, registry, strError));
    }

    BOOST_AUTO_TEST_CASE(mineable_destination_test)
    {
        CKey key;
        key.MakeNewKey(true);
        const CKeyID id = key.GetPubKey().GetID();
        const CScript p2pkh = GetScriptForDestination(id);
        BOOST_CHECK(MineableDestination(p2pkh) == p2pkh);
        BOOST_CHECK(MineableDestination(TransferTo(id, "&MYCOIN", COIN)) == p2pkh);
        BOOST_CHECK(MineableDestination(CScript()).empty());
        const CScript p2sh = GetScriptForDestination(CScriptID(p2pkh));
        BOOST_CHECK(MineableDestination(p2sh) == p2sh);
        BOOST_CHECK(MineableDestination(MineableOutput(p2sh, "&MYCOIN", COIN)) == p2sh);
        const std::vector<unsigned char> bytes = ParseHex("76a91411111111111111111111111111111111111111118777");
        const CScript p2ah(bytes.begin(), bytes.end());
        BOOST_CHECK(MineableDestination(p2ah) == p2ah);
        BOOST_CHECK(MineableDestination(MineableOutput(p2ah, "&MYCOIN", COIN)) == p2ah);
        BOOST_CHECK(MineableDestination(CScript(p2ah) << OP_NOP).empty());
        BOOST_CHECK(MineableDestination(GetScriptForRawPubKey(key.GetPubKey())).empty());
        BOOST_CHECK(MineableDestination(CScript(p2pkh) << OP_DROP).empty());
        // The assembler claims nothing for a script that can't carry assets
        CMineableRegistry registry;
        registry.mapSchedules["&MYCOIN"].asset = ExampleAsset();
        BOOST_CHECK_EQUAL(MineableClaimOutputs(registry, p2pkh, 5).size(), 2U);
        const std::vector<CTxOut> outs = MineableClaimOutputs(registry, p2sh, 5);
        BOOST_CHECK_EQUAL(outs.size(), 2U);
        BOOST_CHECK(outs[0].scriptPubKey == MineableOutput(p2sh, "&MYCOIN", 90 * COIN));
        BOOST_CHECK(MineableClaimOutputs(registry, p2ah, 5)[0].scriptPubKey == MineableOutput(p2ah, "&MYCOIN", 90 * COIN));
        BOOST_CHECK(MineableClaimOutputs(registry, CScript() << OP_TRUE, 5).empty());
    }

    BOOST_AUTO_TEST_CASE(mineable_claim_cap_test)
    {
        SelectParams(CBaseChainParams::REGTEST);
        CKey miner;
        miner.MakeNewKey(true);
        const CScript minerScript = GetScriptForDestination(miner.GetPubKey().GetID());

        // 20 schedules, all with one payout at height 101, no fund share
        CMineableRegistry registry;
        const std::vector<std::string> names = {"AAAAA", "BBBBB", "CCCCC", "DDDDD", "EEEEE", "FFFFF", "GGGGG", "HHHHH", "IIIII", "JJJJJ",
                                                "KKKKK", "LLLLL", "MMMMM", "NNNNN", "OOOOO", "PPPPP", "QQQQQ", "RRRRR", "SSSSS", "TTTTT"};
        for (const std::string& root : names) {
            CMineableSchedule schedule;
            schedule.asset = ExampleAsset();
            schedule.asset.strName = "&" + root;
            schedule.asset.nInterval = 1;
            schedule.asset.nFundAmount = 0;
            schedule.nStartHeight = 100;
            registry.mapSchedules[schedule.asset.strName] = schedule;
        }
        BOOST_CHECK_EQUAL(registry.DueClaims(101).size(), 20U);

        // The miner claims the cap, starting at a height-dependent point
        std::vector<CTxOut> outs = MineableClaimOutputs(registry, minerScript, 101);
        BOOST_CHECK_EQUAL(outs.size(), (size_t)MINEABLE_MAX_CLAIMS_PER_BLOCK);
        CMutableTransaction cb;
        cb.vin.resize(1);
        cb.vout.emplace_back(5000 * COIN, minerScript);
        cb.vout.insert(cb.vout.end(), outs.begin(), outs.end());
        std::string strError;
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(CTransaction(cb), 101, true, registry, strError), strError);
        BOOST_CHECK(MineableClaimOutputs(registry, minerScript, 102) != outs);

        // Room is reserved for the 16 largest claims, whichever a pool picks
        size_t nBytes = 0, nReserved;
        unsigned int nSigOps;
        for (const CTxOut& out : outs)
            nBytes += ::GetSerializeSize(out, SER_NETWORK, PROTOCOL_VERSION);
        MineableClaimReserve(registry, 101, nReserved, nSigOps);
        BOOST_CHECK_EQUAL(nReserved, nBytes);
        BOOST_CHECK(nSigOps >= 16 && nSigOps <= 32);
        MineableClaimReserve(registry, 100, nReserved, nSigOps);
        BOOST_CHECK_EQUAL(nReserved, 0U);
        BOOST_CHECK_EQUAL(nSigOps, 0U);

        // 17 claims are refused
        cb.vout.emplace_back(0, TransferTo(miner.GetPubKey().GetID(), "&TTTTT", 100 * COIN));
        if (outs.end() != std::find(outs.begin(), outs.end(), cb.vout.back()))
            cb.vout.back() = CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&AAAAA", 100 * COIN));
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(CTransaction(cb), 101, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-too-many-claims");
    }

    BOOST_AUTO_TEST_CASE(mineable_registry_apply_test)
    {
        SelectParams(CBaseChainParams::REGTEST);
        CKey miner, issuer, buyer;
        miner.MakeNewKey(true);
        issuer.MakeNewKey(true);
        buyer.MakeNewKey(true);
        const CAmount OWNER = OWNER_ASSET_AMOUNT;

        CMineableRegistry registry;
        CMineableBlockUndo undo;

        // Block 100: the registration (owner token to the issuer)
        CMutableTransaction reg;
        reg.vin.emplace_back(COutPoint(uint256S("01"), 0));
        reg.vout.emplace_back(0, TransferTo(issuer.GetPubKey().GetID(), "MYCOIN!", OWNER));
        reg.vout.emplace_back(0, ExampleAsset().RegistrationScript());
        CBlock b100;
        b100.vtx.push_back(MakeTransactionRef(CMutableTransaction()));
        b100.vtx.push_back(MakeTransactionRef(reg));
        registry.ApplyBlock(b100, 100, uint256S("64"), undo);
        CMineableSchedule s;
        BOOST_CHECK(registry.Get("&MYCOIN", s));
        BOOST_CHECK(s.fundScript == GetScriptForDestination(issuer.GetPubKey().GetID()));
        BOOST_CHECK(s.ownerOutpoint == COutPoint(reg.GetHash(), 0));
        BOOST_CHECK_EQUAL(s.nStartHeight, 100);
        BOOST_CHECK_EQUAL(undo.vEntries.size(), 1U);
        BOOST_CHECK(!undo.vEntries[0].fExisted);

        // Block 105: a claim, and the owner token sold to the buyer
        std::vector<CTxOut> claim = MineableClaimOutputs(registry, GetScriptForDestination(miner.GetPubKey().GetID()), 105);
        CMutableTransaction cb;
        cb.vin.resize(1);
        cb.vout = claim;
        CMutableTransaction sale;
        sale.vin.emplace_back(COutPoint(reg.GetHash(), 0));
        sale.vout.emplace_back(0, TransferTo(buyer.GetPubKey().GetID(), "MYCOIN!", OWNER));
        CBlock b105;
        b105.vtx.push_back(MakeTransactionRef(cb));
        b105.vtx.push_back(MakeTransactionRef(sale));
        const CMineableRegistry before = registry;
        registry.ApplyBlock(b105, 105, uint256S("69"), undo);
        BOOST_CHECK(registry.Get("&MYCOIN", s));
        BOOST_CHECK_EQUAL(s.Minted(), 100 * COIN);
        BOOST_CHECK_EQUAL(s.nClaimed, 1);
        BOOST_CHECK(s.fundScript == GetScriptForDestination(buyer.GetPubKey().GetID()));
        BOOST_CHECK(s.ownerOutpoint == COutPoint(sale.GetHash(), 0));
        BOOST_CHECK_EQUAL(s.Backlog(105), 0);
        BOOST_CHECK_EQUAL(s.Backlog(110), 1);
        BOOST_CHECK_EQUAL(s.Remaining(), 900 * COIN);
        BOOST_CHECK(registry.hashBestBlock == uint256S("69"));
        // The next claim pays the buyer
        std::vector<CTxOut> next = MineableClaimOutputs(registry, GetScriptForDestination(miner.GetPubKey().GetID()), 110);
        BOOST_CHECK_EQUAL(next.size(), 2U);
        BOOST_CHECK(next[1].scriptPubKey == TransferTo(buyer.GetPubKey().GetID(), "&MYCOIN", 10 * COIN));

        // Undo restores the state before block 105, then before block 100
        registry.ApplyUndo(undo, uint256S("64"));
        BOOST_CHECK(registry.Get("&MYCOIN", s));
        BOOST_CHECK_EQUAL(s.nClaimed, 0);
        BOOST_CHECK(s.fundScript == GetScriptForDestination(issuer.GetPubKey().GetID()));
        BOOST_CHECK(registry.hashBestBlock == uint256S("64"));
        CMineableBlockUndo undo100;
        CMineableRegistry fresh;
        fresh.ApplyBlock(b100, 100, uint256S("64"), undo100);
        fresh.ApplyUndo(undo100, uint256());
        BOOST_CHECK(fresh.mapSchedules.empty());
    }

    BOOST_AUTO_TEST_CASE(mineable_owner_without_destination_test)
    {
        // A block can move the owner token to a script that is no destination for payouts: the fund share stays at the
        // token's last destination, the token is still tracked, and the share follows it when it moves to one again
        SelectParams(CBaseChainParams::REGTEST);
        CKey issuer, buyer;
        issuer.MakeNewKey(true);
        buyer.MakeNewKey(true);
        const CScript issuerScript = GetScriptForDestination(issuer.GetPubKey().GetID());
        const CScript buyerScript = GetScriptForDestination(buyer.GetPubKey().GetID());
        const CScript p2sh = GetScriptForDestination(CScriptID(issuerScript));
        CScript odd = CScript() << OP_TRUE;
        while (odd.size() < 25)
            odd << OP_NOP;
        CScript p2shAndTwo = p2sh; // an asset at byte 25 after it is no P2SH destination
        p2shAndTwo << OP_NOP << OP_NOP;
        CScript nulldata = CScript() << OP_RETURN;
        while (nulldata.size() < 25)
            nulldata << OP_NOP;

        auto block = [](const std::vector<CMutableTransaction>& txs) {
            CBlock b;
            b.vtx.push_back(MakeTransactionRef(CMutableTransaction()));
            for (const CMutableTransaction& tx : txs)
                b.vtx.push_back(MakeTransactionRef(tx));
            return b;
        };
        auto move = [](const COutPoint& from, const CScript& to) {
            CMutableTransaction tx;
            tx.vin.emplace_back(from);
            tx.vout.emplace_back(0, MineableOutput(to, "MYCOIN!", OWNER_ASSET_AMOUNT));
            return tx;
        };

        for (const CScript& base : {odd, p2shAndTwo, nulldata}) {
            const CScript script = MineableOutput(base, "MYCOIN!", OWNER_ASSET_AMOUNT);
            BOOST_CHECK(script.IsTransferAsset());
            BOOST_CHECK(MineableDestination(script).empty());

            CMineableRegistry registry;
            CMineableBlockUndo undo100, undo101, undo102, undo103;
            CMutableTransaction reg = move(COutPoint(uint256S("01"), 0), issuerScript);
            reg.vout.emplace_back(0, ExampleAsset().RegistrationScript());
            registry.ApplyBlock(block({reg}), 100, uint256S("64"), undo100);
            const CMineableRegistry at100 = registry;

            // Away
            const CMutableTransaction away = move(COutPoint(reg.GetHash(), 0), base);
            registry.ApplyBlock(block({away}), 101, uint256S("65"), undo101);
            CMineableSchedule s;
            BOOST_CHECK(registry.Get("&MYCOIN", s));
            BOOST_CHECK(s.fundScript == issuerScript);
            BOOST_CHECK(s.ownerOutpoint == COutPoint(away.GetHash(), 0));
            // A claim still pays the last destination
            std::vector<CTxOut> claim = MineableClaimOutputs(registry, buyerScript, 105);
            BOOST_CHECK_EQUAL(claim.size(), 2U);
            BOOST_CHECK(claim[1].scriptPubKey == MineableOutput(issuerScript, "&MYCOIN", 10 * COIN));

            // Between two such scripts, and back to a destination, in one block
            const CMutableTransaction again = move(COutPoint(away.GetHash(), 0), odd);
            const CMutableTransaction back = move(COutPoint(again.GetHash(), 0), buyerScript);
            const CMineableRegistry at101 = registry;
            registry.ApplyBlock(block({again, back}), 102, uint256S("66"), undo102);
            BOOST_CHECK(registry.Get("&MYCOIN", s));
            BOOST_CHECK(s.fundScript == buyerScript);
            BOOST_CHECK(s.ownerOutpoint == COutPoint(back.GetHash(), 0));
            // To P2SH afterwards, as any move
            const CMutableTransaction onward = move(COutPoint(back.GetHash(), 0), p2sh);
            const CMineableRegistry at102 = registry;
            registry.ApplyBlock(block({onward}), 103, uint256S("67"), undo103);
            BOOST_CHECK(registry.Get("&MYCOIN", s));
            BOOST_CHECK(s.fundScript == p2sh);

            // Undone block by block
            auto same = [](const CMineableRegistry& a, const CMineableRegistry& b) {
                CMineableSchedule x, y;
                return a.hashBestBlock == b.hashBestBlock && a.Get("&MYCOIN", x) && b.Get("&MYCOIN", y) &&
                       x.fundScript == y.fundScript && x.ownerOutpoint == y.ownerOutpoint;
            };
            registry.ApplyUndo(undo103, uint256S("66"));
            BOOST_CHECK(same(registry, at102));
            registry.ApplyUndo(undo102, uint256S("65"));
            BOOST_CHECK(same(registry, at101));
            registry.ApplyUndo(undo101, uint256S("64"));
            BOOST_CHECK(same(registry, at100));
            registry.ApplyUndo(undo100, uint256());
            BOOST_CHECK(registry.mapSchedules.empty());
        }
    }

BOOST_AUTO_TEST_SUITE_END()
