// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Assets on P2SH outputs (DEPLOYMENT_P2SH_ASSETS, docs/proposals/assets-on-p2sh.md).
// The first two cases come from the upstream P2SH assets work (PR #873); the rest cover the
// classification rules, the interpreter, sigop counting, policy and the activation gate.

#include <assets/assets.h>

#include <test/test_raven.h>

#include <boost/test/unit_test.hpp>

#include <amount.h>
#include <base58.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <crypto/sha256.h>
#include <hash.h>
#include <policy/policy.h>
#include <script/interpreter.h>
#include <script/script_error.h>
#include <script/standard.h>
#include <utilstrencodings.h>
#include <validation.h>

namespace {

CScript P2SHAssetScript(const CScript& redeemScript, const std::string& name, CAmount amount)
{
    CScript script = GetScriptForDestination(CScriptID(redeemScript));
    CAssetTransfer transfer(name, amount);
    transfer.ConstructTransaction(script);
    return script;
}

CScript P2PKHAssetScript(const CKeyID& keyID, const std::string& name, CAmount amount)
{
    CScript script = GetScriptForDestination(keyID);
    CAssetTransfer transfer(name, amount);
    transfer.ConstructTransaction(script);
    return script;
}

// A transfer whose 25 byte prefix is not P2PKH: consensus-valid since assets activated
CScript OddPrefixAssetScript(const std::string& name, CAmount amount)
{
    CScript script = GetScriptForDestination(CKeyID(uint160(ParseHex("0102030405060708090a0b0c0d0e0f1011121314"))));
    script[0] = OP_NOP;   // was OP_DUP
    script[24] = OP_NOP;  // was OP_CHECKSIG
    CAssetTransfer transfer(name, amount);
    transfer.ConstructTransaction(script);
    return script;
}

std::vector<unsigned char> Sha256(const std::vector<unsigned char>& data)
{
    std::vector<unsigned char> out(CSHA256::OUTPUT_SIZE);
    CSHA256().Write(data.data(), data.size()).Finalize(out.data());
    return out;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(asset_p2sh_tests, BasicTestingSetup)

    BOOST_AUTO_TEST_CASE(asset_is_p2sh_test)
    {
        BOOST_TEST_MESSAGE("Running asset_is_p2sh_test");

        SelectParams(CBaseChainParams::MAIN);

        // Starting with mainnet addresses
        // RRxxGQw8PWuGCDDcbF5x5euwiqn15zJUgD
        // RQ5mGdscLeKpEbg1H4AgcW7Ke8M7R9CCP8
        // RJmpQfoDzgMv9p8utZwE5LC2diu8Eus3QP
        // createmultisig 2 "[\"RRxxGQw8PWuGCDDcbF5x5euwiqn15zJUgD\",\"RQ5mGdscLeKpEbg1H4AgcW7Ke8M7R9CCP8\",\"RJmpQfoDzgMv9p8utZwE5LC2diu8Eus3QP\"]"
        // address = r9THA4gUtPzmZ9WGcRoba4pDZ2oGLFtHKn
        // redeemScript = 522103ed288afb520cc40f885c8957638e13a2fd2c94ddd1f59ab7b9594de2b9dfcd9c21022d5fcf6afa30023b394526e11f4e45b43c4f36a429270170cc25d7bf12916eb32103ce679ae00fc1541cc4e6be5bd8fbe116fca24885284daacc3338fd36f87996c853ae

        // Create a transfer asset script to a P2SH address
        CAssetTransfer asset("P2SHTEST", 1000);
        CScript scriptPubKey = GetScriptForDestination(DecodeDestination("r9THA4gUtPzmZ9WGcRoba4pDZ2oGLFtHKn"));
        asset.ConstructTransaction(scriptPubKey);

        BOOST_CHECK_MESSAGE(scriptPubKey.IsP2SHAssetScript(), "IsP2SHAssetScript failed to find P2SH asset");

        // The address the asset database and address index credit is the P2SH address
        CTxDestination dest;
        BOOST_CHECK(ExtractDestination(scriptPubKey, dest));
        BOOST_CHECK_EQUAL(EncodeDestination(dest), "r9THA4gUtPzmZ9WGcRoba4pDZ2oGLFtHKn");
    }

    BOOST_AUTO_TEST_CASE(asset_is_not_p2sh_test)
    {
        BOOST_TEST_MESSAGE("Running asset_is_not_p2sh_test");

        SelectParams(CBaseChainParams::MAIN);

        // Create a transfer asset script to a non P2SH address
        CAssetTransfer asset("NOTP2SHTEST", 1000);
        CScript scriptPubKey = GetScriptForDestination(DecodeDestination("RRxxGQw8PWuGCDDcbF5x5euwiqn15zJUgD"));
        asset.ConstructTransaction(scriptPubKey);

        BOOST_CHECK_MESSAGE(!scriptPubKey.IsP2SHAssetScript(), "IsP2SHAssetScript should have failed to find a P2SH asset");
    }

    BOOST_AUTO_TEST_CASE(asset_script_classification_test)
    {
        SelectParams(CBaseChainParams::MAIN);

        CScript redeem = CScript() << OP_1;
        CKey key;
        key.MakeNewKey(true);

        int nType = -1, nScriptType = -1, nStart = 0;
        bool fOwner = false;

        // P2SH form: "rvnt" starts at byte 25 (23 + OP_RVN_ASSET + push length), data at byte 29
        CScript p2sh = P2SHAssetScript(redeem, "P2SHTEST", 5 * COIN);
        BOOST_CHECK(p2sh.IsAssetScript(nType, nScriptType, fOwner, nStart));
        BOOST_CHECK_EQUAL(nType, (int)TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_SCRIPTHASH);
        BOOST_CHECK_EQUAL(nStart, 29);
        BOOST_CHECK(p2sh.IsTransferAsset());

        // P2PKH form: unchanged, data at byte 31
        CScript p2pkh = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", 5 * COIN);
        BOOST_CHECK(p2pkh.IsAssetScript(nType, nScriptType, fOwner, nStart));
        BOOST_CHECK_EQUAL(nType, (int)TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_PUBKEYHASH);
        BOOST_CHECK_EQUAL(nStart, 31);
        BOOST_CHECK(!p2pkh.IsP2SHAssetScript());

        // Any other 25 bytes: still an asset for consensus, script type nonstandard
        CScript odd = OddPrefixAssetScript("P2SHTEST", 5 * COIN);
        BOOST_CHECK(odd.IsAssetScript(nType, nScriptType, fOwner, nStart));
        BOOST_CHECK_EQUAL(nType, (int)TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_NONSTANDARD);
        BOOST_CHECK_EQUAL(nStart, 31);
        BOOST_CHECK(!odd.IsP2SHAssetScript());

        // A P2SH prefix followed by two bytes and a legacy transfer at byte 25 keeps its old meaning:
        // it is a legacy asset script (nonstandard prefix), not a P2SH asset, so its spending rules
        // do not change
        CScript p2shThenLegacy = GetScriptForDestination(CScriptID(redeem));
        p2shThenLegacy << OP_NOP << OP_NOP;
        BOOST_CHECK_EQUAL(p2shThenLegacy.size(), 25U);
        CAssetTransfer("P2SHTEST", COIN).ConstructTransaction(p2shThenLegacy);
        BOOST_CHECK(p2shThenLegacy.IsAssetScript(nType, nScriptType, fOwner, nStart));
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_NONSTANDARD);
        BOOST_CHECK(!p2shThenLegacy.IsP2SHAssetScript());

        // Ownership scripts are recognised on P2SH too
        CScript owner = GetScriptForDestination(CScriptID(redeem));
        CNewAsset("P2SHTEST", OWNER_ASSET_AMOUNT).ConstructOwnerTransaction(owner);
        BOOST_CHECK(owner.IsAssetScript(nType, nScriptType, fOwner, nStart));
        BOOST_CHECK(fOwner);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_SCRIPTHASH);

        // Wrong marker: not an asset, which makes the output invalid (OP_RVN_ASSET in the wrong place)
        CScript broken = p2sh;
        broken[26] = 'x';
        BOOST_CHECK(!broken.IsAssetScript());
        BOOST_CHECK(!broken.IsP2SHAssetScript());
    }

    BOOST_AUTO_TEST_CASE(asset_p2sh_solver_policy_test)
    {
        SelectParams(CBaseChainParams::MAIN);

        CScript redeem = CScript() << OP_1;
        CKey key;
        key.MakeNewKey(true);

        txnouttype type, scriptType;
        std::vector<std::vector<unsigned char>> solutions;

        CScript p2sh = P2SHAssetScript(redeem, "P2SHTEST", COIN);
        BOOST_CHECK(Solver(p2sh, type, scriptType, solutions));
        BOOST_CHECK_EQUAL(type, TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(scriptType, TX_SCRIPTHASH);
        BOOST_CHECK(solutions[0] == ToByteVector(CScriptID(redeem)));
        BOOST_CHECK(IsStandard(p2sh, type, scriptType));

        CScript p2pkh = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", COIN);
        BOOST_CHECK(Solver(p2pkh, type, scriptType, solutions));
        BOOST_CHECK_EQUAL(scriptType, TX_PUBKEYHASH);
        BOOST_CHECK(IsStandard(p2pkh, type, scriptType));

        // The odd prefix still solves (consensus code reads the destination through ExtractDestination),
        // but it is not standard any more
        CScript odd = OddPrefixAssetScript("P2SHTEST", COIN);
        BOOST_CHECK(Solver(odd, type, scriptType, solutions));
        BOOST_CHECK_EQUAL(type, TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(scriptType, TX_NONSTANDARD);
        BOOST_CHECK(!IsStandard(odd, type, scriptType));
        CTxDestination dest;
        BOOST_CHECK(ExtractDestination(odd, dest));
        BOOST_CHECK(boost::get<CKeyID>(&dest) != nullptr);

        uint160 hashBytes;
        int nScriptType = -1;
        std::string name;
        CAmount amount = 0;
        BOOST_CHECK(ParseAssetScript(p2sh, hashBytes, nScriptType, name, amount, false));
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_SCRIPTHASH);
        BOOST_CHECK(hashBytes == CScriptID(redeem));
        BOOST_CHECK_EQUAL(name, "P2SHTEST");
        BOOST_CHECK_EQUAL(amount, COIN);
        // Address index: the odd prefix is not credited to the key hash in bytes 3-22
        BOOST_CHECK(!ParseAssetScript(odd, hashBytes, nScriptType, name, amount, false));
    }

    BOOST_AUTO_TEST_CASE(asset_p2sh_interpreter_test)
    {
        SelectParams(CBaseChainParams::MAIN);

        // Hash lock redeem script: OP_SHA256 <sha256(secret)> OP_EQUAL
        std::vector<unsigned char> secret{'s', 'e', 'c', 'r', 'e', 't'};
        CScript redeem = CScript() << OP_SHA256 << Sha256(secret) << OP_EQUAL;
        CScript scriptPubKey = P2SHAssetScript(redeem, "P2SHTEST", COIN);

        unsigned int flags = SCRIPT_VERIFY_P2SH | STANDARD_SCRIPT_VERIFY_FLAGS;
        BaseSignatureChecker checker;
        ScriptError err;

        // Right secret plus redeem script: the redeem script runs and passes
        CScript good = CScript() << secret << std::vector<unsigned char>(redeem.begin(), redeem.end());
        BOOST_CHECK(VerifyScript(good, scriptPubKey, nullptr, flags, checker, &err));
        BOOST_CHECK_EQUAL(err, SCRIPT_ERR_OK);

        // Wrong secret: the hash of the redeem script matches but the redeem script fails. Without the
        // change the redeem script would not run at all for an output that carries asset data.
        std::vector<unsigned char> wrong{'w', 'r', 'o', 'n', 'g'};
        CScript bad = CScript() << wrong << std::vector<unsigned char>(redeem.begin(), redeem.end());
        BOOST_CHECK(!VerifyScript(bad, scriptPubKey, nullptr, flags, checker, &err));
        BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EVAL_FALSE);

        // Revealing a different redeem script fails the hash check
        CScript other = CScript() << OP_1;
        CScript badRedeem = CScript() << std::vector<unsigned char>(other.begin(), other.end());
        BOOST_CHECK(!VerifyScript(badRedeem, scriptPubKey, nullptr, flags, checker, &err));

        // scriptSig must be push only
        CScript nonPush = CScript() << secret << OP_NOP << std::vector<unsigned char>(redeem.begin(), redeem.end());
        BOOST_CHECK(!VerifyScript(nonPush, scriptPubKey, nullptr, flags, checker, &err));
        BOOST_CHECK_EQUAL(err, SCRIPT_ERR_SIG_PUSHONLY);
    }

    BOOST_AUTO_TEST_CASE(asset_p2sh_sigop_test)
    {
        SelectParams(CBaseChainParams::MAIN);

        CKey keys[3];
        for (auto& k : keys)
            k.MakeNewKey(true);
        CScript redeem = GetScriptForMultisig(2, {keys[0].GetPubKey(), keys[1].GetPubKey(), keys[2].GetPubKey()});
        CScript scriptPubKey = P2SHAssetScript(redeem, "P2SHTEST", COIN);

        CScript scriptSig = CScript() << OP_0 << std::vector<unsigned char>(redeem.begin(), redeem.end());
        // The redeem script's sigops are counted (3 keys, accurate counting) like a plain P2SH spend
        BOOST_CHECK_EQUAL(scriptPubKey.GetSigOpCount(scriptSig), 3U);
        BOOST_CHECK_EQUAL(GetScriptForDestination(CScriptID(redeem)).GetSigOpCount(scriptSig), 3U);

        CCoinsView viewDummy;
        CCoinsViewCache coins(&viewDummy);
        COutPoint prevout(uint256S("0101010101010101010101010101010101010101010101010101010101010101"), 0);
        coins.AddCoin(prevout, Coin(CTxOut(0, scriptPubKey), 1, false), false);
        CMutableTransaction mtx;
        mtx.vin.emplace_back(prevout, scriptSig);
        mtx.vout.emplace_back(0, CScript() << OP_1);
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(CTransaction(mtx), coins), 3U);
    }

    BOOST_AUTO_TEST_CASE(asset_p2sh_activation_gate_test)
    {
        SelectParams(CBaseChainParams::MAIN);

        CScript redeem = CScript() << OP_1;
        CScript p2shOut = P2SHAssetScript(redeem, "P2SHTEST", 1000);
        CKey key;
        key.MakeNewKey(true);
        CScript p2pkhIn = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", 1000);

        CCoinsView view;
        CCoinsViewCache coins(&view);
        COutPoint outpoint(uint256S("BF50CB9A63BE0019171456252989A459A7D0A5F494735278290079D22AB704A2"), 1);
        coins.AddCoin(outpoint, Coin(CTxOut(0, p2pkhIn), 10, 0), true);

        CMutableTransaction mutTx;
        mutTx.vin.emplace_back(CTxIn(outpoint));
        mutTx.vout.emplace_back(CTxOut(0, p2shOut));
        CTransaction tx(mutTx);

        // Context-free checks accept the P2SH form (the location rule now knows it)
        CValidationState stateCheck;
        BOOST_CHECK_MESSAGE(CheckTransaction(tx, stateCheck), stateCheck.GetRejectReason());

        std::vector<std::pair<std::string, uint256>> vReissueAssets;

        // Before activation the output is refused in a transfer (v4.8.0: an asset opcode in the wrong place)
        CValidationState state;
        BOOST_CHECK(!Consensus::CheckTxAssets(tx, state, coins, nullptr, false, vReissueAssets, -1, true, nullptr, 0, nullptr, -1));
        BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-p2sh-assets-not-active");

        // After activation the same transaction passes
        CValidationState state2;
        BOOST_CHECK_MESSAGE(Consensus::CheckTxAssets(tx, state2, coins, nullptr, false, vReissueAssets, -1, true, nullptr, 0, nullptr, 0), state2.GetRejectReason());

        // A restricted asset is refused on P2SH even after activation. (The input is not restricted:
        // restricted inputs need an asset cache for the freeze check; the output check comes first.)
        CScript restrictedIn = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", 1000);
        CScript restrictedOut = P2SHAssetScript(redeem, "$P2SHTEST", 1000);
        COutPoint outpoint2(uint256S("CF50CB9A63BE0019171456252989A459A7D0A5F494735278290079D22AB704A2"), 0);
        coins.AddCoin(outpoint2, Coin(CTxOut(0, restrictedIn), 10, 0), true);
        CMutableTransaction mutTx2;
        mutTx2.vin.emplace_back(CTxIn(outpoint2));
        mutTx2.vout.emplace_back(CTxOut(0, restrictedOut));
        CValidationState state3;
        BOOST_CHECK(!Consensus::CheckTxAssets(CTransaction(mutTx2), state3, coins, nullptr, false, vReissueAssets, -1, true, nullptr, 0, nullptr, 0));
        BOOST_CHECK_EQUAL(state3.GetRejectReason(), "bad-txns-p2sh-restricted-asset");
        // assets_v2 lifts that: script hash holders can then be tagged and frozen (typed null asset data)
        CValidationState state4;
        BOOST_CHECK(!Consensus::CheckTxAssets(CTransaction(mutTx2), state4, coins, nullptr, false, vReissueAssets, 1, true, nullptr, 0, nullptr, 0));
        BOOST_CHECK(state4.GetRejectReason() != "bad-txns-p2sh-restricted-asset");
    }

    BOOST_AUTO_TEST_CASE(asset_p2sh_duplicate_inputs_test)
    {
        // CheckBlock leaves a transaction with an asset on P2SH to ContextualCheckBlock. ConnectBlock calls only
        // CheckBlock, so for such a transaction its recheck is CheckTxAssets' call of CheckTransaction: that call
        // must refuse duplicate inputs too (the CVE-2018-17144 class), in a block and for the mempool.
        SelectParams(CBaseChainParams::MAIN);

        CScript redeem = CScript() << OP_1;
        CScript p2shOut = P2SHAssetScript(redeem, "P2SHTEST", 2000);
        CKey key;
        key.MakeNewKey(true);
        CScript p2pkhIn = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", 1000);

        CCoinsView view;
        CCoinsViewCache coins(&view);
        COutPoint outpoint(uint256S("DF50CB9A63BE0019171456252989A459A7D0A5F494735278290079D22AB704A2"), 1);
        coins.AddCoin(outpoint, Coin(CTxOut(0, p2pkhIn), 10, 0), true);

        // The one coin of 1000 spent twice: counted twice it would pay for the output of 2000
        CMutableTransaction mutTx;
        mutTx.vin.emplace_back(CTxIn(outpoint));
        mutTx.vin.emplace_back(CTxIn(outpoint));
        mutTx.vout.emplace_back(CTxOut(0, p2shOut));
        CTransaction tx(mutTx);

        std::vector<std::pair<std::string, uint256>> vReissueAssets;
        for (bool fMempool : {false, true}) {
            CValidationState state;
            BOOST_CHECK(!Consensus::CheckTxAssets(tx, state, coins, nullptr, fMempool, vReissueAssets, -1, true, nullptr, 0, nullptr, 0));
            BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-inputs-duplicate");
        }

        // With the coin once and an output of 1000 the same transaction shape passes
        CMutableTransaction mutTx2;
        mutTx2.vin.emplace_back(CTxIn(outpoint));
        mutTx2.vout.emplace_back(CTxOut(0, P2SHAssetScript(redeem, "P2SHTEST", 1000)));
        CValidationState state2;
        BOOST_CHECK_MESSAGE(Consensus::CheckTxAssets(CTransaction(mutTx2), state2, coins, nullptr, false, vReissueAssets, -1, true, nullptr, 0, nullptr, 0), state2.GetRejectReason());
    }

    BOOST_AUTO_TEST_CASE(asset_p2sh_before_activation_test)
    {
        // Before p2sh_assets an asset script on P2SH is a script like any other, as for v4.8.0. A coin of that
        // form from then stays one, also when it is spent later.
        SelectParams(CBaseChainParams::REGTEST);
        const CScript redeem = CScript() << OP_0; // fails when run as a redeem script
        const CScript p2sh = P2SHAssetScript(redeem, "P2SHTEST", 1000);

        int nType = 0, nScriptType = 0;
        bool fOwner = false;
        BOOST_CHECK(p2sh.IsAssetScript(nType, nScriptType, fOwner));
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_SCRIPTHASH);
        {
            AssetP2SHReading reading(false);
            BOOST_CHECK(!p2sh.IsAssetScript());
            BOOST_CHECK(p2sh.IsP2SHAssetScript()); // the form, whatever the reading
            {
                AssetP2SHReading inner(true);
                BOOST_CHECK(p2sh.IsAssetScript());
            }
            BOOST_CHECK(!p2sh.IsAssetScript());
        }
        BOOST_CHECK(p2sh.IsAssetScript());
        // Other scripts read the same in both ways
        CKey key;
        key.MakeNewKey(true);
        const CScript p2pkh = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", 1000);
        {
            AssetP2SHReading reading(false);
            BOOST_CHECK(p2pkh.IsAssetScript());
        }

        BOOST_CHECK(IsP2SHAssetsCoin(100, 100));
        BOOST_CHECK(IsP2SHAssetsCoin(101, 100));
        BOOST_CHECK(!IsP2SHAssetsCoin(99, 100));
        BOOST_CHECK(!IsP2SHAssetsCoin(1000, -1));

        // Spending: the hash lock of v4.8.0 for a coin from before, P2SH for one from after
        const CScript scriptSig = CScript() << std::vector<unsigned char>(redeem.begin(), redeem.end());
        const unsigned int flags = SCRIPT_VERIFY_P2SH;
        ScriptError err;
        BOOST_CHECK(VerifyScript(scriptSig, p2sh, nullptr, flags | SCRIPT_ASSET_P2SH_OLD_COIN, BaseSignatureChecker(), &err));
        BOOST_CHECK(!VerifyScript(scriptSig, p2sh, nullptr, flags, BaseSignatureChecker(), &err));

        // Sigops: the redeem script counts only for a coin from after
        const CScript multisig = GetScriptForMultisig(1, {key.GetPubKey(), key.GetPubKey()});
        const CScript p2shMultisig = P2SHAssetScript(multisig, "P2SHTEST", 1000);
        CCoinsView view;
        CCoinsViewCache coins(&view);
        CMutableTransaction creation;
        creation.vout.emplace_back(0, p2shMultisig);
        AddCoins(coins, CTransaction(creation), 50, uint256());
        CMutableTransaction spend;
        spend.vin.emplace_back(COutPoint(creation.GetHash(), 0), CScript() << OP_0 << OP_0 << std::vector<unsigned char>(multisig.begin(), multisig.end()));
        spend.vout.emplace_back(0, CScript() << OP_TRUE);
        const CTransaction tx(spend);
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(tx, coins, 50), 2U);
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(tx, coins, 51), 0U);
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(tx, coins, -1), 0U);
        BOOST_CHECK_EQUAL(GetTransactionSigOpCost(tx, coins, SCRIPT_VERIFY_P2SH, 51), 0);

        // Context-free checks leave the P2SH form to the checks that know the block; other misplaced opcodes stay refused
        CMutableTransaction transfer;
        transfer.vin.emplace_back(COutPoint(uint256S("01"), 0));
        transfer.vout.emplace_back(0, p2sh);
        {
            AssetP2SHReading reading(false);
            CValidationState state;
            BOOST_CHECK_MESSAGE(CheckTransaction(CTransaction(transfer), state), state.GetRejectReason());
            CScript misplaced = GetScriptForDestination(CScriptID(redeem));
            misplaced << OP_NOP;
            CAssetTransfer("P2SHTEST", 1000).ConstructTransaction(misplaced);
            transfer.vout[0].scriptPubKey = misplaced;
            BOOST_CHECK(!CheckTransaction(CTransaction(transfer), state));
            BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-op-rvn-asset-not-in-right-script-location");
        }
    }

    BOOST_AUTO_TEST_CASE(asset_wrong_location_still_refused_test)
    {
        SelectParams(CBaseChainParams::MAIN);

        // OP_RVN_ASSET after a bare multisig, or at byte 24 after a P2SH prefix, is still refused
        CKey keys[2];
        for (auto& k : keys)
            k.MakeNewKey(true);
        CScript multisig = GetScriptForMultisig(2, {keys[0].GetPubKey(), keys[1].GetPubKey()});
        CAssetTransfer("P2SHTEST", COIN).ConstructTransaction(multisig);

        CScript p2sh24 = GetScriptForDestination(CScriptID(CScript() << OP_1));
        p2sh24 << OP_NOP;
        CAssetTransfer("P2SHTEST", COIN).ConstructTransaction(p2sh24);

        for (const CScript& script : {multisig, p2sh24}) {
            BOOST_CHECK(!script.IsAssetScript());
            CMutableTransaction mtx;
            mtx.vin.emplace_back(COutPoint(uint256S("01"), 0));
            mtx.vout.emplace_back(0, script);
            CValidationState state;
            BOOST_CHECK(!CheckTransaction(CTransaction(mtx), state));
            BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-op-rvn-asset-not-in-right-script-location");
        }
    }

BOOST_AUTO_TEST_SUITE_END()
