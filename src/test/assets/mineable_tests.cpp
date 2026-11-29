// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Mineable assets (assets_v2, docs/proposals/mineable-assets.md)

#include <assets/assets.h>
#include <assets/mineable.h>

#include <test/test_raven.h>

#include <boost/test/unit_test.hpp>

#include <base58.h>
#include <primitives/block.h>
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
        BOOST_CHECK(MineableClaimOutputs(registry, GetScriptForDestination(miner.GetPubKey().GetID()), 106).empty());
        // The GBT suffix appended to the miner's P2PKH script gives the same output
        CScript viaSuffix = GetScriptForDestination(miner.GetPubKey().GetID());
        CScript suffix = MineableTransferSuffix("&MYCOIN", 90 * COIN);
        viaSuffix.insert(viaSuffix.end(), suffix.begin(), suffix.end());
        BOOST_CHECK(viaSuffix == minerOut.scriptPubKey);

        // Claim in a due block
        BOOST_CHECK_MESSAGE(CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, true, registry, strError), strError);
        // Skipping a due issuance is allowed
        BOOST_CHECK(CheckCoinbaseMineableOutputs(coinbase({}), 105, true, registry, strError));
        // Not due
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 106, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-not-due");
        // After the last issuance
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 155, true, registry, strError));
        // Fund part missing, or paid elsewhere
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut}), 105, true, registry, strError));
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 10 * COIN))}), 105, true, registry, strError));
        // Too much for the miner
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&MYCOIN", 91 * COIN)), fundOut}), 105, true, registry, strError));
        // Claimed twice
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut, minerOut}), 105, true, registry, strError));
        // Before activation, none at all
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, false, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-mineable-not-active");
        // Other assets stay out of the coinbase
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "MYCOIN", COIN))}), 105, true, registry, strError));
        BOOST_CHECK_EQUAL(strError, "bad-cb-asset-not-mineable");
        // Unknown mineable asset
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({CTxOut(0, TransferTo(miner.GetPubKey().GetID(), "&OTHER", 90 * COIN))}), 105, true, registry, strError));
        // The fund share goes where the owner token is: after it moves, the old address is refused
        CKey buyer;
        buyer.MakeNewKey(true);
        registry.mapSchedules["&MYCOIN"].fundScript = GetScriptForDestination(buyer.GetPubKey().GetID());
        BOOST_CHECK(!CheckCoinbaseMineableOutputs(coinbase({minerOut, fundOut}), 105, true, registry, strError));
        BOOST_CHECK(CheckCoinbaseMineableOutputs(coinbase({minerOut, CTxOut(0, TransferTo(buyer.GetPubKey().GetID(), "&MYCOIN", 10 * COIN))}), 105, true, registry, strError));
    }

    BOOST_AUTO_TEST_CASE(mineable_claim_cap_test)
    {
        SelectParams(CBaseChainParams::REGTEST);
        CKey miner;
        miner.MakeNewKey(true);
        const CScript minerScript = GetScriptForDestination(miner.GetPubKey().GetID());

        // 20 schedules, all due at height 101, no fund share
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
        BOOST_CHECK_EQUAL(s.nMinted, 100 * COIN);
        BOOST_CHECK_EQUAL(s.nClaimedBlocks, 1);
        BOOST_CHECK(s.fundScript == GetScriptForDestination(buyer.GetPubKey().GetID()));
        BOOST_CHECK(s.ownerOutpoint == COutPoint(sale.GetHash(), 0));
        BOOST_CHECK_EQUAL(s.SkippedAt(105), 0);
        BOOST_CHECK_EQUAL(s.SkippedAt(110), 100 * COIN); // 110 not claimed (yet)
        BOOST_CHECK_EQUAL(s.RemainingAt(105), 900 * COIN);
        BOOST_CHECK(registry.hashBestBlock == uint256S("69"));
        // The next claim pays the buyer
        std::vector<CTxOut> next = MineableClaimOutputs(registry, GetScriptForDestination(miner.GetPubKey().GetID()), 110);
        BOOST_CHECK_EQUAL(next.size(), 2U);
        BOOST_CHECK(next[1].scriptPubKey == TransferTo(buyer.GetPubKey().GetID(), "&MYCOIN", 10 * COIN));

        // Undo restores the state before block 105, then before block 100
        registry.ApplyUndo(undo, uint256S("64"));
        BOOST_CHECK(registry.Get("&MYCOIN", s));
        BOOST_CHECK_EQUAL(s.nMinted, 0);
        BOOST_CHECK(s.fundScript == GetScriptForDestination(issuer.GetPubKey().GetID()));
        BOOST_CHECK(registry.hashBestBlock == uint256S("64"));
        CMineableBlockUndo undo100;
        CMineableRegistry fresh;
        fresh.ApplyBlock(b100, 100, uint256S("64"), undo100);
        fresh.ApplyUndo(undo100, uint256());
        BOOST_CHECK(fresh.mapSchedules.empty());
    }

BOOST_AUTO_TEST_SUITE_END()
