// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Vote tokens (doc/vote-tokens.md): the shared vectors and the registry rules.

#include "assets/assets.h"
#include "assets/votetokens.h"
#include "base58.h"
#include "chainparams.h"
#include "coins.h"
#include "hash.h"
#include "script/standard.h"
#include "streams.h"
#include "test/data/vote_token_vectors.json.h"
#include "test/test_raven.h"
#include "utilstrencodings.h"

#include <boost/test/unit_test.hpp>
#include <univalue.h>

struct VoteTokenSetup : public BasicTestingSetup
{
    UniValue data;
    VoteTokenSetup() : BasicTestingSetup(CBaseChainParams::REGTEST)
    {
        std::string text(json_tests::vote_token_vectors, json_tests::vote_token_vectors + sizeof(json_tests::vote_token_vectors));
        BOOST_REQUIRE(data.read(text));
    }
};

static CScript HolderScript(const std::string& tag)
{
    std::vector<unsigned char> v(tag.begin(), tag.end());
    return GetScriptForDestination(CKeyID(Hash160(v.begin(), v.end())));
}

static CScript TransferScript(const CScript& base, const std::string& name, CAmount amount)
{
    CScript s = base;
    CAssetTransfer(name, amount).ConstructTransaction(s);
    return s;
}

static CVoteRecord Record(const std::string& name, const std::string& source, int nS, int nE, uint32_t num = 1, uint32_t den = 1, int units = 8, int options = 2)
{
    CVoteRecord r;
    r.reg.strName = name;
    r.reg.strSource = source;
    r.reg.nOptions = options;
    r.reg.nUnits = units;
    r.reg.nRatioNum = num;
    r.reg.nRatioDen = den;
    r.reg.nSnapshot = nS;
    r.reg.nEnd = nE;
    r.nRegHeight = nS;
    r.nSnapshotHeight = nS;
    r.vTally.assign(options, 0);
    return r;
}

static uint256 OutHash(int n)
{
    uint256 h;
    h.begin()[0] = (unsigned char)n;
    h.begin()[1] = (unsigned char)(n >> 8);
    h.begin()[31] = 0x77;
    return h;
}

/** Spends the given coins, pays the outputs */
static bool Process(CVoteRegistry& reg, const std::vector<Coin>& spent, const std::vector<CTxOut>& outs, int nHeight, CVoteBlockUndo& undo,
                    std::string& strError, bool fCheck = true, int nSeed = 1)
{
    CMutableTransaction mtx;
    for (size_t i = 0; i < spent.size(); i++)
        mtx.vin.push_back(CTxIn(COutPoint(OutHash(nSeed * 100 + i), 0)));
    mtx.vout = outs;
    CCoinsView dummy;
    CCoinsViewCache view(&dummy);
    CVoteCheckContext ctx{nullptr, &view, 1};
    return reg.ProcessTx(CTransaction(mtx), spent, nHeight, uint256(), 1, undo, fCheck ? &ctx : nullptr, strError);
}

BOOST_FIXTURE_TEST_SUITE(vote_token_tests, VoteTokenSetup)

BOOST_AUTO_TEST_CASE(payload_vectors)
{
    const UniValue& rows = data["payload_valid"];
    BOOST_REQUIRE(rows.size() >= 10);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        const std::vector<unsigned char> payload = ParseHex(row["payload"].get_str());
        CVoteTokenRegistration reg;
        std::string strError;
        BOOST_CHECK_MESSAGE(reg.DecodePayload(payload, strError), row["comment"].get_str() + ": " + strError);
        BOOST_CHECK(reg.EncodePayload() == payload);
        const UniValue& f = row["fields"];
        BOOST_CHECK_EQUAL(reg.strName, f["name"].get_str());
        BOOST_CHECK_EQUAL(reg.strSource, f["source"].get_str());
        BOOST_CHECK_EQUAL((int)reg.nOptions, f["options"].get_int());
        const CScript script = reg.RegistrationScript();
        BOOST_CHECK_EQUAL(HexStr(script.begin(), script.end()), row["script"].get_str());
        CVoteTokenRegistration fromScript;
        BOOST_CHECK(VoteTokenRegistrationFromScript(script, fromScript));
        BOOST_CHECK(IsVoteTokenRegistrationAttempt(script));
        // A push that isn't minimal is no registration
        if (payload.size() <= 75) {
            CScript loose;
            loose.push_back(OP_RETURN);
            loose.push_back(OP_PUSHDATA1);
            loose.push_back((unsigned char)payload.size());
            loose.insert(loose.end(), payload.begin(), payload.end());
            BOOST_CHECK(IsVoteTokenRegistrationAttempt(loose));
            BOOST_CHECK(!VoteTokenRegistrationFromScript(loose, fromScript));
        }
    }
    const UniValue& bad = data["payload_invalid"];
    BOOST_REQUIRE(bad.size() >= 20);
    for (size_t i = 0; i < bad.size(); i++) {
        CVoteTokenRegistration reg;
        std::string strError;
        BOOST_CHECK_MESSAGE(!reg.DecodePayload(ParseHex(bad[i]["payload"].get_str()), strError), bad[i]["comment"].get_str());
        BOOST_CHECK_MESSAGE(strError == bad[i]["reject"].get_str(), bad[i]["comment"].get_str() + ": " + strError + " != " + bad[i]["reject"].get_str());
        BOOST_CHECK(reg.IsNull());
    }
}

BOOST_AUTO_TEST_CASE(tally_and_burn_vectors)
{
    const UniValue& rows = data["tally"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const CScript s = VoteTokenTallyScript(rows[i]["name"].get_str(), rows[i]["option"].get_int());
        BOOST_CHECK_EQUAL(HexStr(s.begin(), s.end()), rows[i]["script"].get_str());
    }
    BOOST_CHECK_EQUAL(GetParams().IssueVoteTokenBurnAddress(), data["burn_addresses"]["test"].get_str());
    BOOST_CHECK(GetParams().IsBurnAddress(data["burn_addresses"]["test"].get_str()));
    SelectParams(CBaseChainParams::MAIN);
    BOOST_CHECK_EQUAL(GetParams().IssueVoteTokenBurnAddress(), data["burn_addresses"]["rvn"].get_str());
    BOOST_CHECK(IsValidDestination(DecodeDestination(data["burn_addresses"]["rvn"].get_str())));
    SelectParams(CBaseChainParams::REGTEST);
}

BOOST_AUTO_TEST_CASE(rights_vectors)
{
    const UniValue& rows = data["rights"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& r = rows[i];
        BOOST_CHECK_EQUAL(VoteTokenRightsValue(r["credited"].get_int64(), r["num"].get_int64(), r["den"].get_int64(), r["units"].get_int()),
                          r["value"].get_int64());
    }
}

BOOST_AUTO_TEST_CASE(claim_vectors)
{
    const UniValue& rows = data["claims"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        CVoteRegistry reg;
        reg.mapVotes["ACME^X"] = Record("ACME^X", "ACME", 100, 1000, row["num"].get_int64(), row["den"].get_int64(), row["units"].get_int());
        reg.RebuildIndex();
        const UniValue& rights = row["rights"];
        for (const std::string& key : rights.getKeys()) {
            const CScript h = HolderScript(key);
            CVoteRight right;
            right.nCredited = rights[key]["credited"].get_int64();
            right.nClaimed = rights[key]["claimed"].get_int64();
            reg.mapRights[VoteRightKey("ACME^X", std::vector<unsigned char>(h.begin(), h.end()))] = right;
        }
        const CVoteRegistry before = reg;
        std::vector<Coin> spent;
        for (size_t j = 0; j < row["inputs"].size(); j++)
            spent.push_back(Coin(CTxOut(COIN, HolderScript(row["inputs"][j].get_str())), 50, false));
        std::vector<CTxOut> outs{CTxOut(0, TransferScript(HolderScript("dest"), "ACME^X", row["minted"].get_int64()))};
        CVoteBlockUndo undo;
        std::string strError;
        reg.BeginUndo();
        const bool fOk = Process(reg, spent, outs, 500, undo, strError);
        const std::string comment = row["comment"].get_str();
        if (row.exists("reject")) {
            BOOST_CHECK_MESSAGE(!fOk && strError == row["reject"].get_str(), comment + ": " + strError);
        } else {
            BOOST_CHECK_MESSAGE(fOk, comment + ": " + strError);
            const UniValue& after = row["after"];
            for (const std::string& key : after.getKeys())
                BOOST_CHECK_EQUAL(reg.GetRight("ACME^X", HolderScript(key)).nClaimed, after[key]["claimed"].get_int64());
            BOOST_CHECK_EQUAL(reg.mapVotes["ACME^X"].nMinted, row["minted"].get_int64());
            BOOST_CHECK_EQUAL(reg.mapVotes["ACME^X"].nLiveCoins, 1U);
        }
        // Undo gives back exactly the state before
        reg.ApplyUndo(undo);
        BOOST_CHECK(VoteTokenDigestLines(reg) == VoteTokenDigestLines(before));
        BOOST_CHECK(reg.mapCoins.size() == before.mapCoins.size());
    }
}

BOOST_AUTO_TEST_CASE(credit_rule)
{
    // VC-1: a source coin created at or before S and spent in (S, E] credits its holder
    CVoteRegistry reg;
    reg.mapVotes["ACME^X"] = Record("ACME^X", "ACME", 100, 200);
    reg.mapVotes["ART^Y"] = Record("ART^Y", "ART#", 100, 200);
    reg.RebuildIndex();
    const CScript a = HolderScript("a"), b = HolderScript("b");
    struct Case { int nCoinHeight; int nSpendHeight; const char* name; CAmount amount; bool fCredit; const char* vote; };
    const Case cases[] = {
        {100, 101, "ACME", 5 * COIN, true, "ACME^X"},     // created at S, spent right after
        {99, 200, "ACME", 5 * COIN, true, "ACME^X"},      // spent at E
        {101, 150, "ACME", 5 * COIN, false, "ACME^X"},    // created after S
        {50, 100, "ACME", 5 * COIN, false, "ACME^X"},     // spent at S: before the window
        {50, 201, "ACME", 5 * COIN, false, "ACME^X"},     // spent after E
        {50, 150, "ACMEX", 5 * COIN, false, "ACME^X"},    // another asset
        {50, 150, "ACME/SUB", 5 * COIN, false, "ACME^X"}, // a sub-asset is no part of ACME
        {50, 150, "ART#ONE", COIN, true, "ART^Y"},        // a unique of ART
        {50, 150, "ART", 5 * COIN, false, "ART^Y"},       // ART itself isn't one of its uniques
    };
    int n = 0;
    for (const Case& c : cases) {
        CVoteRegistry r = reg;
        r.BeginUndo();
        CVoteBlockUndo undo;
        std::string strError;
        std::vector<Coin> spent{Coin(CTxOut(0, TransferScript(a, c.name, c.amount)), c.nCoinHeight, false)};
        std::vector<CTxOut> outs{CTxOut(0, TransferScript(b, c.name, c.amount))};
        BOOST_CHECK(Process(r, spent, outs, c.nSpendHeight, undo, strError, true, ++n));
        BOOST_CHECK_MESSAGE(r.GetRight(c.vote, a).nCredited == (c.fCredit ? c.amount : 0), "case " + std::to_string(n));
        BOOST_CHECK_EQUAL(r.GetRight(c.vote, b).nCredited, 0);
        BOOST_CHECK_EQUAL(r.mapVotes[c.vote].nCredited, c.fCredit ? c.amount : 0);
    }

    // Spend a snapshot coin and claim it in one transaction (VC-4), straight to a tally address (VT-4)
    CVoteRegistry r = reg;
    r.BeginUndo();
    CVoteBlockUndo undo;
    std::string strError;
    std::vector<Coin> spent{Coin(CTxOut(0, TransferScript(a, "ACME", 5 * COIN)), 80, false)};
    const CScript tally = VoteTokenTallyScript("ACME^X", 1);
    std::vector<CTxOut> outs{CTxOut(0, TransferScript(a, "ACME", 5 * COIN)), CTxOut(0, TransferScript(tally, "ACME^X", 5 * COIN))};
    BOOST_CHECK_MESSAGE(Process(r, spent, outs, 150, undo, strError), strError);
    BOOST_CHECK_EQUAL(r.mapVotes["ACME^X"].vTally[1], 5 * COIN);
    BOOST_CHECK_EQUAL(r.GetRight("ACME^X", a).nClaimed, 5 * COIN);
    // The re-created coin is newer than S: spending it again earns nothing, and a second claim fails
    CVoteBlockUndo undo2;
    std::vector<Coin> spent2{Coin(CTxOut(0, TransferScript(a, "ACME", 5 * COIN)), 150, false)};
    std::vector<CTxOut> outs2{CTxOut(0, TransferScript(a, "ACME", 5 * COIN)), CTxOut(0, TransferScript(a, "ACME^X", COIN))};
    r.BeginUndo();
    BOOST_CHECK(!Process(r, spent2, outs2, 151, undo2, strError, true, 7));
    BOOST_CHECK_EQUAL(strError, "bad-vote-claim-exceeds-rights");
    r.ApplyUndo(undo2);

    // Claims outside the window, and moves after E
    CVoteRegistry r2 = reg;
    r2.mapRights[VoteRightKey("ACME^X", std::vector<unsigned char>(a.begin(), a.end()))].nCredited = 5 * COIN;
    r2.BeginUndo();
    CVoteBlockUndo undo3;
    std::vector<Coin> spent3{Coin(CTxOut(COIN, a), 10, false)};
    std::vector<CTxOut> outs3{CTxOut(0, TransferScript(a, "ACME^X", COIN))};
    BOOST_CHECK(!Process(r2, spent3, outs3, 201, undo3, strError, true, 8));
    BOOST_CHECK_EQUAL(strError, "bad-vote-expired");
    r2.ApplyUndo(undo3);
    r2.BeginUndo();
    BOOST_CHECK(!Process(r2, spent3, outs3, 100, undo3, strError, true, 9));
    BOOST_CHECK_EQUAL(strError, "bad-vote-claim-window");
    r2.ApplyUndo(undo3);
    std::vector<Coin> spent4{Coin(CTxOut(0, TransferScript(a, "ACME^X", COIN)), 150, false)};
    std::vector<CTxOut> outs4{CTxOut(0, TransferScript(b, "ACME^X", COIN))};
    r2.BeginUndo();
    BOOST_CHECK(!Process(r2, spent4, outs4, 201, undo3, strError, true, 10));
    BOOST_CHECK_EQUAL(strError, "bad-vote-expired");
}

BOOST_AUTO_TEST_CASE(holder_forms)
{
    uint160 h;
    h.begin()[0] = 1;
    const CScript k = GetScriptForDestination(CKeyID(h)), s = GetScriptForDestination(CScriptID(h));
    CScript a;
    a << OP_DUP << OP_HASH160 << std::vector<unsigned char>(h.begin(), h.end()) << OP_EQUAL << OP_NIP;
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(1, k), 1, false), true) == k);
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(1, s), 1, false), true) == s);
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(1, a), 1, false), true) == a);
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(0, TransferScript(k, "ACME", COIN)), 1, false), true) == k);
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(0, TransferScript(s, "ACME", COIN)), 1, false), true) == s);
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(0, TransferScript(a, "ACME", COIN)), 1, false), true) == a);
    // Before assets_v2 a P2AH-shaped asset coin belongs to the key hash with the same bytes
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(0, TransferScript(a, "ACME", COIN)), 1, false), false) == k);
    CScript p2pk;
    p2pk << std::vector<unsigned char>(33, 2) << OP_CHECKSIG;
    BOOST_CHECK(VoteTokenHolder(Coin(CTxOut(1, p2pk), 1, false), true).empty());
}

BOOST_AUTO_TEST_CASE(pruning)
{
    // VT-7: from E + 61, 1,000 entries per block, coins first, names in order; undo puts everything back
    CVoteRegistry reg;
    reg.mapVotes["AAA^X"] = Record("AAA^X", "AAA", 100, 200);
    reg.mapVotes["BBB^X"] = Record("BBB^X", "BBB", 100, 200);
    reg.RebuildIndex();
    for (int i = 0; i < 700; i++) {
        reg.mapCoins[VoteCoinKey("AAA^X", COutPoint(OutHash(i), 0))] = Coin(CTxOut(0, TransferScript(HolderScript("a"), "AAA^X", COIN)), 150, false);
        reg.mapCoins[VoteCoinKey("BBB^X", COutPoint(OutHash(i), 1))] = Coin(CTxOut(0, TransferScript(HolderScript("a"), "BBB^X", COIN)), 150, false);
    }
    for (int i = 0; i < 400; i++) {
        const CScript h = HolderScript("h" + std::to_string(i));
        reg.mapRights[VoteRightKey("AAA^X", std::vector<unsigned char>(h.begin(), h.end()))].nCredited = COIN;
    }
    reg.mapVotes["AAA^X"].nLiveCoins = 700;
    reg.mapVotes["BBB^X"].nLiveCoins = 700;
    const std::vector<std::string> digest0 = VoteTokenDigestLines(reg);
    // Digest prefixes: U (votes) and X (rights) only; W and H are the vault assets' lines (impact matrix G8)
    BOOST_CHECK(!digest0.empty());
    for (const std::string& line : digest0)
        BOOST_CHECK_MESSAGE(line.compare(0, 2, "U|") == 0 || line.compare(0, 2, "X|") == 0, line);

    CVoteBlockUndo undo;
    reg.BeginUndo();
    reg.PruneAtEndOfBlock(260, undo); // E + 60: not yet
    BOOST_CHECK(undo.IsEmpty());
    reg.PruneAtEndOfBlock(261, undo);
    BOOST_CHECK_EQUAL(undo.vPruned.size(), 700U);           // all of AAA's coins
    BOOST_CHECK_EQUAL(reg.mapVotes["AAA^X"].nLiveCoins, 0U);
    BOOST_CHECK(!reg.mapVotes["AAA^X"].fPruned);             // 300 of its 400 rights rows are gone, 100 left
    BOOST_CHECK_EQUAL(reg.mapRights.size(), 100U);
    BOOST_CHECK_EQUAL(reg.mapVotes["BBB^X"].nLiveCoins, 700U);
    BOOST_CHECK(undo.vPruned.front().outpoint < undo.vPruned.back().outpoint);
    reg.ApplyUndo(undo);
    BOOST_CHECK(VoteTokenDigestLines(reg) == digest0);
    BOOST_CHECK_EQUAL(reg.mapCoins.size(), 1400U);

    // Run to the end
    int nBlocks = 0;
    for (int h = 261; h < 300; h++) {
        CVoteBlockUndo u;
        reg.BeginUndo();
        reg.PruneAtEndOfBlock(h, u);
        BOOST_CHECK(u.vPruned.size() + u.vRights.size() <= (size_t)VOTE_TOKEN_PRUNE_PER_BLOCK + 0);
        if (!u.IsEmpty())
            nBlocks++;
        if (reg.mapVotes["AAA^X"].fPruned && reg.mapVotes["BBB^X"].fPruned)
            break;
    }
    BOOST_CHECK(reg.mapCoins.empty());
    BOOST_CHECK(reg.mapRights.empty());
    BOOST_CHECK_EQUAL(nBlocks, 2); // 1,800 entries
    BOOST_CHECK(!reg.HasWork(400));
}

BOOST_AUTO_TEST_CASE(registry_serialisation)
{
    CVoteRecord r = Record("ACME^X", "ACME", 100, 200, 3, 2, 4, 3);
    r.reg.strHash = std::string(34, 'x');
    r.vTally = {1, 2, 3};
    r.nMinted = 6;
    CDataStream ss(SER_DISK, 0);
    ss << r;
    CVoteRecord r2;
    ss >> r2;
    BOOST_CHECK(r2.reg.EncodePayload() == r.reg.EncodePayload());
    BOOST_CHECK(r2.vTally == r.vTally);
    BOOST_CHECK_EQUAL(r2.nMinted, 6);

    CVoteBlockUndo undo;
    CVoteBlockUndo::PrunedCoin p;
    p.outpoint = COutPoint(OutHash(3), 2);
    p.coin = Coin(CTxOut(0, TransferScript(HolderScript("a"), "ACME^X", COIN)), 150, false);
    undo.vPruned.push_back(p);
    CVoteBlockUndo::CoinEntry added; // a coin the block created: nothing to restore, and no Coin to write
    added.strName = "ACME^X";
    added.outpoint = COutPoint(OutHash(4), 0);
    added.fExisted = false;
    undo.vCoins.push_back(added);
    undo.vCoins.push_back(CVoteBlockUndo::CoinEntry{"ACME^X", p.outpoint, true, p.coin});
    CDataStream ss2(SER_DISK, 0);
    ss2 << undo;
    CVoteBlockUndo undo2;
    ss2 >> undo2;
    BOOST_REQUIRE_EQUAL(undo2.vPruned.size(), 1U);
    BOOST_CHECK(undo2.vPruned[0].coin.out == p.coin.out);
    BOOST_CHECK_EQUAL(undo2.vPruned[0].coin.nHeight, 150U);
    BOOST_REQUIRE_EQUAL(undo2.vCoins.size(), 2U);
    BOOST_CHECK(!undo2.vCoins[0].fExisted && undo2.vCoins[1].fExisted);
    BOOST_CHECK(undo2.vCoins[1].coin.out == p.coin.out);
}

BOOST_AUTO_TEST_CASE(signature_rule_trigger)
{
    // VC-8 is triggered by any output that carries a vote token, and by nothing else
    CMutableTransaction mtx;
    mtx.vout.push_back(CTxOut(0, TransferScript(HolderScript("a"), "ACME", COIN)));
    BOOST_CHECK(!TxHasVoteTokenOutput(CTransaction(mtx), true));
    mtx.vout.push_back(CTxOut(0, TransferScript(HolderScript("a"), "ACME^X", COIN)));
    BOOST_CHECK(TxHasVoteTokenOutput(CTransaction(mtx), true));
}

BOOST_AUTO_TEST_SUITE_END()
