// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Vault assets (vault_assets): the joint vectors (tools/vault_assets_vectors.json), the arithmetic at its boundaries,
// and transactions through VaultProcessTx with escrow accounting and undo. docs/proposals/vault-assets.md.

#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/vault.h>

#include <test/data/vault_assets_vectors.json.h>
#include <test/test_raven.h>

#include <amount.h>
#include <base58.h>
#include <chainparams.h>
#include <coins.h>
#include <random.h>
#include <script/standard.h>
#include <univalue.h>
#include <utilstrencodings.h>
#include <version.h>

#include <boost/algorithm/string/case_conv.hpp>
#include <boost/test/unit_test.hpp>

namespace {

UniValue Vectors()
{
    UniValue all;
    BOOST_REQUIRE(all.read(std::string(json_tests::vault_assets_vectors, json_tests::vault_assets_vectors + sizeof(json_tests::vault_assets_vectors))));
    return all;
}

const UniValue& Group(const UniValue& all, const std::string& name)
{
    const UniValue& groups = all["groups"];
    for (unsigned int i = 0; i < groups.size(); i++)
        if (groups[i]["group"].get_str() == name)
            return groups[i]["vectors"];
    BOOST_FAIL("no group " + name);
    return groups;
}

std::string ThisChain()
{
    return boost::algorithm::to_lower_copy(std::string(CURRENCY_UNIT));
}

CScript ScriptHex(const std::string& hex)
{
    std::vector<unsigned char> v = ParseHex(hex);
    return CScript(v.begin(), v.end());
}

CVaultTerms TermsFrom(const UniValue& t)
{
    CVaultTerms terms;
    terms.nPeriod = t["period"].get_int64();
    terms.nRate = t["rate"].get_int64();
    terms.nFixed = t["fixed"].get_int64();
    terms.interestScript = ScriptHex(t["interest_script"].get_str());
    return terms;
}

CVaultAction ActionFrom(const UniValue& a)
{
    CVaultAction action;
    const std::string t = a["type"].get_str();
    action.nType = t == "unmelt" ? 1 : t == "zero_remint" ? 2 : t == "terms" ? 3 : 4;
    if (action.nType == VAULT_ACTION_TERMS)
        action.terms = TermsFrom(a["terms"]);
    else
        action.nAmount = a["amount"].get_int64();
    return action;
}

std::string HashFrom(const UniValue& h)
{
    std::vector<unsigned char> v = ParseHex(h["hex"].get_str());
    const std::string kind = h["kind"].get_str();
    if (kind == "cidv0")
        return std::string("\x12\x20", 2) + std::string(v.begin(), v.end());
    return std::string(v.begin(), v.end());
}

CVaultPayload PayloadFrom(const UniValue& f)
{
    CVaultPayload p;
    const std::string op = f["op"].get_str();
    const std::vector<std::string> ops = {"", "mint", "topup", "melt", "unmelt", "remint", "reserve", "withdraw", "execute"};
    p.nOp = std::find(ops.begin(), ops.end(), op) - ops.begin();
    p.strName = f["name"].get_str();
    if (f.exists("flags")) p.nFlags = f["flags"].get_int();
    if (f.exists("units")) p.nUnits = f["units"].get_int();
    if (f.exists("amount")) p.nAmount = f["amount"].get_int64();
    if (f.exists("fund")) p.nFund = f["fund"].get_int64();
    if (f.exists("reserve")) p.nReserve = f["reserve"].get_int64();
    if (f.exists("deposit")) p.nDeposit = f["deposit"].get_int64();
    if (f.exists("payout")) p.nPayout = f["payout"].get_int64();
    if (f.exists("terms")) p.terms = TermsFrom(f["terms"]);
    if (f.exists("quorum_min")) p.nQuorumMin = f["quorum_min"].get_int();
    if (f.exists("threshold_min")) p.nThresholdMin = f["threshold_min"].get_int();
    if (f.exists("hash")) p.strMetadataHash = HashFrom(f["hash"]);
    if (f.exists("proposal")) {
        std::vector<unsigned char> v = ParseHex(f["proposal"].get_str());
        memcpy(p.proposal.begin(), v.data(), 32);
    }
    if (f.exists("action")) p.action = ActionFrom(f["action"]);
    return p;
}

// ---------------------------------------------------------------------------------------------- transaction helpers

const CScript HolderA = CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, 0xa1) << OP_EQUALVERIFY << OP_CHECKSIG;
const CScript HolderB = CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, 0xb2) << OP_EQUALVERIFY << OP_CHECKSIG;
const CScript HolderS = CScript() << OP_HASH160 << std::vector<unsigned char>(20, 0xc3) << OP_EQUAL;

CScript Transfer(const CScript& base, const std::string& name, CAmount amount)
{
    CScript s = base;
    CAssetTransfer(name, amount).ConstructTransaction(s);
    return s;
}

Coin AssetCoin(const CScript& base, const std::string& name, CAmount amount)
{
    return Coin(CTxOut(0, Transfer(base, name, amount)), 100, false);
}

Coin PlainCoin(CAmount value)
{
    return Coin(CTxOut(value, HolderA), 100, false);
}

CScript BurnScript(const std::string& address)
{
    return GetScriptForDestination(DecodeDestination(address));
}

struct TxBuilder {
    CMutableTransaction mtx;
    std::vector<Coin> spent;
    void In(const Coin& c)
    {
        mtx.vin.emplace_back(COutPoint(GetRandHash(), 0));
        spent.push_back(c);
    }
    void Out(CAmount value, const CScript& script) { mtx.vout.emplace_back(value, script); }
    void Payload(const CVaultPayload& p) { Out(p.Deposit(), p.GetScript()); }
};

bool Run(TxBuilder& b, CVaultView& view, int nHeight, std::string& reject, CVaultTxEffects* pfx = nullptr)
{
    CTransaction tx(b.mtx);
    CVaultTxEffects fx;
    const bool ok = VaultProcessTx(tx, b.spent, nullptr, nHeight, 0, nullptr, view, fx, reject);
    if (pfx)
        *pfx = fx;
    return ok;
}

CVaultPayload MintPayload(CAmount amount, CAmount fund, CAmount reserve = 0, int32_t rate = 0, CAmount fixed = 0)
{
    CVaultPayload p;
    p.nOp = VAULT_OP_MINT;
    p.strName = "^ACME";
    p.nFlags = VAULT_FLAG_REMINTABLE;
    p.nAmount = amount;
    p.nFund = fund;
    p.nReserve = reserve;
    p.terms.nPeriod = 100;
    p.terms.nRate = rate;
    p.terms.nFixed = fixed;
    if (rate != 0 || fixed != 0)
        p.terms.interestScript = HolderB;
    p.nQuorumMin = 5000;
    p.nThresholdMin = 5001;
    return p;
}

//! A mint of ^ACME (1000 units, fund 500) into view at height 10
void Mint(CVaultView& view, CAmount amount = 1000 * COIN, CAmount fund = 500 * COIN, CAmount reserve = 0, int32_t rate = 0, CAmount fixed = 0)
{
    TxBuilder b;
    b.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
    b.In(PlainCoin(fund + reserve + 600 * COIN));
    b.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
    b.Out(0, Transfer(HolderA, "^ACME", amount));
    b.Out(GetBurnAmount(AssetType::ROOT), BurnScript(GetBurnAddress(AssetType::ROOT)));
    b.Payload(MintPayload(amount, fund, reserve, rate, fixed));
    std::string reject;
    BOOST_REQUIRE_MESSAGE(Run(b, view, 10, reject), reject);
}

CAmount Escrow(const CVaultView& view)
{
    CVaultState st;
    BOOST_REQUIRE(view.GetVault("^ACME", st));
    return st.nFund + st.nReserve;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(vault_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(vault_deployment_parameters)
{
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
        SelectParams(network);
        const Consensus::BIP9Deployment& d = GetParams().GetConsensus().vDeployments[Consensus::DEPLOYMENT_VAULT_ASSETS];
        const bool fRegtest = network == CBaseChainParams::REGTEST;
        BOOST_CHECK_EQUAL(d.bit, 18);
        BOOST_CHECK_EQUAL(d.nOverrideMinerConfirmationWindow, fRegtest ? 144U : 2016U);
        BOOST_CHECK_EQUAL(d.nOverrideRuleChangeActivationThreshold, fRegtest ? 108U : 1815U);
        BOOST_CHECK_EQUAL(d.nLockedInPeriods, fRegtest ? 1U : 22U); // about 22 weeks to upgrade once locked in
        BOOST_CHECK(fRegtest ? d.nStartTime == 0 : d.nStartTime == 4102444800LL); // not scheduled
        for (int i = 0; i < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++)
            if (i != Consensus::DEPLOYMENT_VAULT_ASSETS)
                BOOST_CHECK(GetParams().GetConsensus().vDeployments[i].bit != 18);
    }
    BOOST_CHECK_EQUAL(VAULT_ASSETS_VERSION, 70032);
    BOOST_CHECK(PROTOCOL_VERSION >= VAULT_ASSETS_VERSION);
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(vault_vectors_names)
{
    const UniValue all = Vectors();
    const UniValue& vs = Group(all, "VNAME");
    int n = 0;
    for (unsigned int i = 0; i < vs.size(); i++) {
        if (vs[i]["chain"].get_str() != ThisChain())
            continue;
        const std::string name = vs[i]["input"]["name"].get_str();
        BOOST_CHECK_MESSAGE(IsVaultName(name) == vs[i]["expect"]["valid"].get_bool(), vs[i]["id"].get_str() + " " + name);
        n++;
    }
    BOOST_CHECK(n > 20);
}

BOOST_AUTO_TEST_CASE(vault_vectors_payloads)
{
    const UniValue all = Vectors();
    const UniValue& vs = Group(all, "VPAY");
    for (unsigned int i = 0; i < vs.size(); i++) {
        const UniValue& v = vs[i];
        const std::string id = v["id"].get_str();
        const CScript script = ScriptHex(v["input"]["script"].get_str());
        CVaultPayload p;
        std::string reject;
        const bool ok = VaultPayloadFromScript(script, p, reject);
        BOOST_CHECK_MESSAGE(ok == v["expect"]["valid"].get_bool(), id + " " + reject);
        if (!v["expect"]["valid"].get_bool()) {
            BOOST_CHECK_MESSAGE(reject == v["expect"]["reject"].get_str(), id + " " + reject);
            continue;
        }
        if (!ok)
            continue;
        BOOST_CHECK_MESSAGE(PayloadFrom(v["input"]["fields"]).GetScript() == script, id + " encode");
        BOOST_CHECK_MESSAGE(p.GetScript() == script, id + " round trip");
        BOOST_CHECK_EQUAL(p.Deposit(), v["expect"]["deposit"].get_int64());
        BOOST_CHECK_EQUAL(p.Release(), v["expect"]["release"].get_int64());
        BOOST_CHECK_EQUAL(p.Created(), v["expect"]["created"].get_int64());
        BOOST_CHECK_EQUAL(p.Melted(), v["expect"]["melted"].get_int64());
    }
}

BOOST_AUTO_TEST_CASE(vault_vectors_arithmetic)
{
    const UniValue all = Vectors();
    const UniValue& face = Group(all, "VFACE");
    for (unsigned int i = 0; i < face.size(); i++) {
        const UniValue& in = face[i]["input"];
        CVaultState st;
        st.nTotal = in["circulating"].get_int64();
        st.nFund = in["fund"].get_int64();
        const CAmount u = in["units_amount"].get_int64();
        BOOST_CHECK_MESSAGE(st.FaceDown(u) == face[i]["expect"]["down"].get_int64(), face[i]["id"].get_str());
        BOOST_CHECK_MESSAGE(st.FaceUp(u) == face[i]["expect"]["up"].get_int64(), face[i]["id"].get_str());
    }
    const UniValue& settle = Group(all, "VSETTLE");
    for (unsigned int i = 0; i < settle.size(); i++) {
        const UniValue& in = settle[i]["input"]["state"];
        CVaultState st;
        st.nTotal = in["total"].get_int64();
        st.nMelted = in["melted"].get_int64();
        st.nFund = in["fund"].get_int64();
        st.nReserve = in["reserve"].get_int64();
        st.terms.nPeriod = in["period"].get_int64();
        st.terms.nRate = in["rate"].get_int64();
        st.terms.nFixed = in["fixed"].get_int64();
        st.nStart = in["start"].get_int64();
        st.nSettled = in["settled"].get_int64();
        const CAmount nBefore = st.nFund + st.nReserve;
        st.Settle(settle[i]["input"]["height"].get_int64());
        const std::string id = settle[i]["id"].get_str();
        BOOST_CHECK_MESSAGE(st.nFund == settle[i]["expect"]["fund"].get_int64(), id + " fund");
        BOOST_CHECK_MESSAGE(st.nReserve == settle[i]["expect"]["reserve"].get_int64(), id + " reserve");
        BOOST_CHECK_MESSAGE(st.nSettled == settle[i]["expect"]["settled"].get_int64(), id + " settled");
        BOOST_CHECK_MESSAGE(st.nFund + st.nReserve == nBefore && st.nFund >= 0 && st.nReserve >= 0, id + " escrow unchanged (VI-5)");
    }
}

BOOST_AUTO_TEST_CASE(vault_vectors_hash_and_tally)
{
    const UniValue all = Vectors();
    const UniValue& hashes = Group(all, "VHASH");
    for (unsigned int i = 0; i < hashes.size(); i++) {
        const uint256 h = VaultActionHash(hashes[i]["input"]["name"].get_str(), ActionFrom(hashes[i]["input"]["action"]));
        BOOST_CHECK_MESSAGE(HexStr(h.begin(), h.end()) == hashes[i]["expect"]["hash"].get_str(), hashes[i]["id"].get_str());
    }
    const UniValue& tally = Group(all, "VTALLY");
    for (unsigned int i = 0; i < tally.size(); i++) {
        const UniValue& in = tally[i]["input"];
        CVaultState st;
        st.proposal = GetRandHash();
        st.nYes = in["yes"].get_int64();
        st.nNo = in["no"].get_int64();
        st.nAbstain = in["abstain"].get_int64();
        st.nQuorum = in["quorum"].get_int();
        st.nThreshold = in["threshold"].get_int();
        BOOST_CHECK_MESSAGE(st.ProposalPassed(in["eligible"].get_int64()) == tally[i]["expect"]["passed"].get_bool(), tally[i]["id"].get_str());
    }
}

BOOST_AUTO_TEST_CASE(vault_muldiv_boundaries)
{
    BOOST_CHECK_EQUAL(VaultMulDiv(MAX_MONEY, MAX_MONEY, MAX_MONEY, false), MAX_MONEY);
    BOOST_CHECK_EQUAL(VaultMulDiv(MAX_MONEY, MAX_MONEY, 1, false), -1);
    BOOST_CHECK_EQUAL(VaultMulDiv(std::numeric_limits<int64_t>::max(), 1, 1, false), std::numeric_limits<int64_t>::max());
    BOOST_CHECK_EQUAL(VaultMulDiv(std::numeric_limits<int64_t>::max(), 2, 2, true), std::numeric_limits<int64_t>::max());
    BOOST_CHECK_EQUAL(VaultMulDiv(7, 3, 2, false), 10);
    BOOST_CHECK_EQUAL(VaultMulDiv(7, 3, 2, true), 11);
    BOOST_CHECK_EQUAL(VaultMulDiv(0, 3, 2, true), 0);
    BOOST_CHECK_EQUAL(VaultMulDiv(1, 1, 0, false), -1);
    BOOST_CHECK_EQUAL(VaultMulDiv(-1, 1, 1, false), -1);
    // A melt of every unit in pieces never pays out more than the fund (VR-1)
    CVaultState st;
    st.nTotal = 12;
    st.nFund = 4 * COIN + 1;
    CAmount nPaid = 0;
    while (st.Circulating() > 0) {
        const CAmount u = std::min<CAmount>(5, st.Circulating());
        const CAmount p = st.FaceDown(u);
        nPaid += p;
        st.nFund -= p;
        st.nMelted += u;
    }
    BOOST_CHECK_EQUAL(nPaid, 4 * COIN + 1);
    BOOST_CHECK_EQUAL(st.nFund, 0);
    // Remint then melt the same units never takes more than was paid in
    st = CVaultState();
    st.nTotal = 3;
    st.nFund = 10;
    for (int i = 0; i < 50; i++) {
        const CAmount in = st.FaceUp(1);
        st.nFund += in;
        st.nTotal += 1;
        const CAmount out = st.FaceDown(1);
        BOOST_CHECK(out <= in);
        st.nFund -= out;
        st.nTotal -= 1;
        BOOST_CHECK(st.nFund >= 10);
    }
}

BOOST_AUTO_TEST_CASE(vault_operations_and_escrow)
{
    SelectParams(CBaseChainParams::REGTEST);
    CVaultRegistry reg;
    CVaultView view(&reg);
    Mint(view);
    CVaultState st;
    BOOST_REQUIRE(view.GetVault("^ACME", st));
    BOOST_CHECK_EQUAL(st.nTotal, 1000 * COIN);
    BOOST_CHECK_EQUAL(st.nFund, 500 * COIN);
    BOOST_CHECK_EQUAL(st.nStart, 10);
    BOOST_CHECK_EQUAL(view.GetHolder("^ACME", HolderA).nBalance, 1000 * COIN);
    CAmount nDeposits = 500 * COIN, nReleases = 0;
    std::string reject;

    // A second mint of the name
    {
        CVaultView v2(&reg);
        Mint(v2);
        TxBuilder b;
        b.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Out(0, Transfer(HolderA, "^ACME", COIN));
        b.Out(GetBurnAmount(AssetType::ROOT), BurnScript(GetBurnAddress(AssetType::ROOT)));
        b.Payload(MintPayload(COIN, 0));
        BOOST_CHECK(!Run(b, v2, 11, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-exists");
    }

    // Melt 2 units to B: payout at most 1 coin
    {
        TxBuilder b;
        b.In(AssetCoin(HolderA, "^ACME", 10 * COIN));
        b.Out(0, Transfer(HolderA, "^ACME", 8 * COIN));
        CVaultPayload p;
        p.nOp = VAULT_OP_MELT;
        p.strName = "^ACME";
        p.nAmount = 2 * COIN;
        p.nPayout = COIN + 1;
        b.Payload(p);
        b.Out(COIN, HolderB);
        BOOST_CHECK(!Run(b, view, 12, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-payout");
        b.mtx.vout[1] = CTxOut(0, (p.nPayout = COIN, p.GetScript()));
        CVaultTxEffects fx;
        BOOST_CHECK_MESSAGE(Run(b, view, 12, reject, &fx), reject);
        BOOST_CHECK_EQUAL(fx.nRelease, COIN);
        nReleases += COIN;
    }
    BOOST_REQUIRE(view.GetVault("^ACME", st));
    BOOST_CHECK_EQUAL(st.nMelted, 2 * COIN);
    BOOST_CHECK_EQUAL(st.Circulating(), 998 * COIN);
    BOOST_CHECK_EQUAL(view.GetHolder("^ACME", HolderA).nBalance, 998 * COIN);
    BOOST_CHECK_EQUAL(Escrow(view), nDeposits - nReleases);

    // Units in != units out
    {
        TxBuilder b;
        b.In(AssetCoin(HolderA, "^ACME", 10 * COIN));
        b.Out(0, Transfer(HolderB, "^ACME", 9 * COIN));
        BOOST_CHECK(!Run(b, view, 12, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-units");
    }

    // Unmelt without the owner token, then with it and too little, then right (face value rounded up)
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_UNMELT;
        p.strName = "^ACME";
        p.nAmount = COIN;
        p.nDeposit = st.FaceUp(COIN);
        TxBuilder b;
        b.In(PlainCoin(10 * COIN));
        b.Out(0, Transfer(HolderB, "^ACME", COIN));
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 13, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-owner-token");
        TxBuilder c;
        c.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        c.In(PlainCoin(10 * COIN));
        c.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        c.Out(0, Transfer(HolderB, "^ACME", COIN));
        p.nDeposit -= 1;
        c.Payload(p);
        BOOST_CHECK(!Run(c, view, 13, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-deposit");
        p.nDeposit += 1;
        c.mtx.vout[2] = CTxOut(p.Deposit(), p.GetScript());
        BOOST_CHECK_MESSAGE(Run(c, view, 13, reject), reject);
        nDeposits += p.nDeposit;
    }
    BOOST_CHECK_EQUAL(Escrow(view), nDeposits - nReleases);

    // Top up, reserve, value mismatch, combined with another payload
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_TOPUP;
        p.strName = "^ACME";
        p.nDeposit = 33 * COIN;
        TxBuilder b;
        b.In(PlainCoin(50 * COIN));
        b.Out(32 * COIN, p.GetScript());
        BOOST_CHECK(!Run(b, view, 14, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-value");
        b.mtx.vout[0].nValue = 33 * COIN;
        b.Out(0, CScript() << OP_RETURN << ParseHex("4156010200"));
        BOOST_CHECK(!Run(b, view, 14, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-combined");
        b.mtx.vout.pop_back();
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 14, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-multiple");
        b.mtx.vout.pop_back();
        BOOST_CHECK_MESSAGE(Run(b, view, 14, reject), reject);
        nDeposits += 33 * COIN;
        p.nOp = VAULT_OP_RESERVE;
        TxBuilder r;
        r.In(PlainCoin(50 * COIN));
        r.Payload(p);
        BOOST_CHECK_MESSAGE(Run(r, view, 14, reject), reject);
        nDeposits += 33 * COIN;
    }
    BOOST_CHECK_EQUAL(Escrow(view), nDeposits - nReleases);

    // Withdraw the reserve: no interest, so the owner may (anywhere: no interest address)
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_WITHDRAW;
        p.strName = "^ACME";
        p.nAmount = 34 * COIN;
        TxBuilder b;
        b.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 15, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-amount");
        p.nAmount = 33 * COIN;
        b.mtx.vout[1] = CTxOut(0, p.GetScript());
        BOOST_CHECK_MESSAGE(Run(b, view, 15, reject), reject);
        nReleases += 33 * COIN;
    }
    BOOST_CHECK_EQUAL(Escrow(view), nDeposits - nReleases);

    // Remint: flags only stricter, burn exact
    {
        BOOST_REQUIRE(view.GetVault("^ACME", st));
        CVaultPayload p;
        p.nOp = VAULT_OP_REMINT;
        p.strName = "^ACME";
        p.nAmount = 10 * COIN;
        p.nDeposit = st.FaceUp(10 * COIN);
        p.nFlags = VAULT_FLAG_REMINTABLE | VAULT_FLAG_TERMS_BY_VOTE;
        p.nUnits = 0xff;
        TxBuilder b;
        b.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.In(PlainCoin(500 * COIN));
        b.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Out(0, Transfer(HolderA, "^ACME", 10 * COIN));
        b.Out(VAULT_REMINT_BURN, BurnScript(GetParams().ReissueAssetBurnAddress()));
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 16, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-flag");
        p.nFlags = VAULT_FLAG_REMINTABLE | VAULT_FLAG_UNMELT_BY_VOTE;
        b.mtx.vout[3] = CTxOut(p.Deposit(), p.GetScript());
        b.mtx.vout[2].nValue = VAULT_REMINT_BURN - 1;
        BOOST_CHECK(!Run(b, view, 16, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-burn");
        b.mtx.vout[2].nValue = VAULT_REMINT_BURN;
        BOOST_CHECK_MESSAGE(Run(b, view, 16, reject), reject);
        nDeposits += p.nDeposit;
    }
    BOOST_REQUIRE(view.GetVault("^ACME", st));
    BOOST_CHECK(st.HasFlag(VAULT_FLAG_UNMELT_BY_VOTE));
    BOOST_CHECK_EQUAL(st.nTotal, 1010 * COIN);
    BOOST_CHECK_EQUAL(Escrow(view), nDeposits - nReleases);

    // Unmelt now needs a vote
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_UNMELT;
        p.strName = "^ACME";
        p.nAmount = COIN;
        p.nDeposit = st.FaceUp(COIN);
        TxBuilder b;
        b.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.In(PlainCoin(10 * COIN));
        b.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Out(0, Transfer(HolderB, "^ACME", COIN));
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 17, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-vote-required");
    }

    // Melt everything: the payout must be the whole fund, and C = 0 leaves EF = 0 (I-1)
    {
        BOOST_REQUIRE(view.GetVault("^ACME", st));
        const CAmount C = st.Circulating();
        CVaultPayload p;
        p.nOp = VAULT_OP_MELT;
        p.strName = "^ACME";
        p.nAmount = C;
        p.nPayout = st.nFund - 1;
        TxBuilder b;
        b.In(AssetCoin(HolderA, "^ACME", C - COIN));
        b.In(AssetCoin(HolderB, "^ACME", COIN));
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 18, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-payout");
        p.nPayout = st.nFund;
        b.mtx.vout[0] = CTxOut(0, p.GetScript());
        BOOST_CHECK_MESSAGE(Run(b, view, 18, reject), reject);
        nReleases += p.nPayout;
    }
    BOOST_REQUIRE(view.GetVault("^ACME", st));
    BOOST_CHECK_EQUAL(st.Circulating(), 0);
    BOOST_CHECK_EQUAL(st.nFund, 0);
    BOOST_CHECK_EQUAL(Escrow(view), nDeposits - nReleases);

    // Top-up refused with nothing in circulation
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_TOPUP;
        p.strName = "^ACME";
        p.nDeposit = COIN;
        TxBuilder b;
        b.In(PlainCoin(2 * COIN));
        b.Payload(p);
        BOOST_CHECK(!Run(b, view, 19, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-empty");
    }

    // Undo: the registry after commit and undo is the one before
    std::vector<std::string> before, after;
    VaultDigestLines(reg, before);
    CVaultBlockUndo undo;
    view.Commit(reg, undo);
    BOOST_CHECK(!reg.mapVaults.empty());
    reg.ApplyUndo(undo, uint256());
    VaultDigestLines(reg, after);
    BOOST_CHECK(before == after);
    BOOST_CHECK(reg.mapVaults.empty() && reg.mapHolders.empty());
}

BOOST_AUTO_TEST_CASE(vault_interest_reserve_and_lock)
{
    SelectParams(CBaseChainParams::REGTEST);
    CVaultRegistry reg;
    CVaultView view(&reg);
    // 1% interest per 100 blocks, reserve 20 coins, fund 500
    Mint(view, 1000 * COIN, 500 * COIN, 20 * COIN, 10000000);
    std::string reject;
    // Withdraw is locked while interest is positive
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_WITHDRAW;
        p.strName = "^ACME";
        p.nAmount = COIN;
        TxBuilder b;
        b.In(AssetCoin(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Out(0, Transfer(HolderA, "ACME!", OWNER_ASSET_AMOUNT));
        b.Payload(p);
        b.Out(COIN, HolderB);
        BOOST_CHECK(!Run(b, view, 20, reject));
        BOOST_CHECK_EQUAL(reject, "bad-vault-reserve-locked");
    }
    // A top-up at height 350 settles three periods first: 5, 5.05 and 5.1005 coins
    {
        CVaultPayload p;
        p.nOp = VAULT_OP_TOPUP;
        p.strName = "^ACME";
        p.nDeposit = COIN;
        TxBuilder b;
        b.In(PlainCoin(2 * COIN));
        b.Payload(p);
        BOOST_CHECK_MESSAGE(Run(b, view, 350, reject), reject);
    }
    CVaultState st;
    BOOST_REQUIRE(view.GetVault("^ACME", st));
    BOOST_CHECK_EQUAL(st.nSettled, 3);
    BOOST_CHECK_EQUAL(st.nReserve, 20 * COIN - 5 * COIN - 505000000 - 510050000);
    BOOST_CHECK_EQUAL(st.nFund + st.nReserve, 521 * COIN);
    // Later periods: the reserve runs dry, then nothing moves until it is refilled (VI-3)
    const CVaultState dry = VaultSettledAt(st, 10000);
    BOOST_CHECK_EQUAL(dry.nReserve, 0);
    BOOST_CHECK_EQUAL(dry.nFund, 521 * COIN);
    BOOST_CHECK_EQUAL(dry.nSettled, (10000 - 10) / 100);
}

BOOST_AUTO_TEST_CASE(vault_demurrage_and_names)
{
    SelectParams(CBaseChainParams::REGTEST);
    CVaultState st;
    st.strName = "^ACME";
    st.nTotal = 100 * COIN;
    st.nFund = 100 * COIN;
    st.terms.nPeriod = 60;
    st.terms.nRate = -50000000; // 5% per period
    st.terms.nFixed = -COIN;
    st.nStart = 0;
    st.Settle(60 * 1000);
    BOOST_CHECK_EQUAL(st.nFund, 0);
    BOOST_CHECK_EQUAL(st.nReserve, 100 * COIN);
    BOOST_CHECK(st.nSettled == 1000);
    // Names: the vote form is not a vault, a vault has no owner token
    BOOST_CHECK(IsVaultName("^ACME"));
    BOOST_CHECK(!IsVaultName("ACME^VOTE"));
    BOOST_CHECK(!IsVaultName("^ACME!"));
    BOOST_CHECK_EQUAL(VaultOwnerToken("^ACME/BONDS"), "ACME/BONDS!");
    AssetType type;
    BOOST_CHECK(IsAssetNameValid("^ACME", type) && type == AssetType::VAULT);
    BOOST_CHECK(IsAssetNameValid("ACME^VOTE", type) && type == AssetType::VOTE);
}

// The owner approved the open decisions VD-1..VD-14 at their recommended defaults (2026-12-04, spec section 16). Each
// default is pinned here; the behaviour behind it is tested in the case named, and in feature_vault_assets.py.
BOOST_AUTO_TEST_CASE(vault_owner_approved_defaults)
{
    SelectParams(CBaseChainParams::REGTEST);
    // VD-1: bit 18, protocol 70032, its own deployment (vault_deployment_parameters)
    BOOST_CHECK_EQUAL(GetParams().GetConsensus().vDeployments[Consensus::DEPLOYMENT_VAULT_ASSETS].bit, 18);
    BOOST_CHECK_EQUAL(VAULT_ASSETS_VERSION, 70032);
    // VD-2 escrow as balances, VD-3 interest from the reserve, VD-4 reserve locked while interest is positive, VD-9 lazy
    // settlement, VD-11 no top-up while nothing circulates: vault_operations_and_escrow, vault_interest_reserve_and_lock
    CVaultState st;
    st.strName = "^ACME";
    st.nTotal = 100 * COIN;
    st.nFund = 100 * COIN;
    st.nReserve = 10 * COIN;
    st.terms.nPeriod = 60;
    st.terms.nRate = 10000000; // 1% per period
    st.terms.interestScript = HolderB;
    st.nStart = 0;
    st.Settle(59); // VD-9: nothing moves before a boundary, and nothing is stored for an idle vault
    BOOST_CHECK_EQUAL(st.nFund, 100 * COIN);
    st.Settle(60); // VD-3: interest comes out of the reserve, never from new coins
    BOOST_CHECK_EQUAL(st.nFund, 101 * COIN);
    BOOST_CHECK_EQUAL(st.nReserve, 9 * COIN);
    // VD-5 period bounds, VD-6 rate bound
    std::string strError;
    CVaultTerms terms = st.terms;
    for (uint32_t nPeriod : {VAULT_MIN_PERIOD - 1, VAULT_MIN_PERIOD, VAULT_MAX_PERIOD, VAULT_MAX_PERIOD + 1}) {
        terms.nPeriod = nPeriod;
        BOOST_CHECK_EQUAL(terms.IsValid(strError), nPeriod >= 60 && nPeriod <= 525600);
    }
    terms.nPeriod = 60;
    for (int32_t nRate : {VAULT_MAX_RATE, VAULT_MAX_RATE + 1, -VAULT_MAX_RATE, -VAULT_MAX_RATE - 1}) {
        terms.nRate = nRate;
        BOOST_CHECK_EQUAL(terms.IsValid(strError), nRate >= -100000000 && nRate <= 100000000);
    }
    BOOST_CHECK_EQUAL(VAULT_MAX_RATE, VAULT_RATE_SCALE / 10);
    // VD-7 vote defaults: quorum 50% of eligible supply, threshold above 50% of yes + no
    BOOST_CHECK_EQUAL(VAULT_DEFAULT_QUORUM, 5000);
    BOOST_CHECK_EQUAL(VAULT_MIN_THRESHOLD, 5001);
    // VD-8 the four actions of section 9.1
    BOOST_CHECK_EQUAL((int)VAULT_ACTION_UNMELT, 1);
    BOOST_CHECK_EQUAL((int)VAULT_ACTION_ZERO_REMINT, 2);
    BOOST_CHECK_EQUAL((int)VAULT_ACTION_TERMS, 3);
    BOOST_CHECK_EQUAL((int)VAULT_ACTION_WITHDRAW, 4);
    // VD-10 burns: MINT as issuing the base type, remint as reissue, metadata only 1 coin
    BOOST_CHECK_EQUAL(GetBurnAmount(AssetType::ROOT), 500 * COIN);
    BOOST_CHECK_EQUAL(GetBurnAmount(AssetType::SUB), 100 * COIN);
    BOOST_CHECK_EQUAL(VAULT_REMINT_BURN, GetBurnAmount(AssetType::REISSUE));
    BOOST_CHECK_EQUAL(VAULT_METADATA_BURN, 1 * COIN);
    // VD-12: no aliases (feature_vault_assets.py checks the help and that mintasset is not a command)
    // VD-13: executing late, within 525,600 blocks after the vote ends
    BOOST_CHECK_EQUAL(VAULT_EXECUTE_EXPIRY, 525600);
    // VD-14: "^" first is a vault, "^" inside is the vote form; a vote token keeps it inside
    AssetType type;
    BOOST_CHECK(IsAssetNameValid("^ACME", type) && type == AssetType::VAULT);
    BOOST_CHECK(IsAssetNameValid("^ACME/BONDS", type) && type == AssetType::VAULT);
    BOOST_CHECK(IsAssetNameValid("ACME^VOTE", type) && type == AssetType::VOTE);
    BOOST_CHECK(!IsAssetNameValid("^ACME^VOTE", type));
    BOOST_CHECK(!IsAssetNameValid("^^ACME", type));
    SelectParams(CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_SUITE_END()
