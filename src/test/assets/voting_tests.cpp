// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/voting.h"

#include "base58.h"
#include "key.h"
#include "test/data/asset_vote_vectors.json.h"
#include "test/test_raven.h"
#include "utilstrencodings.h"
#include "validation.h"

#include <boost/test/unit_test.hpp>
#include <univalue.h>

using namespace voting;

static const std::string CHAIN = "rvn";

struct VotingSetup : public BasicTestingSetup
{
    UniValue data;

    VotingSetup() : BasicTestingSetup(CBaseChainParams::REGTEST)
    {
        std::string text(json_tests::asset_vote_vectors, json_tests::asset_vote_vectors + sizeof(json_tests::asset_vote_vectors));
        BOOST_REQUIRE(data.read(text));
    }

    uint256 Hash(const char* name) { return uint256S(data[name].get_str()); }
};

static CScript ToScript(const UniValue& hex)
{
    std::vector<unsigned char> vch = ParseHex(hex.get_str());
    return CScript(vch.begin(), vch.end());
}

static Proposal ToProposal(const UniValue& value)
{
    Proposal proposal;
    if (value.exists("version"))
        proposal.nVersion = value["version"].get_int();
    proposal.strAsset = value["asset_name"].get_str();
    proposal.nOptions = value["options"].get_int();
    proposal.fApproval = value["method"].get_str() == "approval";
    proposal.fSignedBallots = value["ballots"].get_str() == "signed";
    proposal.nSnapshotHeight = value["snapshot_height"].get_int();
    proposal.nEndHeight = value["end_height"].get_int();
    proposal.nQuorum = value["quorum"].get_int();
    proposal.nThreshold = value["threshold"].get_int();
    proposal.vchDocHash = ParseHex(value["document_hash"].get_str());
    return proposal;
}

BOOST_FIXTURE_TEST_SUITE(voting_tests, VotingSetup)

BOOST_AUTO_TEST_CASE(payload_vectors)
{
    const UniValue& rows = data["payloads"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        const std::string strName = row["name"].get_str();
        CScript script = ToScript(row["script"]);
        std::vector<unsigned char> payload;
        Proposal proposal;
        Ballot ballot;
        std::string strError;
        bool fPayload = GetVotePayload(script, payload);
        bool fProposal = fPayload && DecodeProposal(payload, proposal, strError);
        bool fBallot = fPayload && DecodeBallot(payload, ballot, strError);
        BOOST_CHECK_MESSAGE(fProposal == !row["proposal"].isNull(), strName + " " + strError);
        BOOST_CHECK_MESSAGE(fBallot == !row["ballot"].isNull(), strName);
        if (fProposal) {
            BOOST_CHECK(EncodeProposal(proposal) == payload);
            BOOST_CHECK(EncodeProposal(ToProposal(row["proposal"])) == payload);
            BOOST_CHECK_EQUAL((int)proposal.nVersion, row["proposal"].exists("version") ? row["proposal"]["version"].get_int() : 1);
            BOOST_CHECK(GetVoteScript(payload) == script);
        }
        if (fBallot) {
            BOOST_CHECK(EncodeBallot(ballot) == payload);
            BOOST_CHECK_EQUAL((int)ballot.nVersion, row["ballot"].exists("version") ? row["ballot"]["version"].get_int() : 1);
            BOOST_CHECK_EQUAL(ballot.proposal.GetHex(), row["ballot"]["proposal"].get_str());
            BOOST_CHECK_EQUAL(HexStr(ballot.vchSnapshot), row["ballot"]["snapshot_tag"].get_str());
            BOOST_CHECK_EQUAL(ballot.nChoice, row["ballot"]["choice"].get_int());
            BOOST_CHECK(ballot.vchSnapshot == SnapshotTag(Hash("snapshot")));
        }
    }
}

BOOST_AUTO_TEST_CASE(script_vectors)
{
    const UniValue& rows = data["scripts"][CHAIN];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        const std::string strName = row["name"].get_str();
        CScript script = ToScript(row["script"]);
        // The output was made in a block with assets_v2
        const bool fAssetsV2 = row.exists("assets_v2") && row["assets_v2"].get_bool();
        // The payload version of the vote that reads it
        const unsigned char nVersion = row.exists("version") ? row["version"].get_int() : 1;
        Holder holder = GetScriptHolder(script, fAssetsV2, nVersion);
        BOOST_CHECK_MESSAGE((holder.type == Holder::OTHER) == row["holder"].isNull(), strName);
        if (!row["holder"].isNull())
            BOOST_CHECK_EQUAL(holder.ToString(), row["holder"].get_str());
        std::string strAsset;
        CAmount nAmount = 0;
        Holder assetHolder;
        bool fAsset = GetAssetFromScript(script, fAssetsV2, nVersion, assetHolder, strAsset, nAmount);
        BOOST_CHECK_MESSAGE(fAsset == !row["asset"].isNull(), strName);
        if (fAsset) {
            BOOST_CHECK_EQUAL(strAsset, row["asset"].get_str());
            BOOST_CHECK_EQUAL(nAmount, row["amount"].get_int64());
            BOOST_CHECK(assetHolder == holder);
        }
    }
}

BOOST_AUTO_TEST_CASE(input_vectors)
{
    const UniValue& rows = data["inputs"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        CTxIn txin;
        txin.scriptSig = ToScript(row["scriptSig"]);
        for (size_t j = 0; j < row["witness"].size(); j++)
            txin.scriptWitness.stack.push_back(ParseHex(row["witness"][j].get_str()));
        BOOST_CHECK_MESSAGE(IsInputSignedAll(txin) == row["signed"].get_bool(), row["name"].get_str());
    }
}

BOOST_AUTO_TEST_CASE(freeze_vectors)
{
    const UniValue& rows = data["freezes"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        const std::string strName = row["name"].get_str();
        FreezeChange change;
        bool fFreeze = GetFreezeFromScript(ToScript(row["script"]), row.exists("assets_v2") && row["assets_v2"].get_bool(), change);
        BOOST_CHECK_MESSAGE(fFreeze == !row["asset"].isNull(), strName);
        if (!fFreeze)
            continue;
        BOOST_CHECK_EQUAL(change.strAsset, row["asset"].get_str());
        BOOST_CHECK_EQUAL(change.fFreeze, row["freeze"].get_bool());
        BOOST_CHECK_EQUAL(change.holder.type == Holder::OTHER, row["holder"].isNull());
        if (!row["holder"].isNull())
            BOOST_CHECK_EQUAL(change.holder.ToString(), row["holder"].get_str());
    }
}

BOOST_AUTO_TEST_CASE(freeze_history)
{
    // From the last state back to the first, as a node does it
    const UniValue& blocks = data["freeze_history"];
    BOOST_REQUIRE(blocks.size() > 0);
    auto stateAt = [&](size_t i) {
        FreezeState state;
        state.fGlobal = blocks[i]["global"].get_bool();
        for (size_t j = 0; j < blocks[i]["frozen"].size(); j++) {
            Holder holder;
            BOOST_CHECK(Holder::FromAddress(blocks[i]["frozen"][j].get_str(), holder));
            state.holders.insert(holder);
        }
        return state;
    };
    auto changesOf = [&](size_t i) {
        std::vector<FreezeChange> changes;
        for (size_t j = 0; j < blocks[i]["changes"].size(); j++) {
            FreezeChange change;
            if (!blocks[i]["changes"][j][0].isNull())
                BOOST_CHECK(Holder::FromAddress(blocks[i]["changes"][j][0].get_str(), change.holder));
            change.fFreeze = blocks[i]["changes"][j][1].get_bool();
            changes.push_back(change);
        }
        return changes;
    };
    FreezeState state = stateAt(blocks.size() - 1);
    std::string strError;
    for (size_t i = blocks.size() - 1; i > 0; i--) {
        BOOST_CHECK(state.UndoBlock(changesOf(i), strError));
        FreezeState expected = stateAt(i - 1);
        BOOST_CHECK(state.holders == expected.holders);
        BOOST_CHECK_EQUAL(state.fGlobal, expected.fGlobal);
    }
    BOOST_CHECK(state.UndoBlock(changesOf(0), strError));
    BOOST_CHECK(state.holders.empty() && !state.fGlobal);

    // What can't have happened is refused, not guessed at
    FreezeChange freeze;
    freeze.holder = Holder(Holder::KEY, uint160());
    freeze.fFreeze = true;
    FreezeChange unfreeze = freeze;
    unfreeze.fFreeze = false;
    BOOST_CHECK(!state.UndoBlock({freeze}, strError));
    state.holders.insert(freeze.holder);
    BOOST_CHECK(!state.UndoBlock({unfreeze}, strError));
    BOOST_CHECK(!state.UndoBlock({freeze, unfreeze}, strError));
    BOOST_CHECK_EQUAL(state.holders.size(), 1U);
    BOOST_CHECK(state.UndoBlock({freeze, freeze}, strError));
    BOOST_CHECK(state.holders.empty());
}

BOOST_AUTO_TEST_CASE(signed_ballot_vectors)
{
    BOOST_CHECK_EQUAL(GetBallotMessage(Hash("txid"), Hash("snapshot"), data["signed"][CHAIN][0]["ballot"]["address"].get_str(), 1, 7), data["message"].get_str());
    const UniValue& rows = data["signed"][CHAIN];
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        const UniValue& value = row["ballot"];
        SignedBallot ballot;
        ballot.strAddress = value["address"].get_str();
        ballot.nChoice = value["choice"].get_int();
        ballot.nSequence = value["sequence"].get_int();
        for (size_t j = 0; j < value["signatures"].size(); j++)
            ballot.vSignatures.push_back(value["signatures"][j].get_str());
        if (value.exists("redeem_script"))
            ballot.vchRedeemScript = ParseHex(value["redeem_script"].get_str());
        Holder holder;
        std::string strError;
        bool fValid = VerifySignedBallot(ballot, Hash("txid"), Hash("snapshot"), holder, strError);
        BOOST_CHECK_EQUAL(fValid, row["error"].isNull());
        BOOST_CHECK_MESSAGE(fValid || strError == row["error"].get_str(), row["name"].get_str() + ": " + strError);
    }
    // A signature for the other chain is good for nothing here
    const UniValue& other = data["signed"][CHAIN == "rvn" ? "evr" : "rvn"][0]["ballot"];
    SignedBallot ballot;
    ballot.strAddress = other["address"].get_str();
    ballot.nChoice = other["choice"].get_int();
    ballot.nSequence = other["sequence"].get_int();
    ballot.vSignatures.push_back(other["signatures"][0].get_str());
    Holder holder;
    std::string strError;
    BOOST_CHECK(!VerifySignedBallot(ballot, Hash("txid"), Hash("snapshot"), holder, strError));
    BOOST_CHECK_EQUAL(strError, "bad-signature");
}

BOOST_AUTO_TEST_CASE(tally_vectors)
{
    const UniValue& rows = data["tallies"];
    BOOST_REQUIRE(rows.size() > 0);
    for (size_t i = 0; i < rows.size(); i++) {
        const UniValue& row = rows[i];
        ProposalRecord record;
        record.txid = Hash("txid");
        record.hashBlock = Hash("block");
        record.nHeight = row["height"].get_int();
        record.proposal = ToProposal(row["proposal"]);
        std::string strError;
        BOOST_CHECK(record.proposal.IsValid(strError));
        BOOST_CHECK(record.IsInWindow(strError));
        Snapshot snapshot;
        snapshot.nHeight = record.proposal.nSnapshotHeight;
        snapshot.hashBlock = Hash("snapshot");
        for (size_t j = 0; j < row["holders"].size(); j++) {
            Holder holder;
            Holder::FromAddress(row["holders"][j][0].get_str(), holder);
            snapshot.holders[holder] = row["holders"][j][1].get_int64();
        }
        for (size_t j = 0; j < row["frozen"].size(); j++) {
            Holder holder;
            BOOST_CHECK(Holder::FromAddress(row["frozen"][j].get_str(), holder));
            snapshot.freezes.holders.insert(holder);
        }
        snapshot.freezes.fGlobal = row["global_freeze"].get_bool();
        snapshot.Finish();
        std::vector<CountedVote> votes;
        for (size_t j = 0; j < row["votes"].size(); j++) {
            CountedVote vote;
            BOOST_CHECK(Holder::FromAddress(row["votes"][j][0].get_str(), vote.holder));
            vote.nChoice = row["votes"][j][1].get_int();
            vote.strId = row["votes"][j][2].get_str();
            votes.push_back(vote);
        }
        Tally tally = CountVotes(record.proposal, snapshot, votes);
        for (size_t j = 0; j < votes.size(); j++)
            BOOST_CHECK_EQUAL(tally.vVotes[j].strStatus, row["status"][j].get_str());
        std::string strText = GetTallyText(data["genesis"].get_str(), record, snapshot, tally);
        BOOST_CHECK_EQUAL(strText, row["text"].get_str());
        BOOST_CHECK_EQUAL(HexStr(GetTallyHash(strText)), row["hash"].get_str());
    }
}

BOOST_AUTO_TEST_CASE(choices_and_names)
{
    Proposal proposal;
    proposal.nOptions = 3;
    BOOST_CHECK(proposal.IsChoiceValid(0));
    BOOST_CHECK(proposal.IsChoiceValid(2));
    BOOST_CHECK(!proposal.IsChoiceValid(3));
    BOOST_CHECK(proposal.IsChoiceValid(CHOICE_ABSTAIN));
    BOOST_CHECK(!proposal.Approves(CHOICE_ABSTAIN, 0));
    proposal.fApproval = true;
    BOOST_CHECK(proposal.IsChoiceValid(0));
    BOOST_CHECK(proposal.IsChoiceValid(7));
    BOOST_CHECK(!proposal.IsChoiceValid(8));
    BOOST_CHECK(!proposal.IsChoiceValid(CHOICE_ABSTAIN));
    proposal.nOptions = 16;
    BOOST_CHECK(proposal.IsChoiceValid(0xffff));
    BOOST_CHECK(proposal.Approves(0xffff, 15));

    for (const char* name : {"ABC", "ABC/SUB", "$ABC", "#ABC", "#ABC/#DEF", "ABC#", "ABC/SUB#"})
        BOOST_CHECK_MESSAGE(IsVotableAsset(name), name);
    for (const char* name : {"", "#", "AB", "ABC!", "ABC#TAG", "ABC~CHAN", "ABC^VOTE", "$ABC#", "#ABC#", "abc", "ABC##"})
        BOOST_CHECK_MESSAGE(!IsVotableAsset(name), name);
    BOOST_CHECK(MatchesAsset("ABC", "ABC"));
    BOOST_CHECK(!MatchesAsset("ABC", "ABC!"));
    BOOST_CHECK(!MatchesAsset("ABC", "ABC/SUB"));
    BOOST_CHECK(MatchesAsset("ABC#", "ABC#1"));
    BOOST_CHECK(!MatchesAsset("ABC#", "ABC#"));
    BOOST_CHECK(!MatchesAsset("ABC#", "ABC/SUB#1"));
    BOOST_CHECK(!MatchesAsset("ABC#", "ABCD#1"));
}

BOOST_AUTO_TEST_CASE(windows)
{
    std::string strError;
    ProposalRecord record;
    record.nHeight = 1000;
    record.proposal.strAsset = "ABC";
    record.proposal.nSnapshotHeight = 900;
    record.proposal.nEndHeight = 1060;
    BOOST_CHECK_EQUAL(record.GetFirstHeight(), 1060);
    BOOST_CHECK(record.IsInWindow(strError));
    record.proposal.nEndHeight = 1059;
    BOOST_CHECK(!record.IsInWindow(strError));
    record.proposal.nSnapshotHeight = 1100; // snapshot after the proposal
    record.proposal.nEndHeight = 1160;
    BOOST_CHECK_EQUAL(record.GetFirstHeight(), 1160);
    BOOST_CHECK(record.IsInWindow(strError));
    record.proposal.nEndHeight = 1160 + MAX_VOTE_SPAN;
    BOOST_CHECK(record.IsInWindow(strError));
    record.proposal.nEndHeight++;
    BOOST_CHECK(!record.IsInWindow(strError));
    record.proposal.nSnapshotHeight = 0x7ffffffe;
    record.proposal.nEndHeight = 0x7fffffff;
    BOOST_CHECK(record.proposal.IsValid(strError));
    BOOST_CHECK(!record.IsInWindow(strError));
}

BOOST_AUTO_TEST_CASE(signing_holders)
{
    CKey key1, key2;
    key1.MakeNewKey(true);
    key2.MakeNewKey(true);
    std::vector<SpentOutput> prevouts = {
        SpentOutput(CTxOut(1, GetScriptForDestination(key1.GetPubKey().GetID())), false),
        SpentOutput(CTxOut(1, GetScriptForDestination(key2.GetPubKey().GetID())), true),
        SpentOutput(CTxOut(1, GetScriptForRawPubKey(key1.GetPubKey())), false)};
    CMutableTransaction tx;
    tx.vin.resize(3);
    auto sign = [&](const CKey& key, int n, int nHashType) {
        std::vector<unsigned char> sig;
        BOOST_CHECK(key.Sign(SignatureHash(prevouts[n].out.scriptPubKey, tx, n, nHashType, 0, SIGVERSION_BASE), sig));
        sig.push_back(nHashType);
        tx.vin[n].scriptSig = CScript() << sig << ToByteVector(key.GetPubKey());
    };
    sign(key1, 0, SIGHASH_ALL);
    sign(key2, 1, SIGHASH_SINGLE | SIGHASH_ANYONECANPAY);
    // An offer signed SINGLE|ANYONECANPAY must not vote for its maker, whoever completes it
    std::set<Holder> holders = GetSigningHolders(tx, prevouts, PAYLOAD_VERSION);
    BOOST_CHECK_EQUAL(holders.size(), 1U);
    BOOST_CHECK(holders.count(Holder(Holder::KEY, key1.GetPubKey().GetID())));
    sign(key2, 1, SIGHASH_ALL);
    BOOST_CHECK_EQUAL(GetSigningHolders(tx, prevouts, PAYLOAD_VERSION).size(), 2U);
}

BOOST_AUTO_TEST_CASE(token_controlled_inputs)
{
    // A token-controlled input has no signature. In a vote of version 2 it is the ballot of its address, if the
    // output was made with assets_v2; the other inputs vote as before.
    CKey key;
    key.MakeNewKey(true);
    const uint160 hash = Hash160(std::vector<unsigned char>{1, 1, 4, 'A', 'B', 'C', '!'});
    const CScript p2ah = CScript() << OP_DUP << OP_HASH160 << ToByteVector(hash) << OP_EQUAL << OP_NIP;
    std::vector<SpentOutput> prevouts = {
        SpentOutput(CTxOut(1, p2ah), true),
        SpentOutput(CTxOut(1, GetScriptForDestination(key.GetPubKey().GetID())), true)};
    CMutableTransaction tx;
    tx.vin.resize(2);
    tx.vin[0].scriptSig = CScript() << std::vector<unsigned char>{1, 1, 4, 'A', 'B', 'C', '!'};
    std::vector<unsigned char> sig;
    BOOST_CHECK(key.Sign(SignatureHash(prevouts[1].out.scriptPubKey, tx, 1, SIGHASH_ALL, 0, SIGVERSION_BASE), sig));
    sig.push_back(SIGHASH_ALL);
    tx.vin[1].scriptSig = CScript() << sig << ToByteVector(key.GetPubKey());

    const Holder controlled(Holder::AUTH, hash);
    const Holder signer(Holder::KEY, key.GetPubKey().GetID());
    std::set<Holder> holders = GetSigningHolders(tx, prevouts, PAYLOAD_VERSION_TOKEN_CONTROLLED);
    BOOST_CHECK(holders == std::set<Holder>({controlled, signer}));
    BOOST_CHECK(GetSigningHolders(tx, prevouts, PAYLOAD_VERSION) == std::set<Holder>({signer}));
    // The same bytes from before assets_v2 are nobody's
    prevouts[0].fAssetsV2 = false;
    BOOST_CHECK(GetSigningHolders(tx, prevouts, PAYLOAD_VERSION_TOKEN_CONTROLLED) == std::set<Holder>({signer}));

    // The address reads back, and has no signed ballots
    Holder parsed;
    BOOST_CHECK(Holder::FromAddress(controlled.ToString(), parsed));
    BOOST_CHECK(parsed == controlled);
    SignedBallot ballot;
    ballot.strAddress = controlled.ToString();
    ballot.vSignatures.push_back("x");
    std::string strError;
    BOOST_CHECK(!VerifySignedBallot(ballot, Hash("txid"), Hash("snapshot"), parsed, strError));
    BOOST_CHECK_EQUAL(strError, "bad-address");
}

BOOST_AUTO_TEST_CASE(signed_ballot_sequences)
{
    CKey key;
    key.MakeNewKey(true);
    ProposalRecord record;
    record.txid = Hash("txid");
    record.proposal.strAsset = "ABC";
    record.proposal.fSignedBallots = true;
    const uint256 snapshot = Hash("snapshot");
    const std::string strAddress = EncodeDestination(key.GetPubKey().GetID());
    auto make = [&](uint16_t nChoice, uint32_t nSequence) {
        SignedBallot ballot;
        ballot.strAddress = strAddress;
        ballot.nChoice = nChoice;
        ballot.nSequence = nSequence;
        std::vector<unsigned char> sig;
        BOOST_CHECK(key.SignCompact(GetMessageHash(GetBallotMessage(record.txid, snapshot, strAddress, nChoice, nSequence)), sig));
        ballot.vSignatures.push_back(EncodeBase64(sig.data(), sig.size()));
        return ballot;
    };
    Snapshot holders;
    holders.holders[Holder(Holder::KEY, key.GetPubKey().GetID())] = 5;
    holders.Finish();
    auto tally = [&](std::vector<SignedBallot> ballots) {
        return CountVotes(record.proposal, holders, CollectSignedBallots(record, snapshot, ballots));
    };
    // The highest number counts, in whatever order the ballots come
    BOOST_CHECK(tally({make(0, 1), make(1, 2)}).vOptions == std::vector<CAmount>({0, 5}));
    BOOST_CHECK(tally({make(1, 2), make(0, 1)}).vOptions == std::vector<CAmount>({0, 5}));
    // The same ballot twice is one ballot
    BOOST_CHECK(tally({make(1, 2), make(1, 2)}).vOptions == std::vector<CAmount>({0, 5}));
    // Two ballots with one number cancel each other, and do not bring back an older one
    Tally conflict = tally({make(0, 1), make(0, 2), make(1, 2)});
    BOOST_CHECK(conflict.vOptions == std::vector<CAmount>({0, 0}));
    BOOST_CHECK_EQUAL(conflict.nCast, 0);
    // A forged higher number changes nothing
    SignedBallot forged = make(0, 1);
    forged.nSequence = 99;
    forged.nChoice = 1;
    BOOST_CHECK(tally({make(0, 1), forged}).vOptions == std::vector<CAmount>({5, 0}));
    // Nor does a bad choice
    BOOST_CHECK(tally({make(0, 1), make(2, 3)}).vOptions == std::vector<CAmount>({5, 0}));
}

BOOST_AUTO_TEST_CASE(many_holders)
{
    Proposal proposal;
    proposal.nThreshold = 5000;
    Snapshot snapshot;
    std::vector<CountedVote> votes;
    const int nHolders = 200000;
    for (int i = 0; i < nHolders; i++) {
        uint256 h = ::Hash((const char*)&i, (const char*)&i + sizeof(i));
        Holder holder(i & 1 ? Holder::KEY : Holder::SCRIPT, uint160(std::vector<unsigned char>(h.begin(), h.begin() + 20)));
        snapshot.holders[holder] = i + 1;
        CountedVote vote;
        vote.holder = holder;
        vote.nChoice = i % 3 == 0 ? 1 : 0;
        votes.push_back(vote);
        vote.nChoice = 1 - vote.nChoice;
        if (i % 5 == 0)
            votes.push_back(vote); // changed
    }
    snapshot.Finish();
    Tally tally = CountVotes(proposal, snapshot, votes);
    BOOST_CHECK_EQUAL(tally.nVotes, nHolders);
    BOOST_CHECK_EQUAL(tally.nCast, (CAmount)nHolders * (nHolders + 1) / 2);
    CAmount nExpected = 0;
    for (int i = 0; i < nHolders; i++) {
        if ((i % 3 == 0) == (i % 5 != 0))
            nExpected += i + 1;
    }
    BOOST_CHECK_EQUAL(tally.vOptions[1], nExpected);
    BOOST_CHECK_EQUAL(tally.vOptions[0], tally.nCast - nExpected);
}

BOOST_AUTO_TEST_SUITE_END()
