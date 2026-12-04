// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/voting.h"

#include "assets/assets.h"
#include "base58.h"
#include "chain.h"
#include "chainparams.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "crypto/sha256.h"
#include "net.h"
#include "rpc/safemode.h"
#include "rpc/server.h"
#include "script/standard.h"
#include "sync.h"
#include "txmempool.h"
#include "utilstrencodings.h"
#include "validation.h"
#ifdef ENABLE_WALLET
#include "wallet/coincontrol.h"
#include "wallet/rpcwallet.h"
#include "wallet/wallet.h"
#endif

#include <univalue.h>

#include <list>

using namespace voting;

namespace {

/** Snapshots are a pure function of the asset name and a block hash */
CCriticalSection cs_snapshots;
std::list<std::pair<std::pair<std::string, uint256>, std::shared_ptr<const Snapshot> > > listSnapshots;
const size_t MAX_CACHED_SNAPSHOTS = 4;

std::shared_ptr<const Snapshot> GetSnapshot(const std::string& strAsset, int nHeight)
{
    const CBlockIndex* pindex;
    {
        LOCK(cs_main);
        pindex = chainActive[nHeight];
    }
    if (!pindex)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The snapshot block does not exist yet");

    // One computation at a time, it reads the whole chain state
    LOCK(cs_snapshots);
    auto key = std::make_pair(strAsset, pindex->GetBlockHash());
    for (const auto& item : listSnapshots) {
        if (item.first == key)
            return item.second;
    }
    auto snapshot = std::make_shared<Snapshot>();
    std::string strError;
    if (!ComputeSnapshot(strAsset, pindex, *snapshot, strError))
        throw JSONRPCError(RPC_MISC_ERROR, strError);
    listSnapshots.emplace_front(key, snapshot);
    if (listSnapshots.size() > MAX_CACHED_SNAPSHOTS)
        listSnapshots.pop_back();
    return snapshot;
}

int GetOptionalHeight(const UniValue& value)
{
    if (value.isNull())
        return -1;
    int nHeight = value.get_int();
    if (nHeight < 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Block height out of range");
    return nHeight;
}

ProposalRecord GetProposal(const UniValue& txid, const UniValue& height)
{
    ProposalRecord record;
    std::string strError;
    if (!LoadProposal(ParseHashV(txid, "proposal"), GetOptionalHeight(height), record, strError))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, strError);
    return record;
}

/** Throws unless ballots can be made or counted: valid window, snapshot block final enough */
uint256 GetSnapshotHash(const ProposalRecord& record, bool fBallot)
{
    std::string strError;
    if (!record.IsInWindow(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid proposal: " + strError);
    LOCK(cs_main);
    const CBlockIndex* pindex = chainActive[(int)record.proposal.nSnapshotHeight];
    if (!pindex)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The snapshot block does not exist yet");
    if (fBallot && chainActive.Height() + 1 < record.GetFirstHeight())
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Voting opens with block %d", record.GetFirstHeight()));
    if (fBallot && chainActive.Height() >= (int)record.proposal.nEndHeight && !record.proposal.fSignedBallots)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Voting closed with block %d", record.proposal.nEndHeight));
    return pindex->GetBlockHash();
}

uint16_t ParseChoice(const Proposal& proposal, const UniValue& value)
{
    uint16_t nChoice = 0;
    if (value.isArray()) {
        if (!proposal.fApproval)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "This proposal takes one option, not a list");
        for (unsigned int i = 0; i < value.size(); i++) {
            int nOption = value[i].get_int();
            if (nOption < 0 || nOption >= proposal.nOptions)
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("No option %d", nOption));
            nChoice |= 1 << nOption;
        }
        return nChoice;
    }
    int nOption = value.get_int();
    if (nOption == -1)
        return proposal.fApproval ? 0 : CHOICE_ABSTAIN;
    if (nOption < 0 || nOption >= proposal.nOptions)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("No option %d", nOption));
    return proposal.fApproval ? 1 << nOption : nOption;
}

UniValue ChoiceToJSON(const Proposal& proposal, uint16_t nChoice)
{
    if (proposal.IsAbstain(nChoice))
        return "abstain";
    if (!proposal.IsChoiceValid(nChoice))
        return "invalid";
    if (!proposal.fApproval)
        return (int)nChoice;
    UniValue options(UniValue::VARR);
    for (int i = 0; i < proposal.nOptions; i++) {
        if (proposal.Approves(nChoice, i))
            options.push_back(i);
    }
    return options;
}

void ProposalToJSON(const Proposal& proposal, UniValue& obj)
{
    obj.push_back(Pair("asset_name", proposal.strAsset));
    obj.push_back(Pair("options", (int)proposal.nOptions));
    obj.push_back(Pair("method", proposal.fApproval ? "approval" : "single"));
    obj.push_back(Pair("ballots", proposal.fSignedBallots ? "signed" : "chain"));
    obj.push_back(Pair("snapshot_height", (int)proposal.nSnapshotHeight));
    obj.push_back(Pair("end_height", (int)proposal.nEndHeight));
    obj.push_back(Pair("quorum", (int)proposal.nQuorum));
    obj.push_back(Pair("threshold", (int)proposal.nThreshold));
    obj.push_back(Pair("document_hash", HexStr(proposal.vchDocHash)));
}

UniValue RecordToJSON(const ProposalRecord& record)
{
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("proposal", record.txid.GetHex()));
    obj.push_back(Pair("height", record.nHeight));
    obj.push_back(Pair("block_hash", record.hashBlock.GetHex()));
    obj.push_back(Pair("official", record.fOfficial));
    ProposalToJSON(record.proposal, obj);
    obj.push_back(Pair("first_height", record.GetFirstHeight()));
    obj.push_back(Pair("final_height", (int64_t)record.proposal.nEndHeight + VOTE_MATURITY));

    std::string strError, strStatus;
    LOCK(cs_main);
    const int64_t nTip = chainActive.Height();
    if (!record.IsInWindow(strError))
        strStatus = "invalid";
    else if (nTip < record.GetFirstHeight())
        strStatus = "pending";
    else if (nTip < record.proposal.nEndHeight)
        strStatus = "open";
    else if (nTip < (int64_t)record.proposal.nEndHeight + VOTE_MATURITY)
        strStatus = "closed";
    else
        strStatus = "final";
    obj.push_back(Pair("status", strStatus));
    if (!strError.empty())
        obj.push_back(Pair("error", strError));
    return obj;
}

SignedBallot ParseSignedBallot(const UniValue& value)
{
    const UniValue& obj = value.get_obj();
    SignedBallot ballot;
    ballot.strAddress = find_value(obj, "address").get_str();
    int64_t nChoice = find_value(obj, "choice").get_int64();
    int64_t nSequence = find_value(obj, "sequence").get_int64();
    if (nChoice < 0 || nChoice > 0xffff || nSequence < 0 || nSequence > 0xffffffffLL)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Ballot choice or sequence out of range");
    ballot.nChoice = nChoice;
    ballot.nSequence = nSequence;
    const UniValue& signatures = find_value(obj, "signatures").get_array();
    for (unsigned int i = 0; i < signatures.size(); i++)
        ballot.vSignatures.push_back(signatures[i].get_str());
    const UniValue& script = find_value(obj, "redeem_script");
    if (!script.isNull())
        ballot.vchRedeemScript = ParseHexV(script, "redeem_script");
    return ballot;
}

std::vector<SignedBallot> ParseSignedBallots(const UniValue& value)
{
    std::vector<SignedBallot> ballots;
    if (value.isNull())
        return ballots;
    const UniValue& list = value.get_array();
    for (unsigned int i = 0; i < list.size(); i++)
        ballots.push_back(ParseSignedBallot(list[i]));
    return ballots;
}

#ifdef ENABLE_WALLET
UniValue SignedBallotToJSON(const SignedBallot& ballot)
{
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("address", ballot.strAddress));
    obj.push_back(Pair("choice", (int)ballot.nChoice));
    obj.push_back(Pair("sequence", (int64_t)ballot.nSequence));
    UniValue signatures(UniValue::VARR);
    for (const std::string& signature : ballot.vSignatures)
        signatures.push_back(signature);
    obj.push_back(Pair("signatures", signatures));
    if (!ballot.vchRedeemScript.empty())
        obj.push_back(Pair("redeem_script", HexStr(ballot.vchRedeemScript)));
    return obj;
}
#endif

/** Everything tallyvote and auditvote need */
struct Count
{
    ProposalRecord record;
    std::shared_ptr<const Snapshot> snapshot;
    Tally tally;
    std::string strText;
    bool fFinal;
    int nTip;
};

Count DoCount(const UniValue& txid, const UniValue& ballots, const UniValue& height)
{
    Count count;
    count.record = GetProposal(txid, height);
    uint256 hashSnapshot;
    uint256 hashTip;
    {
        LOCK(cs_main);
        count.nTip = chainActive.Height();
        hashTip = chainActive.Tip()->GetBlockHash();
        hashSnapshot = GetSnapshotHash(count.record, false);
    }
    count.snapshot = GetSnapshot(count.record.proposal.strAsset, count.record.proposal.nSnapshotHeight);

    std::vector<CountedVote> votes;
    if (count.record.proposal.fSignedBallots) {
        votes = CollectSignedBallots(count.record, hashSnapshot, ParseSignedBallots(ballots));
    } else {
        if (!ballots.isNull() && ballots.get_array().size() > 0)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "The ballots of this proposal are transactions, not signed messages");
        std::string strError;
        if (!CollectChainBallots(count.record, hashSnapshot, count.nTip, votes, strError))
            throw JSONRPCError(RPC_MISC_ERROR, strError);
    }
    {
        LOCK(cs_main);
        auto it = mapBlockIndex.find(hashTip);
        if (count.snapshot->hashBlock != hashSnapshot || it == mapBlockIndex.end() || !chainActive.Contains(it->second))
            throw JSONRPCError(RPC_MISC_ERROR, "The chain was reorganised during the count, try again");
    }
    count.tally = CountVotes(count.record.proposal, *count.snapshot, votes);
    count.strText = GetTallyText(GetParams().GenesisBlock().GetHash().GetHex(), count.record, *count.snapshot, count.tally);
    count.fFinal = count.nTip >= (int64_t)count.record.proposal.nEndHeight + VOTE_MATURITY;
    return count;
}

void CountToJSON(const Count& count, UniValue& obj)
{
    obj.push_back(Pair("proposal", RecordToJSON(count.record)));
    obj.push_back(Pair("final", count.fFinal));
    obj.push_back(Pair("counted_through", std::min(count.nTip, (int)count.record.proposal.nEndHeight)));
    obj.push_back(Pair("snapshot_block", count.snapshot->hashBlock.GetHex()));
    obj.push_back(Pair("snapshot_hash", HexStr(count.snapshot->GetHash())));
    obj.push_back(Pair("total_supply", ValueFromAmount(count.snapshot->nTotal)));
    obj.push_back(Pair("eligible_supply", ValueFromAmount(count.snapshot->nEligible)));
    obj.push_back(Pair("frozen_supply", ValueFromAmount(count.snapshot->nFrozen)));
    UniValue options(UniValue::VARR);
    for (size_t i = 0; i < count.tally.vOptions.size(); i++) {
        UniValue option(UniValue::VOBJ);
        option.push_back(Pair("option", (int)i));
        option.push_back(Pair("weight", ValueFromAmount(count.tally.vOptions[i])));
        option.push_back(Pair("passed", (bool)count.tally.vPassed[i]));
        options.push_back(option);
    }
    obj.push_back(Pair("options", options));
    obj.push_back(Pair("abstain", ValueFromAmount(count.tally.nAbstain)));
    obj.push_back(Pair("cast", ValueFromAmount(count.tally.nCast)));
    obj.push_back(Pair("voters", count.tally.nVotes));
    obj.push_back(Pair("quorum_met", count.tally.fQuorum));
    obj.push_back(Pair("winner", count.tally.nWinner));
    obj.push_back(Pair("passed", count.tally.fPassed));
    obj.push_back(Pair("tally_hash", HexStr(GetTallyHash(count.strText))));
}

UniValue VoteToJSON(const Proposal& proposal, const CountedVote& vote)
{
    UniValue obj(UniValue::VOBJ);
    if (vote.holder.type != Holder::OTHER)
        obj.push_back(Pair("address", vote.holder.ToString()));
    obj.push_back(Pair("choice", ChoiceToJSON(proposal, vote.nChoice)));
    obj.push_back(Pair("weight", ValueFromAmount(vote.nWeight)));
    obj.push_back(Pair(proposal.fSignedBallots ? "sequence" : "txid", vote.strId));
    if (!proposal.fSignedBallots)
        obj.push_back(Pair("height", vote.nHeight));
    obj.push_back(Pair("status", vote.strStatus));
    return obj;
}

const std::string HELP_PROPOSAL =
    "1. \"proposal\"    (string, required) The transaction id of the proposal\n";
const std::string HELP_HEIGHT =
    "(numeric, optional) The height of the block with the proposal. Needed without -txindex once all outputs of the proposal are spent\n";

} // namespace

UniValue getvotesnapshot(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "getvotesnapshot \"asset_name\" block_height ( verbose )\n"
            "\nWho held an asset after a block. Works for past blocks and needs no index, but the blocks after it must not be pruned.\n"
            "It reads the whole chain state and takes a while on a large chain.\n"
            "\nArguments:\n"
            "1. \"asset_name\"   (string, required) The asset, or ROOT# for all unique assets of ROOT\n"
            "2. block_height   (numeric, required) The height of the snapshot block\n"
            "3. verbose        (boolean, optional, default=false) List all holders\n"
            "\nResult:\n"
            "{\n"
            "  \"asset_name\": \"name\",\n"
            "  \"height\": n,\n"
            "  \"block_hash\": \"hash\",\n"
            "  \"total_supply\": x.xxx,      (numeric) All of it, burned units included\n"
            "  \"eligible_supply\": x.xxx,   (numeric) What can vote: not frozen, at a burn address or on a script without an address\n"
            "  \"frozen_supply\": x.xxx,     (numeric) Restricted assets: what can't vote because it was frozen after that block\n"
            "  \"global_freeze\": true|false,\n"
            "  \"holder_count\": n,          (numeric) Holders that can vote\n"
            "  \"snapshot_hash\": \"hex\",     (string) SHA256 of the sorted list of holders that can vote\n"
            "  \"holders\": [ { \"address\": \"address\", \"amount\": x.xxx, \"eligible\": true|false, \"frozen\": true|false }, ... ]\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("getvotesnapshot", "\"ASSET\" 28546")
            + HelpExampleRpc("getvotesnapshot", "\"ASSET\", 28546"));

    ObserveSafeMode();
    const std::string strAsset = request.params[0].get_str();
    if (!IsVotableAsset(strAsset))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid asset name, or a kind of asset that can't vote");
    auto snapshot = GetSnapshot(strAsset, request.params[1].get_int());

    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("asset_name", strAsset));
    result.push_back(Pair("height", snapshot->nHeight));
    result.push_back(Pair("block_hash", snapshot->hashBlock.GetHex()));
    result.push_back(Pair("total_supply", ValueFromAmount(snapshot->nTotal)));
    result.push_back(Pair("eligible_supply", ValueFromAmount(snapshot->nEligible)));
    result.push_back(Pair("frozen_supply", ValueFromAmount(snapshot->nFrozen)));
    result.push_back(Pair("global_freeze", snapshot->freezes.fGlobal));
    int nCount = 0;
    UniValue holders(UniValue::VARR);
    for (const auto& item : snapshot->holders) {
        const bool fEligible = snapshot->IsEligible(item.first);
        nCount += fEligible;
        UniValue holder(UniValue::VOBJ);
        holder.push_back(Pair("address", item.first.ToString()));
        holder.push_back(Pair("amount", ValueFromAmount(item.second)));
        holder.push_back(Pair("eligible", fEligible));
        holder.push_back(Pair("frozen", snapshot->IsFrozen(item.first)));
        holders.push_back(holder);
    }
    result.push_back(Pair("holder_count", nCount));
    result.push_back(Pair("snapshot_hash", HexStr(snapshot->GetHash())));
    if (!request.params[2].isNull() && request.params[2].get_bool())
        result.push_back(Pair("holders", holders));
    return result;
}

UniValue decodevotedata(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "decodevotedata \"hex\"\n"
            "\nDecodes a proposal or ballot: the output script, or the data in it.\n"
            "\nArguments:\n"
            "1. \"hex\"   (string, required)\n"
            "\nResult:\n"
            "{ \"type\": \"proposal\"|\"ballot\", \"data\": \"hex\", \"script\": \"hex\", ... the fields }\n"
            "\nExamples:\n"
            + HelpExampleCli("decodevotedata", "\"hex\""));

    std::vector<unsigned char> data = ParseHexV(request.params[0], "hex");
    std::vector<unsigned char> payload;
    CScript script(data.begin(), data.end());
    if (!GetVotePayload(script, payload))
        payload = data;

    UniValue result(UniValue::VOBJ);
    Proposal proposal;
    Ballot ballot;
    std::string strError, strBallotError;
    if (DecodeProposal(payload, proposal, strError)) {
        result.push_back(Pair("type", "proposal"));
        ProposalToJSON(proposal, result);
    } else if (DecodeBallot(payload, ballot, strBallotError)) {
        result.push_back(Pair("type", "ballot"));
        result.push_back(Pair("proposal", ballot.proposal.GetHex()));
        result.push_back(Pair("snapshot_tag", HexStr(ballot.vchSnapshot)));
        result.push_back(Pair("choice", (int)ballot.nChoice));
    } else {
        throw JSONRPCError(RPC_DESERIALIZATION_ERROR, strError == "wrong-type" ? strBallotError : strError);
    }
    result.push_back(Pair("data", HexStr(payload)));
    result.push_back(Pair("script", HexStr(GetVoteScript(payload))));
    return result;
}

UniValue getvoteproposal(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 2)
        throw std::runtime_error(
            "getvoteproposal \"proposal\" ( height )\n"
            "\nA proposal in the active chain.\n"
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. height        " + HELP_HEIGHT +
            "\nResult:\n"
            "{\n"
            "  \"proposal\": \"txid\", \"height\": n, \"block_hash\": \"hash\",\n"
            "  \"official\": true|false,     (boolean) The transaction moved the owner token of the asset\n"
            "  \"asset_name\": \"name\", \"options\": n, \"method\": \"single\"|\"approval\", \"ballots\": \"chain\"|\"signed\",\n"
            "  \"snapshot_height\": n, \"end_height\": n,\n"
            "  \"quorum\": n, \"threshold\": n,   (numeric) In 1/10000\n"
            "  \"document_hash\": \"hex\",\n"
            "  \"first_height\": n, \"final_height\": n,\n"
            "  \"status\": \"invalid\"|\"pending\"|\"open\"|\"closed\"|\"final\"\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("getvoteproposal", "\"txid\""));

    return RecordToJSON(GetProposal(request.params[0], request.params[1]));
}

UniValue listvoteproposals(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 3)
        throw std::runtime_error(
            "listvoteproposals ( \"asset_name\" from_height to_height )\n"
            "\nProposals in a range of blocks. Reads every block in it.\n"
            "\nArguments:\n"
            "1. \"asset_name\"   (string, optional, default=\"\") Only for this asset\n"
            "2. from_height    (numeric, optional, default=43200 blocks before to_height)\n"
            "3. to_height      (numeric, optional, default=the tip)\n"
            "\nResult:\n"
            "[ { ... }, ... ]   (array) As getvoteproposal\n"
            "\nExamples:\n"
            + HelpExampleCli("listvoteproposals", "\"ASSET\""));

    ObserveSafeMode();
    const std::string strAsset = request.params[0].isNull() ? "" : request.params[0].get_str();
    int nTo;
    {
        LOCK(cs_main);
        nTo = chainActive.Height();
    }
    if (!request.params[2].isNull())
        nTo = std::min(nTo, GetOptionalHeight(request.params[2]));
    int nFrom = request.params[1].isNull() ? std::max(0, nTo - 43200) : GetOptionalHeight(request.params[1]);

    std::vector<ProposalRecord> records;
    std::string strError;
    if (!FindProposals(strAsset, nFrom, nTo, records, strError))
        throw JSONRPCError(RPC_MISC_ERROR, strError);
    UniValue result(UniValue::VARR);
    for (const ProposalRecord& record : records)
        result.push_back(RecordToJSON(record));
    return result;
}

UniValue createvoteballot(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 5)
        throw std::runtime_error(
            "createvoteballot \"proposal\" choice ( \"address\" sequence height )\n"
            "\nThe data of a ballot, for transactions and signatures made elsewhere (multisig, hardware wallet).\n"
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. choice        (numeric or array, required) The option from 0, a list of options for an approval vote, or -1 to abstain\n"
            "3. \"address\"     (string, required for signed ballots) The holder\n"
            "4. sequence      (numeric, optional, default=0) For signed ballots: a higher number replaces an earlier ballot\n"
            "5. height        " + HELP_HEIGHT +
            "\nResult (ballots \"chain\"):\n"
            "{ \"data\": \"hex\", \"script\": \"hex\" }   Use \"data\" in createrawtransaction. Every holder whose coins the transaction\n"
            "                                       spends votes, if signed with ALL\n"
            "\nResult (ballots \"signed\"):\n"
            "{ \"message\": \"text\" }                To sign with signmessage\n"
            "\nExamples:\n"
            + HelpExampleCli("createvoteballot", "\"txid\" 0"));

    ProposalRecord record = GetProposal(request.params[0], request.params[4]);
    uint256 hashSnapshot = GetSnapshotHash(record, true);
    uint16_t nChoice = ParseChoice(record.proposal, request.params[1]);

    UniValue result(UniValue::VOBJ);
    if (record.proposal.fSignedBallots) {
        if (request.params[2].isNull())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "A signed ballot needs the address of the holder");
        Holder holder;
        if (!Holder::FromAddress(request.params[2].get_str(), holder))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address");
        int64_t nSequence = request.params[3].isNull() ? 0 : request.params[3].get_int64();
        if (nSequence < 0 || nSequence > 0xffffffffLL)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Sequence out of range");
        result.push_back(Pair("message", GetBallotMessage(record.txid, hashSnapshot, request.params[2].get_str(), nChoice, nSequence)));
        result.push_back(Pair("choice", (int)nChoice));
    } else {
        Ballot ballot;
        ballot.proposal = record.txid;
        ballot.vchSnapshot = SnapshotTag(hashSnapshot);
        ballot.nChoice = nChoice;
        std::vector<unsigned char> payload = EncodeBallot(ballot);
        result.push_back(Pair("data", HexStr(payload)));
        result.push_back(Pair("script", HexStr(GetVoteScript(payload))));
    }
    return result;
}

UniValue verifyvoteballot(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "verifyvoteballot \"proposal\" ballot ( height )\n"
            "\nChecks one ballot and shows how it counts now.\n"
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. ballot        (string or object, required) The transaction id of a ballot, or a signed ballot as signvoteballot returns it\n"
            "3. height        " + HELP_HEIGHT +
            "\nResult:\n"
            "{\n"
            "  \"valid\": true|false,       (boolean) The ballot is well formed and signed by at least one holder\n"
            "  \"confirmed\": true|false,   (boolean) For a transaction\n"
            "  \"votes\": [ { \"address\": \"address\", \"choice\": ..., \"weight\": x.xxx, \"status\": \"text\" }, ... ]\n"
            "}\n"
            "status: counted, superseded, no-weight, frozen, conflict, pending (in the mempool), or the reason for refusal\n"
            "\nExamples:\n"
            + HelpExampleCli("verifyvoteballot", "\"txid\" \"txid\""));

    ObserveSafeMode();
    UniValue result(UniValue::VOBJ);
    UniValue votes(UniValue::VARR);
    bool fValid = false;

    UniValue signedBallot = request.params[1];
    if (signedBallot.isStr() && signedBallot.get_str().compare(0, 1, "{") == 0) {
        // raven-cli hands over both kinds as text
        if (!signedBallot.read(request.params[1].get_str()))
            throw JSONRPCError(RPC_PARSE_ERROR, "The ballot is not valid JSON");
    }
    if (signedBallot.isObject()) {
        UniValue ballots(UniValue::VARR);
        ballots.push_back(signedBallot);
        ProposalRecord record = GetProposal(request.params[0], request.params[2]);
        if (!record.proposal.fSignedBallots)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "The ballots of this proposal are transactions, not signed messages");
        Count count = DoCount(request.params[0], ballots, request.params[2]);
        for (const CountedVote& vote : count.tally.vVotes) {
            fValid |= vote.strStatus == "counted" || vote.strStatus == "no-weight" || vote.strStatus == "frozen";
            votes.push_back(VoteToJSON(count.record.proposal, vote));
        }
        result.push_back(Pair("valid", fValid));
        result.push_back(Pair("votes", votes));
        return result;
    }

    uint256 txid = ParseHashV(request.params[1], "ballot");
    Count count = DoCount(request.params[0], NullUniValue, request.params[2]);
    if (count.record.proposal.fSignedBallots)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The ballots of this proposal are signed messages, not transactions");
    bool fFound = false;
    for (const CountedVote& vote : count.tally.vVotes) {
        if (vote.strId != txid.GetHex())
            continue;
        fFound = true;
        fValid |= vote.strStatus == "counted" || vote.strStatus == "superseded" || vote.strStatus == "no-weight" || vote.strStatus == "frozen";
        votes.push_back(VoteToJSON(count.record.proposal, vote));
    }
    if (!fFound) {
        // Not in a block of the voting window; perhaps on its way
        CTransactionRef tx = mempool.get(txid);
        if (!tx)
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "No ballot for this proposal with that transaction id in the voting window or the mempool");
        Ballot ballot;
        bool fBallot = false;
        for (const CTxOut& txout : tx->vout) {
            std::vector<unsigned char> payload;
            std::string strError;
            if (GetVotePayload(txout.scriptPubKey, payload) && DecodeBallot(payload, ballot, strError) && ballot.proposal == count.record.txid) {
                fBallot = true;
                break;
            }
        }
        if (!fBallot)
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "The transaction holds no ballot for this proposal");
        std::vector<CTxOut> prevouts;
        {
            LOCK2(cs_main, mempool.cs);
            CCoinsViewMemPool view(pcoinsTip, mempool);
            for (const CTxIn& txin : tx->vin) {
                Coin coin;
                view.GetCoin(txin.prevout, coin);
                prevouts.push_back(coin.out);
            }
        }
        std::set<Holder> holders = GetSigningHolders(*tx, prevouts);
        const bool fSnapshot = ballot.vchSnapshot == SnapshotTag(count.snapshot->hashBlock);
        const bool fChoice = count.record.proposal.IsChoiceValid(ballot.nChoice);
        fValid = fSnapshot && fChoice && !holders.empty();
        for (const Holder& holder : holders) {
            CountedVote vote;
            vote.holder = holder;
            vote.nChoice = ballot.nChoice;
            vote.nWeight = count.snapshot->GetWeight(holder);
            vote.strId = txid.GetHex();
            vote.strStatus = !fSnapshot ? "wrong-snapshot" : !fChoice ? "bad-choice" : vote.nWeight ? "pending" : count.snapshot->HasFrozen(holder) ? "frozen" : "no-weight";
            votes.push_back(VoteToJSON(count.record.proposal, vote));
        }
    }
    result.push_back(Pair("valid", fValid));
    result.push_back(Pair("confirmed", fFound));
    result.push_back(Pair("votes", votes));
    return result;
}

UniValue tallyvote(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 3)
        throw std::runtime_error(
            "tallyvote \"proposal\" ( ballots height )\n"
            "\nCounts a vote. The result can still change until \"final\" is true.\n"
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. ballots       (array, optional) The signed ballots, for a proposal with signed ballots\n"
            "3. height        " + HELP_HEIGHT +
            "\nResult:\n"
            "{\n"
            "  \"proposal\": { ... },        (object) As getvoteproposal\n"
            "  \"final\": true|false,\n"
            "  \"counted_through\": n,\n"
            "  \"snapshot_block\": \"hash\", \"snapshot_hash\": \"hex\",\n"
            "  \"total_supply\": x.xxx, \"eligible_supply\": x.xxx, \"frozen_supply\": x.xxx,\n"
            "  \"options\": [ { \"option\": n, \"weight\": x.xxx, \"passed\": true|false }, ... ],\n"
            "  \"abstain\": x.xxx, \"cast\": x.xxx, \"voters\": n,\n"
            "  \"quorum_met\": true|false,\n"
            "  \"winner\": n,                (numeric) -1 without a single best option\n"
            "  \"passed\": true|false,       (boolean) Quorum and threshold are met by the winner\n"
            "  \"tally_hash\": \"hex\"         (string) SHA256 of the text auditvote shows\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("tallyvote", "\"txid\""));

    ObserveSafeMode();
    Count count = DoCount(request.params[0], request.params[1], request.params[2]);
    UniValue result(UniValue::VOBJ);
    CountToJSON(count, result);
    return result;
}

UniValue auditvote(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 4)
        throw std::runtime_error(
            "auditvote \"proposal\" ( ballots \"expected_hash\" height )\n"
            "\nCounts a vote and shows every ballot, why it counted or not, and the text that the tally hash covers.\n"
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. ballots          (array, optional) The signed ballots, for a proposal with signed ballots\n"
            "3. \"expected_hash\"  (string, optional) A published tally hash to compare with\n"
            "4. height           " + HELP_HEIGHT +
            "\nResult:\n"
            "{\n"
            "  ...                        As tallyvote\n"
            "  \"votes\": [ { \"address\": \"address\", \"choice\": ..., \"weight\": x.xxx, \"txid\": \"id\", \"height\": n, \"status\": \"text\" }, ... ],\n"
            "  \"text\": \"...\",\n"
            "  \"matches\": true|false      (boolean) With expected_hash\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("auditvote", "\"txid\""));

    ObserveSafeMode();
    Count count = DoCount(request.params[0], request.params[1], request.params[3]);
    UniValue result(UniValue::VOBJ);
    CountToJSON(count, result);
    UniValue votes(UniValue::VARR);
    for (const CountedVote& vote : count.tally.vVotes)
        votes.push_back(VoteToJSON(count.record.proposal, vote));
    result.push_back(Pair("votes", votes));
    result.push_back(Pair("text", count.strText));
    if (!request.params[2].isNull())
        result.push_back(Pair("matches", request.params[2].get_str() == HexStr(GetTallyHash(count.strText))));
    return result;
}

#ifdef ENABLE_WALLET

namespace {

std::string SendVoteTransaction(CWallet* pwallet, CWalletTx& wtx, CReserveKey& reservekey)
{
    CValidationState state;
    if (!pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
        throw JSONRPCError(RPC_WALLET_ERROR, strprintf("The transaction was rejected: %s", state.GetRejectReason()));
    return wtx.GetHash().GetHex();
}

/** Keeps coins out of coin selection for as long as it lives */
class CoinLocker
{
public:
    explicit CoinLocker(CWallet* pwalletIn) : pwallet(pwalletIn) {}
    ~CoinLocker()
    {
        for (const COutPoint& outpoint : locked)
            pwallet->UnlockCoin(outpoint);
    }
    void Lock(const COutPoint& outpoint)
    {
        if (pwallet->IsLockedCoin(outpoint.hash, outpoint.n))
            return;
        pwallet->LockCoin(outpoint);
        locked.push_back(outpoint);
    }

private:
    CWallet* pwallet;
    std::vector<COutPoint> locked;
};

const uint16_t DEFAULT_QUORUM = 1000;
const uint16_t DEFAULT_THRESHOLD = 5000;
const int DEFAULT_LENGTH = 43200;
const size_t MAX_BALLOT_INPUTS = 100;
const CAmount BALLOT_FUNDING = COIN / 100;

} // namespace

UniValue createvoteproposal(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() < 3 || request.params.size() > 5)
        throw std::runtime_error(
            "createvoteproposal \"asset_name\" \"document_hash\" options ( end_height settings )\n"
            "\nPuts a proposal to the holders of an asset into a transaction.\n"
            + HelpRequiringPassphrase(pwallet) +
            "\nArguments:\n"
            "1. \"asset_name\"      (string, required) The asset whose holders vote, or ROOT# for the unique assets of ROOT\n"
            "2. \"document_hash\"   (string, required) SHA256 of the document with the question and the options, 64 hex digits\n"
            "3. options           (numeric, required) Number of options, 2 to 16\n"
            "4. end_height        (numeric, optional) Last block that can hold a ballot. Default: 43200 blocks after voting opens\n"
            "5. settings          (object, optional)\n"
            "   {\n"
            "     \"snapshot_height\": n,         (numeric, default=the current height) The block after which holdings count\n"
            "     \"quorum\": n,                  (numeric, default=1000) Share of the eligible supply that has to vote, in 1/10000. 0: no quorum\n"
            "     \"threshold\": n,               (numeric, default=5000) Share of the votes for an option to pass, in 1/10000\n"
            "     \"method\": \"single\",           (string) \"single\" or \"approval\"\n"
            "     \"ballots\": \"chain\",           (string) \"chain\" or \"signed\"\n"
            "     \"official\": false,            (boolean) Move the owner token of the asset in the same transaction\n"
            "     \"broadcast\": true             (boolean) false: only return the data\n"
            "   }\n"
            "\nResult:\n"
            "{ \"proposal\": \"txid\", \"data\": \"hex\", \"script\": \"hex\" }\n"
            "\nExamples:\n"
            + HelpExampleCli("createvoteproposal", "\"ASSET\" \"hash\" 2"));

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    Proposal proposal;
    proposal.strAsset = request.params[0].get_str();
    proposal.vchDocHash = ParseHexV(request.params[1], "document_hash");
    int nOptions = request.params[2].get_int();
    if (nOptions < 2 || nOptions > 16)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "A proposal has 2 to 16 options");
    proposal.nOptions = nOptions;
    proposal.nQuorum = DEFAULT_QUORUM;
    proposal.nThreshold = DEFAULT_THRESHOLD;

    int64_t nSnapshot = chainActive.Height();
    bool fOfficial = false, fBroadcast = true;
    if (!request.params[4].isNull()) {
        const UniValue& settings = request.params[4].get_obj();
        RPCTypeCheckObj(settings, {
            {"snapshot_height", UniValueType(UniValue::VNUM)},
            {"quorum", UniValueType(UniValue::VNUM)},
            {"threshold", UniValueType(UniValue::VNUM)},
            {"method", UniValueType(UniValue::VSTR)},
            {"ballots", UniValueType(UniValue::VSTR)},
            {"official", UniValueType(UniValue::VBOOL)},
            {"broadcast", UniValueType(UniValue::VBOOL)},
        }, true, true);
        if (settings.exists("snapshot_height"))
            nSnapshot = settings["snapshot_height"].get_int();
        for (const char* key : {"quorum", "threshold"}) {
            if (!settings.exists(key))
                continue;
            int nValue = settings[key].get_int();
            if (nValue < 0 || nValue > BASIS_POINTS)
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be from 0 to 10000", key));
            (key == std::string("quorum") ? proposal.nQuorum : proposal.nThreshold) = nValue;
        }
        if (settings.exists("method")) {
            if (settings["method"].get_str() != "single" && settings["method"].get_str() != "approval")
                throw JSONRPCError(RPC_INVALID_PARAMETER, "method must be single or approval");
            proposal.fApproval = settings["method"].get_str() == "approval";
        }
        if (settings.exists("ballots")) {
            if (settings["ballots"].get_str() != "chain" && settings["ballots"].get_str() != "signed")
                throw JSONRPCError(RPC_INVALID_PARAMETER, "ballots must be chain or signed");
            proposal.fSignedBallots = settings["ballots"].get_str() == "signed";
        }
        if (settings.exists("official"))
            fOfficial = settings["official"].get_bool();
        if (settings.exists("broadcast"))
            fBroadcast = settings["broadcast"].get_bool();
    }
    int64_t nEnd = request.params[3].isNull() ? std::max<int64_t>(nSnapshot, chainActive.Height()) + VOTE_MATURITY + DEFAULT_LENGTH : request.params[3].get_int();
    if (nSnapshot < 1 || nEnd < 1)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Block height out of range");
    proposal.nSnapshotHeight = nSnapshot;
    proposal.nEndHeight = nEnd;

    std::string strError;
    if (!proposal.IsValid(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid proposal: " + strError);
    // As if it got into the next block
    ProposalRecord record;
    record.proposal = proposal;
    record.nHeight = chainActive.Height() + 1;
    if (!record.IsInWindow(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid proposal: " + strError);
    if (proposal.strAsset.back() != '#') {
        CNewAsset asset;
        auto cache = GetCurrentAssetCache();
        if (!cache || !cache->GetAssetMetaDataIfExists(proposal.strAsset, asset))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "The asset does not exist");
    }

    std::vector<unsigned char> payload = EncodeProposal(proposal);
    CScript script = GetVoteScript(payload);
    UniValue result(UniValue::VOBJ);
    if (fBroadcast) {
        EnsureWalletIsUnlocked(pwallet);
        if (pwallet->GetBroadcastTransactions() && !g_connman)
            throw JSONRPCError(RPC_CLIENT_P2P_DISABLED, "Error: Peer-to-peer functionality missing or disabled");
        std::vector<CRecipient> vecSend = {{script, 0, false}};
        CCoinControl control;
        control.fAllowOtherInputs = true;
        CReserveKey reservekey(pwallet);
        CWalletTx wtx;
        CAmount nFee = 0;
        int nChangePos = -1;
        bool fCreated;
        if (fOfficial) {
            if (proposal.strAsset[0] == '#')
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Qualifiers have no owner token");
            std::string strOwner = proposal.strAsset;
            if (strOwner.back() == '#')
                strOwner.pop_back();
            if (strOwner[0] == '$')
                strOwner = strOwner.substr(1);
            strOwner += OWNER_TAG;
            std::map<std::string, std::vector<COutput> > mapAssetCoins;
            pwallet->AvailableAssets(mapAssetCoins);
            if (!mapAssetCoins.count(strOwner) || mapAssetCoins[strOwner].empty())
                throw JSONRPCError(RPC_WALLET_ERROR, "The wallet does not hold " + strOwner);
            // The token stays where it is
            const COutput& out = mapAssetCoins[strOwner].front();
            CTxDestination dest;
            if (!ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest))
                throw JSONRPCError(RPC_WALLET_ERROR, "The owner token is not at an address");
            CScript scriptOwner = GetScriptForDestination(dest);
            CAssetTransfer(strOwner, OWNER_ASSET_AMOUNT).ConstructTransaction(scriptOwner);
            vecSend.push_back({scriptOwner, 0, false});
            fCreated = pwallet->CreateTransactionWithTransferAsset(vecSend, wtx, reservekey, nFee, nChangePos, strError, control);
        } else {
            fCreated = pwallet->CreateTransaction(vecSend, wtx, reservekey, nFee, nChangePos, strError, control);
        }
        if (!fCreated)
            throw JSONRPCError(RPC_WALLET_ERROR, strError);
        result.push_back(Pair("proposal", SendVoteTransaction(pwallet, wtx, reservekey)));
    }
    result.push_back(Pair("data", HexStr(payload)));
    result.push_back(Pair("script", HexStr(script)));
    return result;
}

UniValue castvote(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
            "castvote \"proposal\" choice ( [\"address\",...] height )\n"
            "\nVotes with the addresses of this wallet that held the asset at the snapshot, in one or more transactions.\n"
            "Each address spends one of its coins, or first gets a small amount to spend. The assets do not move.\n"
            "Restricted assets that were frozen at the snapshot have no vote.\n"
            "A later ballot replaces an earlier one. The ballot is public and tied to the addresses.\n"
            + HelpRequiringPassphrase(pwallet) +
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. choice        (numeric or array, required) The option from 0, a list of options for an approval vote, or -1 to abstain\n"
            "3. addresses     (array, optional, default=all) Vote only with these\n"
            "4. height        " + HELP_HEIGHT +
            "\nResult:\n"
            "{\n"
            "  \"txids\": [ \"txid\", ... ],            The ballots\n"
            "  \"funding_txid\": \"txid\",              If some addresses had nothing to spend\n"
            "  \"votes\": [ { \"address\": \"address\", \"weight\": x.xxx, \"txid\": \"txid\" }, ... ],\n"
            "  \"weight\": x.xxx\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("castvote", "\"txid\" 0"));

    ObserveSafeMode();
    ProposalRecord record = GetProposal(request.params[0], request.params[3]);
    if (record.proposal.fSignedBallots)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The ballots of this proposal are signed messages, use signvoteballot");
    uint256 hashSnapshot = GetSnapshotHash(record, true);
    uint16_t nChoice = ParseChoice(record.proposal, request.params[1]);
    auto snapshot = GetSnapshot(record.proposal.strAsset, record.proposal.nSnapshotHeight);
    if (snapshot->hashBlock != hashSnapshot)
        throw JSONRPCError(RPC_MISC_ERROR, "The chain was reorganised, try again");

    std::set<Holder> wanted;
    if (!request.params[2].isNull()) {
        const UniValue& addresses = request.params[2].get_array();
        for (unsigned int i = 0; i < addresses.size(); i++) {
            Holder holder;
            if (!Holder::FromAddress(addresses[i].get_str(), holder))
                throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address: " + addresses[i].get_str());
            if (snapshot->HasFrozen(holder))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Frozen at the snapshot: " + addresses[i].get_str());
            if (!snapshot->GetWeight(holder))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "No votes at the snapshot: " + addresses[i].get_str());
            wanted.insert(holder);
        }
    }

    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    if (pwallet->GetBroadcastTransactions() && !g_connman)
        throw JSONRPCError(RPC_CLIENT_P2P_DISABLED, "Error: Peer-to-peer functionality missing or disabled");

    // This wallet's holders, and whether they vote now
    std::map<Holder, CAmount> voters;
    std::set<Holder> others;
    for (const auto& item : snapshot->holders) {
        if (!snapshot->IsEligible(item.first))
            continue;
        CTxDestination dest = item.first.type == Holder::KEY ? CTxDestination(CKeyID(item.first.hash)) : CTxDestination(CScriptID(item.first.hash));
        bool fMine = IsMine(*pwallet, dest) == ISMINE_SPENDABLE;
        if (wanted.count(item.first) && !fMine)
            throw JSONRPCError(RPC_WALLET_ERROR, "This wallet can't sign for " + item.first.ToString());
        if (!fMine)
            continue;
        if (wanted.empty() || wanted.count(item.first))
            voters[item.first] = item.second;
        else
            others.insert(item.first);
    }
    if (voters.empty())
        throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "No address of this wallet held the asset at the snapshot, or what it held was frozen");

    // A coin for every voter. Coins of holders that don't vote now stay out of
    // the transactions, or they would vote too.
    CoinLocker locker(pwallet);
    std::map<Holder, COutPoint> coins;
    std::vector<COutput> available;
    pwallet->AvailableCoins(available, true);
    for (const COutput& out : available) {
        if (!out.fSpendable)
            continue;
        Holder holder = GetScriptHolder(out.tx->tx->vout[out.i].scriptPubKey);
        COutPoint outpoint(out.tx->GetHash(), out.i);
        if (others.count(holder))
            locker.Lock(outpoint);
        else if (voters.count(holder) && !coins.count(holder))
            coins[holder] = outpoint;
    }
    // Selected coins are used although they are locked; the lock keeps each of
    // them out of the other transactions
    for (const auto& item : coins)
        locker.Lock(item.second);

    UniValue result(UniValue::VOBJ);
    std::string strError;
    std::vector<CRecipient> funding;
    for (const auto& item : voters) {
        if (!coins.count(item.first)) {
            CTxDestination dest = item.first.type == Holder::KEY ? CTxDestination(CKeyID(item.first.hash)) : CTxDestination(CScriptID(item.first.hash));
            funding.push_back({GetScriptForDestination(dest), BALLOT_FUNDING, false});
        }
    }
    if (!funding.empty()) {
        CCoinControl control;
        control.fAllowOtherInputs = true;
        CReserveKey reservekey(pwallet);
        CWalletTx wtx;
        CAmount nFee = 0;
        int nChangePos = -1;
        if (!pwallet->CreateTransaction(funding, wtx, reservekey, nFee, nChangePos, strError, control))
            throw JSONRPCError(RPC_WALLET_ERROR, "Some addresses have nothing to spend, and paying them failed: " + strError);
        result.push_back(Pair("funding_txid", SendVoteTransaction(pwallet, wtx, reservekey)));
        for (size_t i = 0; i < wtx.tx->vout.size(); i++) {
            Holder holder = GetScriptHolder(wtx.tx->vout[i].scriptPubKey);
            if (voters.count(holder) && !coins.count(holder)) {
                coins[holder] = COutPoint(wtx.GetHash(), i);
                locker.Lock(coins[holder]);
            }
        }
    }

    Ballot ballot;
    ballot.proposal = record.txid;
    ballot.vchSnapshot = SnapshotTag(hashSnapshot);
    ballot.nChoice = nChoice;
    const CScript script = GetVoteScript(EncodeBallot(ballot));

    UniValue txids(UniValue::VARR), votes(UniValue::VARR);
    CAmount nWeight = 0;
    for (auto it = voters.begin(); it != voters.end();) {
        std::vector<Holder> batch;
        CCoinControl control;
        control.fAllowOtherInputs = true;
        for (; it != voters.end() && batch.size() < MAX_BALLOT_INPUTS; ++it) {
            control.Select(coins.at(it->first));
            batch.push_back(it->first);
        }
        // The change goes to a voter, so that no new address is tied to the vote
        const Holder& first = batch.front();
        control.destChange = first.type == Holder::KEY ? CTxDestination(CKeyID(first.hash)) : CTxDestination(CScriptID(first.hash));
        std::vector<CRecipient> vecSend = {{script, 0, false}};
        CReserveKey reservekey(pwallet);
        CWalletTx wtx;
        CAmount nFee = 0;
        int nChangePos = -1;
        if (!pwallet->CreateTransaction(vecSend, wtx, reservekey, nFee, nChangePos, strError, control))
            throw JSONRPCError(RPC_WALLET_ERROR, strprintf("%s (%u ballots were sent)", strError, txids.size()));
        const std::string txid = SendVoteTransaction(pwallet, wtx, reservekey);
        txids.push_back(txid);
        for (const Holder& holder : batch) {
            UniValue vote(UniValue::VOBJ);
            vote.push_back(Pair("address", holder.ToString()));
            vote.push_back(Pair("weight", ValueFromAmount(voters[holder])));
            vote.push_back(Pair("txid", txid));
            votes.push_back(vote);
            nWeight += voters[holder];
        }
    }
    result.push_back(Pair("txids", txids));
    result.push_back(Pair("votes", votes));
    result.push_back(Pair("weight", ValueFromAmount(nWeight)));
    return result;
}

UniValue signvoteballot(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() < 3 || request.params.size() > 5)
        throw std::runtime_error(
            "signvoteballot \"proposal\" choice \"address\" ( sequence height )\n"
            "\nSigns a ballot for a proposal with signed ballots. For a multisig address it signs with the keys this wallet has;\n"
            "the parts of several signers can be given to tallyvote as they are.\n"
            "Send the result to whoever collects the ballots, or publish it.\n"
            + HelpRequiringPassphrase(pwallet) +
            "\nArguments:\n"
            + HELP_PROPOSAL +
            "2. choice        (numeric or array, required) The option from 0, a list of options for an approval vote, or -1 to abstain\n"
            "3. \"address\"     (string, required) The holder\n"
            "4. sequence      (numeric, optional, default=0) A higher number replaces an earlier ballot. Two different ballots with\n"
            "                 the same number cancel each other\n"
            "5. height        " + HELP_HEIGHT +
            "\nResult:\n"
            "{ \"address\": \"address\", \"choice\": n, \"sequence\": n, \"signatures\": [ \"base64\", ... ], \"redeem_script\": \"hex\" }\n"
            "\nExamples:\n"
            + HelpExampleCli("signvoteballot", "\"txid\" 0 \"address\""));

    ObserveSafeMode();
    ProposalRecord record = GetProposal(request.params[0], request.params[4]);
    if (!record.proposal.fSignedBallots)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The ballots of this proposal are transactions, use castvote");
    uint256 hashSnapshot = GetSnapshotHash(record, true);

    SignedBallot ballot;
    ballot.strAddress = request.params[2].get_str();
    ballot.nChoice = ParseChoice(record.proposal, request.params[1]);
    int64_t nSequence = request.params[3].isNull() ? 0 : request.params[3].get_int64();
    if (nSequence < 0 || nSequence > 0xffffffffLL)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Sequence out of range");
    ballot.nSequence = nSequence;
    Holder holder;
    if (!Holder::FromAddress(ballot.strAddress, holder))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address");

    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);

    std::vector<CKeyID> signers;
    if (holder.type == Holder::KEY) {
        signers.push_back(CKeyID(holder.hash));
    } else {
        CScript redeemScript;
        if (!pwallet->GetCScript(CScriptID(holder.hash), redeemScript))
            throw JSONRPCError(RPC_WALLET_ERROR, "The wallet does not know the redeem script of this address, see addmultisigaddress");
        txnouttype type, scriptType;
        std::vector<std::vector<unsigned char> > vSolutions;
        if (!Solver(redeemScript, type, scriptType, vSolutions) || type != TX_MULTISIG)
            throw JSONRPCError(RPC_WALLET_ERROR, "The redeem script is not a standard multisig script");
        for (size_t i = 1; i + 1 < vSolutions.size(); i++)
            signers.push_back(CPubKey(vSolutions[i]).GetID());
        ballot.vchRedeemScript.assign(redeemScript.begin(), redeemScript.end());
    }
    const uint256 hash = GetMessageHash(GetBallotMessage(record.txid, hashSnapshot, ballot.strAddress, ballot.nChoice, ballot.nSequence));
    for (const CKeyID& keyid : signers) {
        CKey key;
        std::vector<unsigned char> vchSig;
        if (pwallet->GetKey(keyid, key) && key.SignCompact(hash, vchSig))
            ballot.vSignatures.push_back(EncodeBase64(vchSig.data(), vchSig.size()));
    }
    if (ballot.vSignatures.empty())
        throw JSONRPCError(RPC_WALLET_ERROR, "The wallet has no key of this address");
    return SignedBallotToJSON(ballot);
}

#endif // ENABLE_WALLET

static const CRPCCommand commands[] =
{ //  category    name                       actor (function)          argNames
  //  ----------- -------------------------  ------------------------  ----------
    { "voting",   "getvotesnapshot",         &getvotesnapshot,         {"asset_name", "block_height", "verbose"} },
    { "voting",   "decodevotedata",          &decodevotedata,          {"hex"} },
    { "voting",   "getvoteproposal",         &getvoteproposal,         {"proposal", "height"} },
    { "voting",   "listvoteproposals",       &listvoteproposals,       {"asset_name", "from_height", "to_height"} },
    { "voting",   "createvoteballot",        &createvoteballot,        {"proposal", "choice", "address", "sequence", "height"} },
    { "voting",   "verifyvoteballot",        &verifyvoteballot,        {"proposal", "ballot", "height"} },
    { "voting",   "tallyvote",               &tallyvote,               {"proposal", "ballots", "height"} },
    { "voting",   "auditvote",               &auditvote,               {"proposal", "ballots", "expected_hash", "height"} },
#ifdef ENABLE_WALLET
    { "voting",   "createvoteproposal",      &createvoteproposal,      {"asset_name", "document_hash", "options", "end_height", "settings"} },
    { "voting",   "castvote",                &castvote,                {"proposal", "choice", "addresses", "height"} },
    { "voting",   "signvoteballot",          &signvoteballot,          {"proposal", "choice", "address", "sequence", "height"} },
#endif
};

void RegisterVotingRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
