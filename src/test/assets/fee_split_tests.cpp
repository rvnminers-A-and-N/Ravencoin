// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// fee_split: the shared vectors (src/test/data/fee_split_vectors.json), the deployment and defaults, and transactions
// through FeeSplitProcessTx with the fund's whole life cycle and undo. docs/proposals/fee-split.md.

#include <assets/feesplit.h>

#include <test/data/fee_split_vectors.json.h>
#include <test/test_raven.h>

#include <amount.h>
#include <base58.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/consensus.h>
#include <script/standard.h>
#include <univalue.h>
#include <utilstrencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

namespace {

UniValue Vectors()
{
    UniValue all;
    BOOST_REQUIRE(all.read(std::string(json_tests::fee_split_vectors, json_tests::fee_split_vectors + sizeof(json_tests::fee_split_vectors))));
    return all;
}

CScript ScriptHex(const std::string& hex)
{
    std::vector<unsigned char> v = ParseHex(hex);
    return CScript(v.begin(), v.end());
}

CScript KeyScript(unsigned char c)
{
    return CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, c) << OP_EQUALVERIFY << OP_CHECKSIG;
}

//! A transaction with one input per coin value and the given outputs
CTransaction MakeTx(const std::vector<CTxOut>& vout, size_t nInputs, uint32_t nSalt)
{
    CMutableTransaction mtx;
    for (size_t i = 0; i < nInputs; i++)
        mtx.vin.emplace_back(COutPoint(uint256S(strprintf("%064x", nSalt * 1000 + i + 1)), 0));
    mtx.vout = vout;
    return CTransaction(mtx);
}

Coin CoinAt(CAmount nValue, int nHeight, const CScript& script)
{
    return Coin(CTxOut(nValue, script), nHeight, false);
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(fee_split_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(fee_split_vectors_split_payout_tally_veto_cap)
{
    SelectParams(CBaseChainParams::MAIN);
    const Consensus::Params& params = GetParams().GetConsensus();
    const UniValue all = Vectors();
    BOOST_CHECK_EQUAL(all["params"]["burn"].get_int(), params.nFeeSplitBurnBps);
    BOOST_CHECK_EQUAL(all["params"]["pool"].get_int(), params.nFeeSplitPoolBps);
    BOOST_CHECK_EQUAL(all["params"]["fund"].get_int(), params.nFeeSplitFundBps);
    BOOST_CHECK_EQUAL(all["params"]["release"].get_int(), params.nFeePoolReleaseBlocks);

    const UniValue& split = all["SPLIT"];
    for (unsigned int i = 0; i < split.size(); i++) {
        CAmount b, p, f;
        FeeSplitAmounts(params, split[i]["amount"].get_int64(), b, p, f);
        BOOST_CHECK_EQUAL(b, split[i]["burn"].get_int64());
        BOOST_CHECK_EQUAL(p, split[i]["pool"].get_int64());
        BOOST_CHECK_EQUAL(f, split[i]["fund"].get_int64());
        BOOST_CHECK_EQUAL(b + p + f, split[i]["amount"].get_int64());
    }

    const UniValue& payout = all["PAYOUT"];
    for (unsigned int i = 0; i < payout.size(); i++) {
        Consensus::Params p = params;
        p.nFeePoolReleaseBlocks = payout[i]["release_blocks"].get_int();
        CFeeSplitRegistry reg;
        reg.scalars.nPool = payout[i]["pool_start"].get_int64();
        const UniValue& steps = payout[i]["steps"];
        for (unsigned int k = 0; k < steps.size(); k++) {
            CFeeSplitView view(&reg);
            const CAmount nPayout = FeeSplitBeginBlock(p, 1000 + k, view);
            BOOST_CHECK_EQUAL(nPayout, steps[k]["payout"].get_int64());
            // A coinbase that claims nothing when "unclaimed", else everything
            FeeSplitEndBlock(nPayout, 50 * COIN + nPayout, steps[k]["unclaimed"].get_bool() ? 50 * COIN : 50 * COIN + nPayout, view);
            view.scalars.nPool += steps[k]["credit"].get_int64();
            BOOST_CHECK_EQUAL(view.scalars.nPool, steps[k]["pool_after"].get_int64());
            CFeeSplitBlockUndo undo;
            view.Commit(reg, undo);
        }
    }

    const UniValue& tally = all["TALLY"];
    for (unsigned int i = 0; i < tally.size(); i++) {
        Consensus::Params p = params;
        p.nFundQuorumBps = tally[i]["quorum_bps"].get_int();
        p.nFundThresholdBps = tally[i]["threshold_bps"].get_int();
        CFundProposal fp;
        fp.nYes = tally[i]["yes"].get_int64();
        fp.nNo = tally[i]["no"].get_int64();
        fp.nAbstain = tally[i]["abstain"].get_int64();
        fp.nBase = tally[i]["base"].get_int64();
        BOOST_CHECK_MESSAGE(fp.QuorumMet(p) == tally[i]["quorum_met"].get_bool(), "TALLY " << i);
        BOOST_CHECK_MESSAGE(fp.Passed(p) == tally[i]["passed"].get_bool(), "TALLY " << i);
    }

    const UniValue& veto = all["VETO"];
    for (unsigned int i = 0; i < veto.size(); i++) {
        Consensus::Params p = params;
        p.nFundObjectionBlocks = veto[i]["blocks"].get_int();
        p.nFundVetoBps = veto[i]["veto_bps"].get_int();
        BOOST_CHECK_EQUAL(CFundProposal().VetoesNeeded(p), veto[i]["needed"].get_int());
    }

    const UniValue& cap = all["CAP"];
    for (unsigned int i = 0; i < cap.size(); i++) {
        Consensus::Params p = params;
        p.nFundCapBps = cap[i]["cap_bps"].get_int();
        CFeeSplitScalars s;
        s.nCapBase = cap[i]["cap_base"].get_int64();
        BOOST_CHECK_EQUAL(s.Cap(p), cap[i]["cap"].get_int64());
        const bool fAllowed = cap[i]["spent"].get_int64() + cap[i]["amount"].get_int64() <= s.Cap(p) && cap[i]["amount"].get_int64() <= s.nCapBase;
        BOOST_CHECK_EQUAL(fAllowed, cap[i]["allowed"].get_bool());
    }
}

BOOST_AUTO_TEST_CASE(fee_split_vectors_payload)
{
    const UniValue all = Vectors();
    const UniValue& pay = all["PAYLOAD"];
    BOOST_CHECK(pay.size() >= 20);
    for (unsigned int i = 0; i < pay.size(); i++) {
        const CScript script = ScriptHex(pay[i]["script"].get_str());
        CFundPayload payload;
        std::string strReject;
        const bool fValid = FundPayloadFromScript(script, payload, strReject);
        BOOST_CHECK_MESSAGE(fValid == pay[i]["valid"].get_bool(), pay[i]["name"].get_str() << ": " << strReject);
        BOOST_CHECK(IsFundPayloadScript(script));
        if (fValid) {
            BOOST_CHECK(payload.GetScript() == script);
        } else {
            BOOST_CHECK_EQUAL(strReject, "bad-fund-payload");
        }
    }
}

BOOST_AUTO_TEST_CASE(fee_split_deployment_and_defaults)
{
    for (const std::string& net : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET}) {
        SelectParams(net);
        const Consensus::Params& p = GetParams().GetConsensus();
        const Consensus::BIP9Deployment& d = p.vDeployments[Consensus::DEPLOYMENT_FEE_SPLIT];
        BOOST_CHECK_EQUAL(d.bit, 19);
        BOOST_CHECK_EQUAL(d.nStartTime, 4102444800LL); // DEPLOYMENT_START_TBD, 2100-01-01
        BOOST_CHECK_EQUAL(d.nOverrideRuleChangeActivationThreshold, 1815U);
        BOOST_CHECK_EQUAL(d.nOverrideMinerConfirmationWindow, 2016U);
        BOOST_CHECK_EQUAL(d.nLockedInPeriods, 22U);
        BOOST_CHECK_EQUAL(p.nFeeSplitBurnBps, 5000);
        BOOST_CHECK_EQUAL(p.nFeeSplitPoolBps, 3000);
        BOOST_CHECK_EQUAL(p.nFeeSplitFundBps, 2000);
        BOOST_CHECK_EQUAL(p.nFeePoolReleaseBlocks, 10080);
        BOOST_CHECK_EQUAL(p.nFundVoteBlocks, 10080);
        BOOST_CHECK_EQUAL(p.nFundObjectionBlocks, 10080);
        BOOST_CHECK_EQUAL(p.nFundExecuteBlocks, 43200);
        BOOST_CHECK_EQUAL(p.nFundCapPeriod, 43200);
        BOOST_CHECK_EQUAL(p.nFundCapBps, 1000);
        BOOST_CHECK_EQUAL(p.nFundQuorumBps, 100);
        BOOST_CHECK_EQUAL(p.nFundThresholdBps, 6000);
        BOOST_CHECK_EQUAL(p.nFundVetoBps, 5000);
        BOOST_CHECK_EQUAL(p.nFundProposalDeposit, 100 * COIN);
        BOOST_CHECK_EQUAL(p.nFundMaxOpen, 32);
        BOOST_CHECK_EQUAL(p.nFundElectorate, (uint8_t)FundElectorate::COIN_AGE_MINER_VETO);
        // No other deployment on bit 19
        for (int i = 0; i < Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++)
            if (i != Consensus::DEPLOYMENT_FEE_SPLIT && i != Consensus::DEPLOYMENT_TESTDUMMY)
                BOOST_CHECK(p.vDeployments[i].bit != 19);
        // Ten fee burn addresses; the global burn and burn-mint addresses are not among them
        BOOST_CHECK_EQUAL(FeeBurnScripts().size(), 10U);
        BOOST_CHECK(!IsFeeBurnScript(GetScriptForDestination(DecodeDestination(GetParams().GlobalBurnAddress()))));
        BOOST_CHECK(!IsFeeBurnScript(GetScriptForDestination(DecodeDestination(GetParams().BurnMintAddress()))));
        BOOST_CHECK(IsFeeBurnScript(GetScriptForDestination(DecodeDestination(GetParams().IssueAssetBurnAddress()))));
    }
    SelectParams(CBaseChainParams::REGTEST);
    const Consensus::Params& r = GetParams().GetConsensus();
    BOOST_CHECK_EQUAL(r.vDeployments[Consensus::DEPLOYMENT_FEE_SPLIT].bit, 19);
    BOOST_CHECK_EQUAL(r.vDeployments[Consensus::DEPLOYMENT_FEE_SPLIT].nStartTime, 0);
    BOOST_CHECK_EQUAL(r.nFeePoolReleaseBlocks, 10);
    BOOST_CHECK_EQUAL(r.nFeeSplitBurnBps + r.nFeeSplitPoolBps + r.nFeeSplitFundBps, 10000);
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(fee_split_supply)
{
    SelectParams(CBaseChainParams::MAIN);
    const Consensus::Params& p = GetParams().GetConsensus();
    const CAmount nFirst = GetBlockSubsidy(1, p);
    BOOST_CHECK_EQUAL(FeeSplitSupply(0, p), 0);
    BOOST_CHECK_EQUAL(FeeSplitSupply(1, p), nFirst);
    BOOST_CHECK_EQUAL(FeeSplitSupply(100, p), 100 * nFirst);
    const int I = p.nSubsidyHalvingInterval;
    BOOST_CHECK_EQUAL(FeeSplitSupply(I, p), (CAmount)(I - 1) * nFirst + GetBlockSubsidy(I, p));
    CAmount nSlow = 0;
    for (int h = 1; h <= 3 * I + 17; h += 1)
        nSlow += GetBlockSubsidy(h, p);
    BOOST_CHECK_EQUAL(FeeSplitSupply(3 * I + 17, p), nSlow);
}

BOOST_AUTO_TEST_CASE(fee_split_fees_burn_spends_and_fund_life_cycle)
{
    SelectParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = GetParams().GetConsensus();
    const CScript issueBurn = GetScriptForDestination(DecodeDestination(GetParams().IssueAssetBurnAddress()));
    const CScript globalBurn = GetScriptForDestination(DecodeDestination(GetParams().GlobalBurnAddress()));
    const CScript alice = KeyScript(0xa1), bob = KeyScript(0xb0), payee = KeyScript(0xee);
    CFeeSplitRegistry reg;
    std::string strReject;
    uint32_t nSalt = 0;

    auto connect = [&](int nHeight, const std::vector<std::pair<CTransaction, std::vector<Coin>>>& txs, bool fExpectOk, const std::string& strExpect = "") {
        CFeeSplitView view(&reg);
        const CAmount nPayout = FeeSplitBeginBlock(params, nHeight, view);
        bool fOk = true;
        for (const auto& t : txs) {
            if (!FeeSplitProcessTx(params, t.first, t.second, nHeight, view, strReject)) {
                fOk = false;
                break;
            }
        }
        BOOST_CHECK_MESSAGE(fOk == fExpectOk, "height " << nHeight << ": " << strReject);
        if (!fExpectOk) {
            BOOST_CHECK_EQUAL(strReject, strExpect);
            return nPayout;
        }
        FeeSplitEndBlock(nPayout, 100 * COIN + nPayout, 100 * COIN + nPayout, view);
        CFeeSplitBlockUndo undo;
        const uint256 before = reg.StateHash();
        view.Commit(reg, undo);
        // Undo gives the exact state back
        CFeeSplitRegistry copy = reg;
        copy.ApplyUndo(undo, uint256());
        BOOST_CHECK(copy.StateHash() == before);
        return nPayout;
    };

    // A 500-coin issue fee at height 500: 250 burned, 150 to the pool, 100 to the fund. A global burn isn't split.
    CTransaction issue = MakeTx({CTxOut(500 * COIN, issueBurn), CTxOut(7 * COIN, globalBurn), CTxOut(1 * COIN, alice)}, 1, ++nSalt);
    connect(500, {{issue, {CoinAt(510 * COIN, 400, alice)}}}, true);
    BOOST_CHECK_EQUAL(reg.scalars.nPool, 150 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nFund, 100 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nBurned, 250 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nFees, 500 * COIN);

    // The pool pays ceil(P/10) in the next block
    BOOST_CHECK_EQUAL(connect(501, {}, true), 15 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nPool, 135 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nPoolPaid, 15 * COIN);

    // Fee burn coins can't be spent (FS-3)
    CTransaction thief = MakeTx({CTxOut(1 * COIN, bob)}, 1, ++nSalt);
    connect(502, {{thief, {CoinAt(500 * COIN, 500, issueBurn)}}}, false, "bad-txns-spends-fee-burn");

    // Proposal at 502: deposit to the fund
    CFundPayload prop;
    prop.nOp = FUND_OP_PROPOSE;
    prop.nAmount = 60 * COIN;
    prop.payee = payee;
    prop.documentHash = uint256S("ab");
    prop.strTitle = "Test grant";
    CTransaction tPropLow = MakeTx({CTxOut(params.nFundProposalDeposit - 1, prop.GetScript())}, 1, ++nSalt);
    connect(502, {{tPropLow, {CoinAt(20 * COIN, 100, alice)}}}, false, "bad-fund-value");
    const CTransaction tProp = MakeTx({CTxOut(params.nFundProposalDeposit, prop.GetScript())}, 1, ++nSalt);
    connect(502, {{tProp, {CoinAt(20 * COIN, 100, alice)}}}, true);
    BOOST_CHECK_EQUAL(reg.scalars.nFund, 100 * COIN + params.nFundProposalDeposit);
    CFundProposal fp = reg.mapProposals.at(tProp.GetHash());
    BOOST_CHECK_EQUAL(fp.nHeight, 502);
    BOOST_CHECK(fp.Status(params, 503) == FundStatus::VOTING);
    BOOST_CHECK_EQUAL(fp.nBase, FeeSplitSupply(501, params));

    // Ballots: coins older than 502 weigh, younger ones don't; not in the proposal's own block; zero weight refused
    CFundPayload yes;
    yes.nOp = FUND_OP_BALLOT;
    yes.proposal = tProp.GetHash();
    yes.nChoice = FUND_YES;
    CFundPayload no = yes;
    no.nChoice = FUND_NO;
    CTransaction b1 = MakeTx({CTxOut(0, yes.GetScript()), CTxOut(1, alice)}, 2, ++nSalt);
    connect(502, {{b1, {CoinAt(1000000 * COIN, 10, alice), CoinAt(5 * COIN, 502, alice)}}}, false, "bad-fund-ballot-window");
    CTransaction b0 = MakeTx({CTxOut(0, yes.GetScript())}, 1, ++nSalt);
    connect(503, {{b0, {CoinAt(5 * COIN, 502, alice)}}}, false, "bad-fund-ballot-weight");
    // Quorum on regtest: 1% of supply(501)
    const CAmount nQuorum = FeeSplitSupply(501, params) / 100;
    CTransaction bYes = MakeTx({CTxOut(0, yes.GetScript())}, 2, ++nSalt);
    CTransaction bNo = MakeTx({CTxOut(0, no.GetScript())}, 1, ++nSalt);
    connect(503, {{bYes, {CoinAt(nQuorum, 10, alice), CoinAt(5 * COIN, 503, alice)}}, {bNo, {CoinAt(nQuorum / 2, 20, bob)}}}, true);
    fp = reg.mapProposals.at(tProp.GetHash());
    BOOST_CHECK_EQUAL(fp.nYes, nQuorum);
    BOOST_CHECK_EQUAL(fp.nNo, nQuorum / 2);
    BOOST_CHECK(fp.QuorumMet(params));
    BOOST_CHECK(fp.Passed(params));
    const int E = fp.VoteEnd(params), O = fp.ObjectionEnd(params), X = fp.ExecuteEnd(params);
    BOOST_CHECK_EQUAL(E, 502 + params.nFundVoteBlocks);
    // A ballot after the window is refused
    CTransaction bLate = MakeTx({CTxOut(0, no.GetScript())}, 1, ++nSalt);
    connect(E + 1, {{bLate, {CoinAt(10 * nQuorum, 20, bob)}}}, false, "bad-fund-ballot-window");

    // Objection: execution not yet; a veto counts once per block
    CFundPayload exec;
    exec.nOp = FUND_OP_EXECUTE;
    exec.proposal = tProp.GetHash();
    exec.nAmount = prop.nAmount;
    CTransaction tExec = MakeTx({CTxOut(0, exec.GetScript()), CTxOut(prop.nAmount, payee)}, 1, ++nSalt);
    connect(E + 1, {{tExec, {CoinAt(COIN, 20, bob)}}}, false, "bad-fund-execute");
    BOOST_CHECK(fp.Status(params, E + 1) == FundStatus::OBJECTION);
    {
        CFundPayload veto;
        veto.nOp = FUND_OP_VETO;
        veto.proposal = tProp.GetHash();
        CMutableTransaction cb;
        cb.vin.resize(1);
        cb.vout.emplace_back(0, veto.GetScript());
        CFeeSplitView view(&reg);
        BOOST_CHECK(FeeSplitProcessCoinbase(params, CTransaction(cb), E + 1, view, strReject));
        CFundProposal after;
        BOOST_CHECK(view.GetProposal(tProp.GetHash(), after));
        BOOST_CHECK_EQUAL(after.nVetoes, 1);
        // Twice for one proposal in one coinbase: refused; a veto outside the window: refused
        cb.vout.emplace_back(0, veto.GetScript());
        CFeeSplitView view2(&reg);
        BOOST_CHECK(!FeeSplitProcessCoinbase(params, CTransaction(cb), E + 1, view2, strReject));
        BOOST_CHECK_EQUAL(strReject, "bad-fund-coinbase");
        cb.vout.pop_back();
        CFeeSplitView view3(&reg);
        BOOST_CHECK(!FeeSplitProcessCoinbase(params, CTransaction(cb), O + 1, view3, strReject));
        BOOST_CHECK_EQUAL(strReject, "bad-fund-veto");
        // Enough vetoes stop it
        CFundProposal vetoed = fp;
        vetoed.nVetoes = vetoed.VetoesNeeded(params);
        BOOST_CHECK(vetoed.Status(params, O + 1) == FundStatus::VETOED);
        Consensus::Params noVeto = params;
        noVeto.nFundElectorate = (uint8_t)FundElectorate::COIN_AGE;
        BOOST_CHECK(vetoed.Status(noVeto, O + 1) == FundStatus::PAYABLE);
        BOOST_CHECK(!FundVetoCounts(noVeto, fp, E + 1));
    }

    // Payable after O; the cap (50% of the fund at the period's start on regtest) holds; payee output required
    BOOST_CHECK(fp.Status(params, O + 1) == FundStatus::PAYABLE);
    // This period's cap was fixed at its first block (height 500, fund 0 before the issue): 0 < 60 -> refused
    connect(O + 1, {{tExec, {CoinAt(COIN, 20, bob)}}}, false, "bad-fund-cap");
    // A donation raises the fund; the cap follows at the next period
    CFundPayload don;
    don.nOp = FUND_OP_DONATE;
    don.nTarget = FUND_TARGET_FUND;
    CTransaction tDon = MakeTx({CTxOut(100 * COIN, don.GetScript())}, 1, ++nSalt);
    connect(O + 1, {{tDon, {CoinAt(101 * COIN, 20, bob)}}}, true);
    BOOST_CHECK_EQUAL(reg.scalars.nFund, 210 * COIN);
    int h = O + 2;
    while (h / params.nFundCapPeriod == (O + 1) / params.nFundCapPeriod)
        h++;
    BOOST_REQUIRE(h <= X);
    CTransaction tExecShort = MakeTx({CTxOut(0, exec.GetScript()), CTxOut(prop.nAmount - 1, payee)}, 1, ++nSalt);
    connect(h, {{tExecShort, {CoinAt(COIN, 20, bob)}}}, false, "bad-fund-payee");
    CFundPayload execWrong = exec;
    execWrong.nAmount = prop.nAmount + 1;
    CTransaction tExecWrong = MakeTx({CTxOut(0, execWrong.GetScript()), CTxOut(prop.nAmount + 1, payee)}, 1, ++nSalt);
    connect(h, {{tExecWrong, {CoinAt(COIN, 20, bob)}}}, false, "bad-fund-execute");
    connect(h, {{tExec, {CoinAt(COIN, 20, bob)}}}, true);
    BOOST_CHECK_EQUAL(reg.scalars.nFund, 150 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nSpent, 60 * COIN);
    BOOST_CHECK_EQUAL(reg.scalars.nFundPaid, 60 * COIN);
    fp = reg.mapProposals.at(tProp.GetHash());
    BOOST_CHECK(fp.Status(params, h + 1) == FundStatus::EXECUTED);
    // Once only
    connect(h + 1, {{tExec, {CoinAt(COIN, 20, bob)}}}, false, "bad-fund-execute");
    BOOST_CHECK_EQUAL(FundClaimedRelease(tExec), prop.nAmount);
    BOOST_CHECK_EQUAL(FundClaimedRelease(issue), 0);

    // Open proposals are limited (regtest 4)
    for (int i = 0; i < params.nFundMaxOpen; i++) {
        CFundPayload p2 = prop;
        p2.strTitle = strprintf("Another %d", i);
        CTransaction t = MakeTx({CTxOut(params.nFundProposalDeposit, p2.GetScript())}, 1, ++nSalt);
        connect(h + 2, {{t, {CoinAt(20 * COIN, 100, alice)}}}, true);
    }
    CFundPayload p5 = prop;
    p5.strTitle = "One too many";
    CTransaction t5 = MakeTx({CTxOut(params.nFundProposalDeposit, p5.GetScript())}, 1, ++nSalt);
    connect(h + 2, {{t5, {CoinAt(20 * COIN, 100, alice)}}}, false, "bad-fund-too-many");

    // Two payloads in one transaction, a veto outside a coinbase
    CTransaction two = MakeTx({CTxOut(COIN, don.GetScript()), CTxOut(COIN, don.GetScript())}, 1, ++nSalt);
    connect(h + 3, {{two, {CoinAt(3 * COIN, 20, bob)}}}, false, "bad-fund-multiple");
    CFundPayload veto;
    veto.nOp = FUND_OP_VETO;
    veto.proposal = tProp.GetHash();
    CTransaction tv = MakeTx({CTxOut(0, veto.GetScript())}, 1, ++nSalt);
    connect(h + 3, {{tv, {CoinAt(3 * COIN, 20, bob)}}}, false, "bad-fund-coinbase");
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(fee_split_unclaimed_payout_returns)
{
    SelectParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = GetParams().GetConsensus();
    CFeeSplitRegistry reg;
    reg.scalars.nPool = 95;
    CFeeSplitView view(&reg);
    const CAmount nPayout = FeeSplitBeginBlock(params, 600, view);
    BOOST_CHECK_EQUAL(nPayout, 10); // ceil(95 / 10)
    // The coinbase claims 4 of the 10: 6 go back
    FeeSplitEndBlock(nPayout, 1000 + nPayout, 1000 + 4, view);
    BOOST_CHECK_EQUAL(view.scalars.nPool, 91);
    BOOST_CHECK_EQUAL(view.scalars.nPoolPaid, 4);
    BOOST_CHECK_EQUAL(view.scalars.nPoolReturned, 6);
    // Claiming less than the subsidy returns no more than the payout
    CFeeSplitView view2(&reg);
    FeeSplitBeginBlock(params, 600, view2);
    FeeSplitEndBlock(10, 1010, 0, view2);
    BOOST_CHECK_EQUAL(view2.scalars.nPool, 95);
    // An empty pool pays nothing
    CFeeSplitRegistry empty;
    CFeeSplitView view3(&empty);
    BOOST_CHECK_EQUAL(FeeSplitBeginBlock(params, 600, view3), 0);
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_SUITE_END()
