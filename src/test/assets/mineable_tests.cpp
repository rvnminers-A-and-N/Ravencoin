// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// PROTOTYPE: mineable assets (docs/proposals/mineable-assets.md)

#include <assets/assets.h>
#include <assets/mineable.h>

#include <test/test_raven.h>

#include <boost/test/unit_test.hpp>

#include <base58.h>
#include <primitives/transaction.h>
#include <script/standard.h>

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
        BOOST_CHECK(!IsAssetNameValid("&MYCOIN!", type) || type != AssetType::MINEABLE);

        // A plain issue of an "&" name is refused
        std::string strError;
        BOOST_CHECK(!CheckNewAsset(CNewAsset("&MYCOIN", 1000 * COIN), strError));
    }

    BOOST_AUTO_TEST_CASE(mineable_params_test)
    {
        std::string strError;
        CMineableAsset asset = ExampleAsset();
        BOOST_CHECK_MESSAGE(asset.IsValid(strError), strError);
        BOOST_CHECK_EQUAL(asset.IssuanceBlocks(), 10);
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
    }

    BOOST_AUTO_TEST_CASE(mineable_registration_script_test)
    {
        CMineableAsset asset = ExampleAsset();
        CMutableTransaction mtx;
        mtx.vout.emplace_back(0, asset.RegistrationScript());
        CMineableAsset parsed;
        BOOST_CHECK(MineableRegistrationFromTx(CTransaction(mtx), parsed));
        BOOST_CHECK_EQUAL(parsed.strName, asset.strName);
        BOOST_CHECK_EQUAL(parsed.nTotal, asset.nTotal);
        BOOST_CHECK_EQUAL(parsed.nPerBlock, asset.nPerBlock);
        BOOST_CHECK_EQUAL(parsed.nInterval, asset.nInterval);
        BOOST_CHECK_EQUAL(parsed.nFundAmount, asset.nFundAmount);
        // Fits the default OP_RETURN relay limit
        BOOST_CHECK(asset.RegistrationScript().size() <= 83);

        CMutableTransaction plain;
        plain.vout.emplace_back(0, CScript() << OP_RETURN << std::vector<unsigned char>{'h', 'i'});
        BOOST_CHECK(!MineableRegistrationFromTx(CTransaction(plain), parsed));
    }

    BOOST_AUTO_TEST_CASE(mineable_schedule_test)
    {
        CMineableSchedule schedule;
        schedule.asset = ExampleAsset();
        schedule.nStartHeight = 100;

        BOOST_CHECK(!schedule.IsDue(100));  // not in the registration block
        BOOST_CHECK(!schedule.IsDue(104));
        BOOST_CHECK(schedule.IsDue(105));
        BOOST_CHECK(schedule.IsDue(150));   // 10th and last
        BOOST_CHECK(!schedule.IsDue(155));
        BOOST_CHECK_EQUAL(schedule.LastHeight(), 150);
        BOOST_CHECK_EQUAL(schedule.MaxMinedAt(104), 0);
        BOOST_CHECK_EQUAL(schedule.MaxMinedAt(112), 200 * COIN);
        BOOST_CHECK_EQUAL(schedule.MaxMinedAt(1000), 1000 * COIN);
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
        mineableRegistry.mapSchedules.clear();
        mineableRegistry.mapSchedules[schedule.asset.strName] = schedule;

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

        // The miner's own helper produces a valid claim
        CMutableTransaction built;
        built.vin.resize(1);
        built.vout.emplace_back(5000 * COIN, GetScriptForRawPubKey(miner.GetPubKey()));
        AppendMineableOutputs(built, built.vout[0].scriptPubKey, 105);
        BOOST_CHECK_EQUAL(built.vout.size(), 3U);
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(CTransaction(built), 105, true, strError), strError);
        CMutableTransaction notDue;
        notDue.vin.resize(1);
        notDue.vout.emplace_back(5000 * COIN, GetScriptForDestination(miner.GetPubKey().GetID()));
        AppendMineableOutputs(notDue, notDue.vout[0].scriptPubKey, 106);
        BOOST_CHECK_EQUAL(notDue.vout.size(), 1U);

        // Claim in a due block
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, true, strError), strError);
        // Skipping a due issuance is allowed
        BOOST_CHECK(CheckCoinbaseMineableOutputs(coinbase({}), 105, true, strError));
        // Not due
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 106, true, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-not-due");
        // After the last issuance
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 155, true, strError));
        // Fund part missing, or paid elsewhere
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut}), 105, true, strError));
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 10 * COIN))}), 105, true, strError));
        // Too much for the miner
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 91 * COIN)), fundOut}), 105, true, strError));
        // Claimed twice
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut, minerOut}), 105, true, strError));
        // Before activation, none at all
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, false, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-not-active");
        // Other assets stay out of the coinbase
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "MYCOIN", COIN))}), 105, true, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-asset-not-mineable");
        // Unknown mineable asset
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&OTHER", 90 * COIN))}), 105, true, strError));

        mineableRegistry.mapSchedules.clear();
    }

BOOST_AUTO_TEST_SUITE_END()
