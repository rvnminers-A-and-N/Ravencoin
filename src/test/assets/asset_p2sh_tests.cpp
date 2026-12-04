// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Assets on P2SH outputs (DEPLOYMENT_ASSETS_V2, docs/proposals/assets-on-p2sh.md).
// The first two cases come from the upstream P2SH assets work (PR #873); the rest cover the
// classification rules, the interpreter, sigop counting, policy and the activation gate.

#include <assets/assets.h>
#include <assets/assetsv2.h>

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
        BOOST_CHECK(p2sh.IsAssetScript(nType, nScriptType, fOwner, nStart, true));
        BOOST_CHECK_EQUAL(nType, (int)TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_SCRIPTHASH);
        BOOST_CHECK_EQUAL(nStart, 29);
        // Before assets_v2 it is no asset
        BOOST_CHECK(!p2sh.IsAssetScript());
        BOOST_CHECK(!p2sh.IsAssetScript(nType, nScriptType, fOwner, nStart, false));

        // P2PKH form: unchanged, data at byte 31
        CScript p2pkh = P2PKHAssetScript(key.GetPubKey().GetID(), "P2SHTEST", 5 * COIN);
        BOOST_CHECK(p2pkh.IsAssetScript(nType, nScriptType, fOwner, nStart, true));
        BOOST_CHECK_EQUAL(nType, (int)TX_TRANSFER_ASSET);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_PUBKEYHASH);
        BOOST_CHECK_EQUAL(nStart, 31);
        BOOST_CHECK(!p2pkh.IsP2SHAssetScript());

        // Any other 25 bytes: still an asset for consensus, script type nonstandard
        CScript odd = OddPrefixAssetScript("P2SHTEST", 5 * COIN);
        BOOST_CHECK(odd.IsAssetScript(nType, nScriptType, fOwner, nStart, true));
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
        BOOST_CHECK(p2shThenLegacy.IsAssetScript(nType, nScriptType, fOwner, nStart, true));
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_NONSTANDARD);
        BOOST_CHECK(!p2shThenLegacy.IsP2SHAssetScript());

        // Ownership scripts are recognised on P2SH too
        CScript owner = GetScriptForDestination(CScriptID(redeem));
        CNewAsset("P2SHTEST", OWNER_ASSET_AMOUNT).ConstructOwnerTransaction(owner);
        BOOST_CHECK(owner.IsAssetScript(nType, nScriptType, fOwner, nStart, true));
        BOOST_CHECK(fOwner);
        BOOST_CHECK_EQUAL(nScriptType, (int)TX_SCRIPTHASH);

        // Wrong marker: not an asset, which makes the output invalid (OP_RVN_ASSET in the wrong place)
        CScript broken = p2sh;
        broken[26] = 'x';
        BOOST_CHECK(!broken.IsAnyAssetScript());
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
        BOOST_CHECK(ParseAssetScript(p2sh, hashBytes, nScriptType, name, amount, true));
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
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(CTransaction(mtx), coins, 1), 3U);
        // The coin is from before assets_v2: a hash lock, not P2SH
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(CTransaction(mtx), coins, 2), 0U);
        BOOST_CHECK_EQUAL(GetP2SHSigOpCount(CTransaction(mtx), coins, -1), 0U);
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

        // Context-free checks leave it to those with the state of the block
        CValidationState stateCheck;
        BOOST_CHECK_MESSAGE(CheckTransaction(tx, stateCheck), stateCheck.GetRejectReason());
        BOOST_CHECK_MESSAGE(ContextualCheckAssetForm(tx, stateCheck, true, false, true), stateCheck.GetRejectReason());
        BOOST_CHECK(!ContextualCheckAssetForm(tx, stateCheck, false, false, true));
        BOOST_CHECK_EQUAL(stateCheck.GetRejectReason(), "bad-txns-op-rvn-asset-not-in-right-script-location"); // as v4.8.0

        std::vector<std::pair<std::string, uint256>> vReissueAssets;

        // Before activation the output is refused, as v4.8.0 refuses it
        CValidationState state;
        BOOST_CHECK(!Consensus::CheckTxAssets(tx, state, coins, nullptr, false, vReissueAssets, -1, true));
        BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-tx-asset-inputs-size-does-not-match-outputs-size");
        BOOST_CHECK(OutputNeedsAssetsV2(tx.vout[0]) && TransactionNeedsAssetsV2(tx));

        // After activation the same transaction passes
        CValidationState state2;
        BOOST_CHECK_MESSAGE(Consensus::CheckTxAssets(tx, state2, coins, nullptr, false, vReissueAssets, 1, true), state2.GetRejectReason());

        // Restricted assets too: script hash holders can be tagged and frozen (typed null asset data). The input is not
        // restricted (that needs an asset cache for the freeze check), so the amounts don't match.
        CScript restrictedOut = P2SHAssetScript(redeem, "$P2SHTEST", 1000);
        CMutableTransaction mutTx2;
        mutTx2.vin.emplace_back(CTxIn(outpoint));
        mutTx2.vout.emplace_back(CTxOut(0, restrictedOut));
        CValidationState state4;
        BOOST_CHECK(ContextualCheckAssetForm(CTransaction(mutTx2), state4, true, false, true));
        std::string strReject;
        BOOST_CHECK_MESSAGE(CheckAssetV2Output(mutTx2.vout[0], strReject), strReject);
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
            BOOST_CHECK(!script.IsAnyAssetScript());
            CMutableTransaction mtx;
            mtx.vin.emplace_back(COutPoint(uint256S("01"), 0));
            mtx.vout.emplace_back(0, script);
            CValidationState state;
            BOOST_CHECK(!CheckTransaction(CTransaction(mtx), state));
            BOOST_CHECK_EQUAL(state.GetRejectReason(), "bad-txns-op-rvn-asset-not-in-right-script-location");
        }
    }

BOOST_AUTO_TEST_SUITE_END()
