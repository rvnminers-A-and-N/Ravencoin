// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// RPCs of the vote tokens (deployment vote_tokens), doc/vote-tokens.md section 12. Same names, arguments and results on
// Ravencoin and Evrmore.

#include <boost/algorithm/string/join.hpp>
#include <assets/assets.h>
#include <assets/mineable.h>
#include <assets/votetokens.h>
#include <assets/voting.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/validation.h>
#include <core_io.h>
#include <crypto/sha256.h>
#include <net.h>
#include <policy/policy.h>
#include <psbt.h>
#include <rpc/assetauth.h>
#include <rpc/rpcpsbt.h>
#include <rpc/protocol.h>
#include <rpc/safemode.h>
#include <txdb.h>
#include <rpc/server.h>
#include <script/standard.h>
#include <txmempool.h>
#include <univalue.h>
#include <util.h>
#include <utilmoneystr.h>
#include <utilstrencodings.h>
#include <validation.h>
#ifdef ENABLE_WALLET
#include <wallet/coincontrol.h>
#include <wallet/fees.h>
#include <wallet/psbtwallet.h>
#include <wallet/rpcwallet.h>
#include <wallet/wallet.h>
#endif

static const int VOTE_TOKEN_DEFAULT_WINDOW = 43200;
static const int VOTE_TOKEN_DEFAULT_QUORUM = 1000;
static const int VOTE_TOKEN_DEFAULT_THRESHOLD = 5000;
//! What a holder that only has credited rights is paid so that it can sign a claim
static const CAmount VOTE_TOKEN_SIGNING_COIN = COIN / 100;

static void EnsureVoteTokensActive()
{
    if (!AreVoteTokensDeployed())
        throw JSONRPCError(RPC_INVALID_REQUEST, "vote_tokens is not active");
}

static CVoteRecord GetVoteOrThrow(const std::string& strName)
{
    CVoteRecord record;
    if (!voteRegistry.Get(strName, record))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Unknown vote token: " + strName);
    return record;
}

static std::string HashFromParam(const UniValue& value)
{
    const std::string str = value.get_str();
    if (str.empty())
        return "";
    // As asset hashes: 46 characters base58 (Qm...) or 64 hex digits (a txid, kept in the order written)
    const std::string strDecoded = DecodeAssetData(str);
    if (strDecoded.size() != 34 && strDecoded.size() != 32)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "document_hash must be an IPFS hash (Qm...) or a txid (64 hex digits)");
    return strDecoded;
}

static int SourceUnits(const std::string& strSource)
{
    if (strSource.empty() || strSource.back() == '#')
        return 0;
    CNewAsset asset;
    auto cache = GetCurrentAssetCache();
    if (strSource[0] == '&') {
        CMineableSchedule schedule;
        if (mineableRegistry.Get(strSource, schedule))
            return schedule.asset.nUnits;
        return 0;
    }
    if (cache && cache->GetAssetMetaDataIfExists(strSource, asset))
        return asset.units;
    return 0;
}

/** Arguments of issuevotetoken and votetokenregistrationscript: source part options ( end_height settings ) */
static CVoteTokenRegistration RegistrationFromParams(const JSONRPCRequest& request, std::string& strChange, bool& fBroadcast)
{
    CVoteTokenRegistration reg;
    reg.strSource = request.params[0].get_str();
    const std::string strPart = request.params[1].get_str();
    const std::string base = VoteTokenSourceBase(reg.strSource);
    if (base.empty())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The source must be NAME, $NAME, NAME# (every unique asset of NAME) or &NAME");
    reg.strName = base + "^" + strPart;
    const int nOptions = request.params[2].get_int();
    if (nOptions < 1 || nOptions > VOTE_TOKEN_MAX_OPTIONS)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "A vote has 1 to 15 options");
    reg.nOptions = nOptions;
    reg.nUnits = SourceUnits(reg.strSource);
    reg.nQuorum = VOTE_TOKEN_DEFAULT_QUORUM;
    reg.nThreshold = VOTE_TOKEN_DEFAULT_THRESHOLD;

    int64_t nSnapshot = 0, nEnd = -1;
    if (request.params.size() > 3 && !request.params[3].isNull())
        nEnd = request.params[3].get_int64();
    fBroadcast = true;
    if (request.params.size() > 4 && !request.params[4].isNull()) {
        const UniValue& o = request.params[4].get_obj();
        for (const std::string& key : o.getKeys()) {
            const UniValue& v = o[key];
            if (key == "snapshot_height")
                nSnapshot = v.get_int64();
            else if (key == "document_hash")
                reg.strHash = HashFromParam(v);
            else if (key == "ratio") {
                if (v.isNum()) {
                    reg.nRatioNum = v.get_int64();
                    reg.nRatioDen = 1;
                } else {
                    const std::string r = v.get_str();
                    const size_t colon = r.find(':');
                    if (colon == std::string::npos)
                        throw JSONRPCError(RPC_INVALID_PARAMETER, "ratio is a number or \"numerator:denominator\"");
                    reg.nRatioNum = atoi64(r.substr(0, colon));
                    reg.nRatioDen = atoi64(r.substr(colon + 1));
                }
            } else if (key == "units")
                reg.nUnits = v.get_int();
            else if (key == "quorum")
                reg.nQuorum = v.get_int();
            else if (key == "threshold")
                reg.nThreshold = v.get_int();
            else if (key == "proposal_txid")
                reg.proposal = ParseHashV(v, "proposal_txid");
            else if (key == "change_address")
                strChange = v.get_str();
            else if (key == "broadcast")
                fBroadcast = v.get_bool();
            else
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Unknown setting: " + key);
        }
    }
    if (nSnapshot < 0 || nSnapshot > 0x7fffffff)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "snapshot_height out of range");
    reg.nSnapshot = (uint32_t)nSnapshot;
    const int64_t nS = nSnapshot ? nSnapshot : chainActive.Height() + 1;
    if (nEnd < 0)
        nEnd = nS + VOTE_TOKEN_DEFAULT_WINDOW;
    if (nEnd < 1 || nEnd > 0x7fffffff)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "end_height out of range");
    reg.nEnd = (uint32_t)nEnd;
    std::string strError;
    if (!reg.IsValid(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid vote token: " + strError);
    if (nS < chainActive.Height() + 1 || nS > chainActive.Height() + 1 + VOTE_TOKEN_MAX_LEAD || nEnd < nS + VOTE_TOKEN_MIN_WINDOW ||
        nEnd > nS + VOTE_TOKEN_MAX_WINDOW)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid heights: the snapshot is the next block or later, the end 60 to 525600 blocks after it");
    return reg;
}

static UniValue TallyAddresses(const CVoteTokenRegistration& reg)
{
    UniValue arr(UniValue::VARR);
    for (int i = 0; i < reg.nOptions; i++) {
        CTxDestination dest;
        ExtractDestination(VoteTokenTallyScript(reg.strName, i), dest);
        arr.push_back(EncodeDestination(dest));
    }
    return arr;
}

UniValue votetokenregistrationscript(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 5)
        throw std::runtime_error(
            "votetokenregistrationscript \"source\" \"part\" options ( end_height settings )\n"
            "\nThe registration output of a vote token, for a transaction made elsewhere (doc/vote-tokens.md 4).\n"
            "\nArguments:\n"
            "1. \"source\"          (string, required) NAME, $NAME, NAME# (every unique asset of NAME, each weighs 1) or &NAME\n"
            "2. \"part\"            (string, required) the part after ^ (A-Z 0-9 . _)\n"
            "3. options           (numeric, required) number of options, 1 to 15\n"
            "4. end_height        (numeric, optional) last block in which tokens can be claimed, moved or cast. Default: snapshot + 43200\n"
            "5. settings          (object, optional) as issuevotetoken: snapshot_height, document_hash, ratio, units, quorum,\n"
            "                     threshold, proposal_txid\n"
            "\nResult:\n"
            "{ \"name\", \"payload\": \"hex\", \"script\": \"hex\", \"burn_address\", \"cost\", \"authority\", \"tally_addresses\": [...], \"registration\": {...} }\n"
            "\nExamples:\n"
            + HelpExampleCli("votetokenregistrationscript", "\"ACME\" \"BOARD\" 3"));
    LOCK(cs_main);
    std::string strChange;
    bool fBroadcast;
    CVoteTokenRegistration reg = RegistrationFromParams(request, strChange, fBroadcast);
    UniValue result(UniValue::VOBJ);
    result.pushKV("name", reg.strName);
    result.pushKV("payload", HexStr(reg.EncodePayload()));
    const CScript script = reg.RegistrationScript();
    result.pushKV("script", HexStr(script.begin(), script.end()));
    result.pushKV("burn_address", GetParams().IssueVoteTokenBurnAddress());
    result.pushKV("cost", ValueFromAmount(VOTE_TOKEN_BURN_AMOUNT));
    result.pushKV("authority", VoteTokenSourceBase(reg.strSource) + OWNER_TAG);
    result.pushKV("tally_addresses", TallyAddresses(reg));
    result.pushKV("registration", VoteRegistrationToJSON(reg));
    return result;
}

UniValue getvotetoken(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getvotetoken \"vote_name\"\n"
            "\nA vote token's record: source, heights, window, ratio, options with their tally addresses and votes.\n"
            "\nArguments:\n"
            "1. \"vote_name\"       (string, required) the vote token, BASE^PART\n"
            "\nResult: an object (see doc/vote-tokens.md 12)\n"
            "\nExamples:\n"
            + HelpExampleCli("getvotetoken", "\"ACME^BOARD\""));
    LOCK(cs_main);
    CVoteRecord record = GetVoteOrThrow(request.params[0].get_str());
    UniValue obj = VoteRecordToJSON(record, chainActive.Height());
    obj.pushKV("active", AreVoteTokensDeployed());
    return obj;
}

UniValue listvotetokens(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 2)
        throw std::runtime_error(
            "listvotetokens ( \"source\" include_expired )\n"
            "\nEvery vote token, or those on one source.\n"
            "\nArguments:\n"
            "1. \"source\"           (string, optional) only votes on this source\n"
            "2. include_expired    (boolean, optional, default=true) false: leave out votes whose end height has passed\n"
            "\nResult:\n"
            "[                    (array) one object per vote token, as getvotetoken shows it\n"
            "  { \"name\": \"BASE^PART\", ... }\n"
            "]\n"
            "\nExamples:\n"
            + HelpExampleCli("listvotetokens", ""));
    LOCK(cs_main);
    std::string strSource;
    if (request.params.size() > 0 && !request.params[0].isNull())
        strSource = request.params[0].get_str();
    bool fExpired = true;
    if (request.params.size() > 1 && !request.params[1].isNull())
        fExpired = request.params[1].get_bool();
    UniValue arr(UniValue::VARR);
    for (const auto& item : voteRegistry.mapVotes) {
        if (!strSource.empty() && item.second.reg.strSource != strSource)
            continue;
        if (!fExpired && item.second.IsExpired(chainActive.Height() + 1))
            continue;
        arr.push_back(VoteRecordToJSON(item.second, chainActive.Height()));
    }
    return arr;
}

/** The tally as text (like phase 1's) and its SHA256 */
static std::string TallyText(const CVoteRecord& r)
{
    std::string s = "votetoken-tally 1\n";
    s += "genesis " + GetParams().GetConsensus().hashGenesisBlock.GetHex() + "\n";
    s += strprintf("vote %s %s\n", r.reg.strName, r.reg.strSource);
    s += strprintf("registration %s %d %s\n", r.regTxid.GetHex(), r.nRegHeight, r.regBlock.GetHex());
    s += strprintf("window %d %d\n", r.nSnapshotHeight, r.End());
    s += strprintf("minted %d\n", r.nMinted);
    CAmount nCast = 0;
    for (size_t i = 0; i < r.vTally.size(); i++) {
        s += strprintf("option %u %d\n", (unsigned)i, r.vTally[i]);
        nCast += r.vTally[i];
    }
    s += strprintf("cast %d\n", nCast);
    s += strprintf("not_cast %d\n", r.nMinted - nCast);
    return s;
}

UniValue getvotetokentally(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 2)
        throw std::runtime_error(
            "getvotetokentally \"vote_name\" ( with_snapshot )\n"
            "\nThe count of a vote token, as every node keeps it (consensus state): what each option's tally address got\n"
            "up to the end height. With with_snapshot also the eligible supply after the snapshot block (phase-1 snapshot code,\n"
            "a pass over the chain state), the quorum and the result.\n"
            "\nArguments:\n"
            "1. \"vote_name\"    (string, required)\n"
            "2. with_snapshot  (boolean, optional, default=false)\n"
            "\nResult:\n"
            "{ \"name\", \"options\": [{\"option\", \"address\", \"votes\", \"share\"}], \"minted\", \"cast\", \"not_cast\", \"final\",\n"
            "  \"winner\", \"text\", \"tally_hash\", (with_snapshot:) \"eligible_supply\", \"eligible_votes\", \"frozen_supply\", \"quorum_met\", \"passed\" }\n"
            "\nExamples:\n"
            + HelpExampleCli("getvotetokentally", "\"ACME^BOARD\""));
    LOCK(cs_main);
    CVoteRecord r = GetVoteOrThrow(request.params[0].get_str());
    bool fSnapshot = request.params.size() > 1 && !request.params[1].isNull() && request.params[1].get_bool();

    CAmount nCast = 0;
    for (CAmount n : r.vTally)
        nCast += n;
    UniValue result(UniValue::VOBJ);
    result.pushKV("name", r.reg.strName);
    result.pushKV("source", r.reg.strSource);
    UniValue options(UniValue::VARR);
    int nWinner = -1;
    bool fTie = false;
    for (size_t i = 0; i < r.vTally.size(); i++) {
        UniValue o(UniValue::VOBJ);
        o.pushKV("option", (int)i);
        CTxDestination dest;
        ExtractDestination(VoteTokenTallyScript(r.reg.strName, i), dest);
        o.pushKV("address", EncodeDestination(dest));
        o.pushKV("votes", ValueFromAmount(r.vTally[i]));
        o.pushKV("share", nCast > 0 ? (double)r.vTally[i] / (double)nCast : 0.0);
        options.push_back(o);
        if (r.vTally[i] > 0 && (nWinner < 0 || r.vTally[i] > r.vTally[nWinner])) {
            nWinner = i;
            fTie = false;
        } else if (nWinner >= 0 && r.vTally[i] == r.vTally[nWinner]) {
            fTie = true;
        }
    }
    result.pushKV("options", options);
    result.pushKV("minted", ValueFromAmount(r.nMinted));
    result.pushKV("credited", ValueFromAmount(r.nCredited));
    result.pushKV("cast", ValueFromAmount(nCast));
    result.pushKV("not_cast", ValueFromAmount(r.nMinted - nCast));
    result.pushKV("end_height", r.End());
    result.pushKV("final", chainActive.Height() >= r.End() + VOTE_TOKEN_FINAL_DEPTH);
    const bool fHaveWinner = nWinner >= 0 && !fTie;
    if (fHaveWinner)
        result.pushKV("winner", nWinner);
    else
        result.pushKV("winner", NullUniValue);
    const std::string text = TallyText(r);
    result.pushKV("text", text);
    uint256 hash;
    CSHA256().Write((const unsigned char*)text.data(), text.size()).Finalize(hash.begin());
    result.pushKV("tally_hash", HexStr(hash.begin(), hash.end()));

    if (fSnapshot) {
        const CBlockIndex* pindex = chainActive[r.nSnapshotHeight];
        if (!pindex)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "The snapshot block is not in the chain yet");
        voting::Snapshot snapshot;
        std::string strError;
        if (!voting::ComputeSnapshot(r.reg.strSource, pindex, snapshot, strError))
            throw JSONRPCError(RPC_MISC_ERROR, strError);
        const CAmount nEligibleVotes = VoteTokenRightsValue(snapshot.nEligible, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits);
        result.pushKV("eligible_supply", ValueFromAmount(snapshot.nEligible));
        result.pushKV("frozen_supply", ValueFromAmount(snapshot.nFrozen));
        result.pushKV("eligible_votes", ValueFromAmount(nEligibleVotes));
        const bool fQuorum = nCast > 0 && (arith_uint256((uint64_t)nCast) * arith_uint256(10000)) >= arith_uint256((uint64_t)std::max<CAmount>(0, nEligibleVotes)) * arith_uint256((uint64_t)r.reg.nQuorum);
        result.pushKV("quorum_met", fQuorum);
        bool fPassed = false;
        if (fQuorum && fHaveWinner)
            fPassed = arith_uint256((uint64_t)r.vTally[nWinner]) * arith_uint256(10000) >= arith_uint256((uint64_t)nCast) * arith_uint256((uint64_t)r.reg.nThreshold);
        result.pushKV("passed", fPassed);
    }
    return result;
}

/** Coins of the chain state with the source asset, created at or before S, whose holder is script */
static CAmount UnspentSnapshotAmount(const CVoteRecord& r, const CScript& holder, std::vector<COutPoint>* pOutpoints = nullptr)
{
    CAmount nTotal = 0;
    const int nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    FlushStateToDisk();
    std::unique_ptr<CCoinsViewCursor> pcursor(pcoinsdbview->Cursor());
    for (; pcursor->Valid(); pcursor->Next()) {
        COutPoint outpoint;
        Coin coin;
        if (!pcursor->GetKey(outpoint) || !pcursor->GetValue(coin))
            break;
        if (coin.nHeight > (uint32_t)r.nSnapshotHeight)
            continue;
        const bool fV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
        std::string strName;
        CAmount nAmount;
        if (!coin.IsAsset(fV2) || !GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, fV2) || !VoteTokenSourceMatches(r.reg.strSource, strName))
            continue;
        if (VoteTokenHolder(coin, fV2) != holder)
            continue;
        nTotal += nAmount;
        if (pOutpoints)
            pOutpoints->push_back(outpoint);
    }
    return nTotal;
}

UniValue getvotetokenrights(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2)
        throw std::runtime_error(
            "getvotetokenrights \"vote_name\" \"address\"\n"
            "\nThe claim rights of a holder: credited (snapshot coins spent since S), claimed, available now, and the snapshot coins\n"
            "the address still holds (a pass over the chain state). claimable is what a claim could mint now.\n"
            "\nArguments:\n"
            "1. \"vote_name\"       (string, required) the vote token, BASE^PART\n"
            "2. \"address\"         (string, required) the holder's address\n"
            "\nResult:\n"
            "{\n"
            "  \"credited\": x,          (numeric) source units credited: snapshot coins spent since the snapshot\n"
            "  \"claimed\": x,           (numeric) vote tokens already claimed\n"
            "  \"available\": x,         (numeric) vote tokens the credited units still give\n"
            "  \"unspent_snapshot\": x,  (numeric) snapshot coins the address still holds\n"
            "  \"claimable\": x,         (numeric) what a claim could mint now (0 outside the claim window)\n"
            "  \"window_open\": bool     (boolean) whether claims are accepted in the next block\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("getvotetokenrights", "\"ACME^BOARD\" \"address\""));
    LOCK(cs_main);
    CVoteRecord r = GetVoteOrThrow(request.params[0].get_str());
    CTxDestination dest = DecodeDestination(request.params[1].get_str());
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address");
    const CScript holder = GetScriptForDestination(dest);
    const CVoteRight right = voteRegistry.GetRight(r.reg.strName, holder);
    const CAmount nUnspent = UnspentSnapshotAmount(r, holder);
    const CAmount nAvailable = std::max<CAmount>(0, VoteTokenRightsValue(right.nCredited, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - right.nClaimed);
    const CAmount nClaimable = std::max<CAmount>(0, VoteTokenRightsValue(right.nCredited + nUnspent, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - right.nClaimed);
    const int nNext = chainActive.Height() + 1;
    UniValue result(UniValue::VOBJ);
    result.pushKV("credited", ValueFromAmount(right.nCredited));
    result.pushKV("claimed", ValueFromAmount(right.nClaimed));
    result.pushKV("available", ValueFromAmount(nAvailable));
    result.pushKV("unspent_snapshot", ValueFromAmount(nUnspent));
    result.pushKV("claimable", ValueFromAmount(r.InCreditWindow(nNext) ? nClaimable : 0));
    result.pushKV("window_open", r.InCreditWindow(nNext));
    return result;
}

#ifdef ENABLE_WALLET

/** The address of a holder script, or its hex */
static std::string HolderText(const CScript& holder)
{
    CTxDestination dest;
    if (ExtractDestination(holder, dest))
        return EncodeDestination(dest);
    return HexStr(holder.begin(), holder.end());
}

static std::string CommitVoteTx(CWallet* pwallet, CMutableTransaction& mtx, CReserveKey& reservekey)
{
    if (!pwallet->SignTransaction(mtx))
        throw JSONRPCError(RPC_WALLET_ERROR, "The wallet can't sign every input (a P2AH or foreign script holder: build the transaction with createrawtransaction)");
    CWalletTx wtx;
    wtx.fTimeReceivedIsTxTime = true;
    wtx.BindWallet(pwallet);
    wtx.SetTx(MakeTransactionRef(std::move(mtx)));
    CValidationState state;
    if (!pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
        throw JSONRPCError(RPC_WALLET_ERROR, strprintf("The transaction was rejected: %s", state.GetRejectReason()));
    return wtx.GetHash().GetHex();
}

/**
 * A claim (and maybe a cast): spends the wallet's snapshot coins of the source back to the same holders, any coin of each
 * holder that only has credited rights, held vote tokens (nHeldToUse), pays nMint + nHeldToUse of the token to destScript
 * and the rest of the held tokens back to the wallet. Fees from the wallet's coins.
 */
static std::string BuildVoteTx(CWallet* pwallet, const CVoteRecord& r, CAmount nMintWanted, bool fMintAll, CAmount nHeldToUse,
                               const CScript& destScript, const std::set<CScript>* pAddresses, CAmount& nMintedOut)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    const int nNext = chainActive.Height() + 1;
    const int nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    const std::string& strVote = r.reg.strName;

    std::vector<COutput> vCoins;
    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    pwallet->AvailableCoinsAll(vCoins, mapAssetCoins, true, true, true);

    // Rights as a block would see them after the mempool (VP-6): unconfirmed claims have drawn on them, unconfirmed spends of
    // snapshot coins have credited them. A claim that uses such a credit spends a coin of the crediting transaction, so a
    // block has to take that transaction first.
    CVoteRegistry reg = voteRegistry;
    std::map<VoteRightKey, std::set<uint256>> mapCreditedBy;
    std::map<VoteRightKey, uint256> mapPendingClaim;
    {
        LOCK(mempool.cs);
        std::vector<std::pair<uint64_t, CTransactionRef>> vPool;
        for (const CTxMemPoolEntry& e : mempool.mapTx)
            vPool.emplace_back(e.GetCountWithAncestors(), e.GetSharedTx());
        std::sort(vPool.begin(), vPool.end(), [](const std::pair<uint64_t, CTransactionRef>& a, const std::pair<uint64_t, CTransactionRef>& b) {
            return a.first != b.first ? a.first < b.first : a.second->GetHash() < b.second->GetHash();
        });
        CCoinsViewMemPool viewPool(pcoinsTip, mempool);
        CCoinsViewCache cache(&viewPool);
        for (const auto& item : vPool) {
            std::vector<Coin> spent;
            for (const CTxIn& in : item.second->vin)
                spent.push_back(cache.AccessCoin(in.prevout));
            CVoteBlockUndo undoTx;
            reg.BeginUndo();
            std::string strIgnored;
            reg.ProcessTx(*item.second, spent, nNext, uint256(), nAssetsV2Height, undoTx, nullptr, strIgnored, nullptr);
            for (const auto& e : undoTx.vRights) {
                if (e.strName != strVote)
                    continue;
                const VoteRightKey key(e.strName, e.holder);
                const CVoteRight after = reg.GetRight(strVote, CScript(e.holder.begin(), e.holder.end()));
                if (after.nCredited > (e.fExisted ? e.right.nCredited : 0))
                    mapCreditedBy[key].insert(item.second->GetHash());
            }
        }
        for (auto it = mempool.mapVoteClaimToHash.lower_bound(VoteRightKey(strVote, std::vector<unsigned char>()));
             it != mempool.mapVoteClaimToHash.end() && it->first.first == strVote; ++it)
            mapPendingClaim[it->first] = it->second;
    }
    std::vector<std::string> vReasons; // why holders with rights are left out
    std::set<CScript> setAuthHinted;   // token-controlled holders already pointed to from_address

    // Holders of the wallet: snapshot coins (height <= S, the source) and the rights they carry
    struct HolderInfo { std::vector<COutPoint> snapshot; std::map<std::string, CAmount> amounts; CAmount nSnapshot = 0; };
    std::map<CScript, HolderInfo> holders;
    for (const auto& item : mapAssetCoins) {
        if (!VoteTokenSourceMatches(r.reg.strSource, item.first))
            continue;
        for (const COutput& out : item.second) {
            const COutPoint outpoint(out.tx->GetHash(), out.i);
            const Coin& coin = pcoinsTip->AccessCoin(outpoint);
            if (coin.IsSpent() || coin.nHeight > (uint32_t)r.nSnapshotHeight)
                continue;
            const bool fV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
            std::string strName;
            CAmount nAmount;
            if (!GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, fV2))
                continue;
            const CScript holder = VoteTokenHolder(coin, fV2);
            if (holder.empty() || (pAddresses && !pAddresses->count(holder)))
                continue;
            HolderInfo& h = holders[holder];
            h.snapshot.push_back(outpoint);
            h.amounts[strName] += nAmount;
            h.nSnapshot += nAmount;
        }
    }
    // Holders of the wallet with credited rights only
    for (auto it = reg.mapRights.lower_bound(VoteRightKey(strVote, std::vector<unsigned char>()));
         it != reg.mapRights.end() && it->first.first == strVote; ++it) {
        const CScript holder(it->first.second.begin(), it->first.second.end());
        if (pAddresses && !pAddresses->count(holder))
            continue;
        if (::IsMine(*pwallet, holder) & ISMINE_SPENDABLE)
            holders[holder];
    }

    // Per holder: what it can claim now and which input authorises it
    struct HolderPlan { CAmount nAvail = 0; std::vector<COutPoint> vIn; std::vector<CTxOut> vBack; bool fNeedsCoin = false; };
    std::map<CScript, HolderPlan> plans;
    const bool fNextV2 = IsAssetsV2Coin(nNext, nAssetsV2Height);
    const auto HolderOfOutput = [fNextV2](const CTxOut& out) { return VoteTokenHolder(Coin(out, 0x7FFFFFFF, false), fNextV2); };
    for (auto& item : holders) {
        const CScript& holder = item.first;
        HolderInfo& h = item.second;
        const VoteRightKey key(strVote, std::vector<unsigned char>(holder.begin(), holder.end()));
        const std::string strHolder = HolderText(holder);
        const CVoteRight right = reg.GetRight(strVote, holder);
        const CVoteRight rightTip = voteRegistry.GetRight(strVote, holder);
        const CAmount nAvailAll = VoteTokenRightsValue(right.nCredited + h.nSnapshot, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - right.nClaimed;
        if (nAvailAll <= 0)
            continue;
        if (holder.IsPayToAssetAuthHash()) {
            // Its tokens authorise a spend of it, not a key of the wallet (G5)
            vReasons.push_back(strprintf("%s is a token-controlled address: claim for it with the option from_address", strHolder));
            setAuthHinted.insert(holder);
            continue;
        }
        auto itPending = mapPendingClaim.find(key);
        if (itPending != mapPendingClaim.end()) {
            vReasons.push_back(strprintf("a claim of %s for %s is waiting in the mempool (%s): one unconfirmed claim per vote and holder, claim the rest after it confirms",
                                         strVote, strHolder, itPending->second.GetHex()));
            continue;
        }
        HolderPlan plan;
        // A coin of the holder from an unconfirmed transaction that credited it: spending it orders the claim after it
        auto itCredit = mapCreditedBy.find(key);
        if (itCredit != mapCreditedBy.end()) {
            for (const COutput& out : vCoins) {
                if (itCredit->second.count(out.tx->GetHash()) && out.tx->tx->vout[out.i].scriptPubKey == holder) {
                    plan.vIn.push_back(COutPoint(out.tx->GetHash(), out.i));
                    break;
                }
            }
            for (auto itAsset = mapAssetCoins.begin(); plan.vIn.empty() && itAsset != mapAssetCoins.end(); ++itAsset) {
                for (const COutput& out : itAsset->second) {
                    const CTxOut& txout = out.tx->tx->vout[out.i];
                    if (!itCredit->second.count(out.tx->GetHash()) || HolderOfOutput(txout) != holder)
                        continue;
                    std::string strName;
                    CAmount nAmount = 0;
                    if (!GetAssetInfoFromScript(txout.scriptPubKey, strName, nAmount, fNextV2) || strName.find('^') != std::string::npos)
                        continue;
                    plan.vIn.push_back(COutPoint(out.tx->GetHash(), out.i));
                    CScript back = holder;
                    CAssetTransfer(strName, nAmount).ConstructTransaction(back);
                    plan.vBack.push_back(CTxOut(0, back));
                    break;
                }
            }
        }
        const bool fPendingCredit = right.nCredited > rightTip.nCredited;
        if (fPendingCredit && plan.vIn.empty()) {
            // Without such a coin only the confirmed credit counts
            plan.nAvail = VoteTokenRightsValue(rightTip.nCredited + h.nSnapshot, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - right.nClaimed;
            if (plan.nAvail <= 0) {
                vReasons.push_back(strprintf("the rights of %s come from unconfirmed transactions that left it no coin to sign with: claim after they confirm", strHolder));
                continue;
            }
        } else {
            plan.nAvail = nAvailAll;
        }
        for (const COutPoint& o : h.snapshot)
            plan.vIn.push_back(o);
        if (!h.snapshot.empty()) {
            for (const auto& a : h.amounts) {
                CScript back = holder;
                CAssetTransfer(a.first, a.second).ConstructTransaction(back);
                plan.vBack.push_back(CTxOut(0, back));
            }
        }
        if (plan.vIn.empty()) {
            // Credited rights only: any coin of the holder authorises the claim
            for (const COutput& out : vCoins) {
                if (out.tx->tx->vout[out.i].scriptPubKey == holder) {
                    plan.vIn.push_back(COutPoint(out.tx->GetHash(), out.i));
                    break;
                }
            }
            plan.fNeedsCoin = plan.vIn.empty();
        }
        plans[holder] = plan;
    }

    // Holders with credited rights but no coin to sign with get one first, in a transaction of their own (as phase 1 does
    // for ballots); the claim then spends that unconfirmed coin
    {
        std::vector<CRecipient> vFund;
        for (const auto& item : plans)
            if (item.second.fNeedsCoin)
                vFund.push_back({item.first, VOTE_TOKEN_SIGNING_COIN, false});
        if (!vFund.empty()) {
            CWalletTx wtxFund;
            CReserveKey keyFund(pwallet);
            CAmount nFeeFund = 0;
            int nChangePos = -1;
            std::string strFail;
            CCoinControl controlFund;
            if (!pwallet->CreateTransaction(vFund, wtxFund, keyFund, nFeeFund, nChangePos, strFail, controlFund))
                throw JSONRPCError(RPC_WALLET_ERROR, "Couldn't pay a coin to the holders that sign the claim: " + strFail);
            CValidationState stateFund;
            if (!pwallet->CommitTransaction(wtxFund, keyFund, g_connman.get(), stateFund))
                throw JSONRPCError(RPC_WALLET_ERROR, strprintf("The payment to the signing holders was rejected: %s", stateFund.GetRejectReason()));
            for (size_t n = 0; n < wtxFund.tx->vout.size(); n++) {
                auto itPlan = plans.find(wtxFund.tx->vout[n].scriptPubKey);
                if (itPlan != plans.end() && itPlan->second.fNeedsCoin) {
                    itPlan->second.vIn.push_back(COutPoint(wtxFund.GetHash(), n));
                    itPlan->second.fNeedsCoin = false;
                }
            }
        }
    }

    // A token-controlled address named in addresses is never claimed for here, whatever the wallet sees of it (its coins
    // may be watch-only, or its rights may only show with the mempool): its tokens, not a key of the wallet, authorise
    // its claim (G5), so the answer points to from_address instead of "no rights"
    if (pAddresses)
        for (const CScript& address : *pAddresses)
            if (address.IsPayToAssetAuthHash() && !setAuthHinted.count(address))
                vReasons.push_back(strprintf("%s is a token-controlled address: claim for it with the option from_address", HolderText(address)));

    CMutableTransaction mtx;
    std::set<COutPoint> setUsed;
    CAmount nMintable = 0;
    std::vector<CTxOut> vOutputs;
    for (auto& item : plans) {
        HolderPlan& plan = item.second;
        if (plan.vIn.empty())
            continue;
        for (const COutPoint& o : plan.vIn)
            if (setUsed.insert(o).second)
                mtx.vin.push_back(CTxIn(o));
        for (const CTxOut& out : plan.vBack)
            vOutputs.push_back(out);
        CAmount nAvail = plan.nAvail;
        nMintable += nAvail;
    }

    CAmount nMint = fMintAll ? nMintable : std::min(nMintWanted, nMintable);
    if (!fMintAll && nMintWanted > nMintable && nHeldToUse == 0)
        throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("The wallet's holders can claim %s", FormatMoney(nMintable)));
    if (nMint <= 0 && nHeldToUse <= 0) {
        if (!vReasons.empty())
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "Nothing to claim now: " + boost::algorithm::join(vReasons, "; "));
        throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "Nothing to claim: no rights of the wallet's holders in this vote, or all claimed (also by unconfirmed claims)");
    }
    if (nMint <= 0) {
        // Nothing minted: only the held tokens move; the snapshot coins stay where they are
        mtx.vin.clear();
        setUsed.clear();
        vOutputs.clear();
        nMint = 0;
    }

    // Held vote tokens
    CAmount nHeldIn = 0;
    if (nHeldToUse > 0) {
        if (mapAssetCoins.count(strVote)) {
            for (const COutput& out : mapAssetCoins.at(strVote)) {
                if (nHeldIn >= nHeldToUse)
                    break;
                CAssetOutputEntry data;
                if (out.tx->tx->vout[out.i].scriptPubKey.IsAssetAuthScript() || !GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
                    continue; // tokens at a token-controlled address move with from_address
                const COutPoint o(out.tx->GetHash(), out.i);
                if (setUsed.insert(o).second) {
                    mtx.vin.push_back(CTxIn(o));
                    nHeldIn += data.nAmount;
                }
            }
        }
        if (nHeldIn < nHeldToUse)
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("The wallet holds %s of %s", FormatMoney(nHeldIn), strVote));
    }

    CScript dest = destScript;
    CAssetTransfer(strVote, nMint + nHeldToUse).ConstructTransaction(dest);
    vOutputs.push_back(CTxOut(0, dest));
    if (nHeldIn > nHeldToUse) {
        CReserveKey key(pwallet);
        CPubKey pub;
        if (!key.GetReservedKey(pub, true))
            throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Keypool ran out");
        key.KeepKey();
        CScript change = GetScriptForDestination(pub.GetID());
        CAssetTransfer(strVote, nHeldIn - nHeldToUse).ConstructTransaction(change);
        vOutputs.push_back(CTxOut(0, change));
    }
    mtx.vout = vOutputs;

    // Fee: wallet coins, change to a new key
    CAmount nValueIn = 0;
    for (const CTxIn& in : mtx.vin)
        nValueIn += pcoinsTip->AccessCoin(in.prevout).out.nValue;
    CCoinControl control;
    CReserveKey reservekey(pwallet);
    CPubKey changeKey;
    if (!reservekey.GetReservedKey(changeKey, true))
        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Keypool ran out");
    const CScript changeScript = GetScriptForDestination(changeKey.GetID());
    std::sort(vCoins.begin(), vCoins.end(), [](const COutput& a, const COutput& b) { return a.tx->tx->vout[a.i].nValue > b.tx->tx->vout[b.i].nValue; });
    size_t nCoin = 0;
    for (int round = 0; round < 50; round++) {
        const unsigned int nBytes = 10 + 150 * mtx.vin.size() + 90 * (mtx.vout.size() + 1);
        const CAmount nFee = std::max<CAmount>(GetMinimumFee(nBytes, control, ::mempool, ::feeEstimator, nullptr), 1000);
        if (nValueIn >= nFee + DUST_RELAY_TX_FEE * 3) {
            mtx.vout.push_back(CTxOut(nValueIn - nFee, changeScript));
            nMintedOut = nMint;
            return CommitVoteTx(pwallet, mtx, reservekey);
        }
        while (nCoin < vCoins.size() && setUsed.count(COutPoint(vCoins[nCoin].tx->GetHash(), vCoins[nCoin].i)))
            nCoin++;
        if (nCoin >= vCoins.size())
            break;
        const COutPoint o(vCoins[nCoin].tx->GetHash(), vCoins[nCoin].i);
        setUsed.insert(o);
        mtx.vin.push_back(CTxIn(o));
        nValueIn += vCoins[nCoin].tx->tx->vout[vCoins[nCoin].i].nValue;
    }
    throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "Insufficient funds for the fee");
}

static std::set<CScript> AddressesParam(const UniValue& v)
{
    std::set<CScript> set;
    for (size_t i = 0; i < v.size(); i++) {
        CTxDestination dest = DecodeDestination(v[i].get_str());
        if (!IsValidDestination(dest))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address: " + v[i].get_str());
        set.insert(GetScriptForDestination(dest));
    }
    return set;
}

static CScript NewWalletScript(CWallet* pwallet)
{
    CReserveKey key(pwallet);
    CPubKey pub;
    if (!key.GetReservedKey(pub, true))
        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Keypool ran out");
    key.KeepKey();
    return GetScriptForDestination(pub.GetID());
}

UniValue issuevotetoken(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 5)
        throw std::runtime_error(
            "issuevotetoken \"source\" \"part\" options ( end_height settings )\n"
            "\nRegisters the vote token BASE^PART on a source asset (doc/vote-tokens.md 4). The wallet must hold BASE!; 100 coins are\n"
            "burned. Holders of the source after the snapshot block claim the tokens (claimvotetokens) and cast them by sending them\n"
            "to an option's tally address (castvotetoken). A cast vote is final; tokens can't move after the end height.\n"
            + HelpRequiringPassphrase(pwallet) +
            "\nArguments:\n"
            "1. \"source\"          (string, required) NAME, $NAME, NAME# (every unique asset of NAME, each weighs 1) or &NAME\n"
            "2. \"part\"            (string, required) the part after ^ (A-Z 0-9 . _)\n"
            "3. options           (numeric, required) number of options, 1 to 15\n"
            "4. end_height        (numeric, optional) last block in which tokens can be claimed, moved or cast. Default: snapshot + 43200\n"
            "5. settings          (object, optional)\n"
            "   {\n"
            "     \"snapshot_height\": n,   (numeric, default=0) the block after which holdings count; 0: the block with the registration\n"
            "     \"document_hash\": \"hash\",(string) IPFS hash (Qm...) or txid of the document with the question and the options\n"
            "     \"ratio\": \"n:d\",         (string or numeric, default=1) vote token units per source unit\n"
            "     \"units\": n,             (numeric, default=the source's units) decimals of the vote token\n"
            "     \"quorum\": n,            (numeric, default=1000) share of the eligible votes that must be cast, in 1/10000 (read by the tally)\n"
            "     \"threshold\": n,         (numeric, default=5000) share of the votes cast for the winner to pass, in 1/10000\n"
            "     \"proposal_txid\": \"txid\",(string) a phase-1 proposal this vote follows (recorded, not checked)\n"
            "     \"change_address\": \"addr\",\n"
            "     \"broadcast\": true       (boolean) false: return the payload only\n"
            "   }\n"
            "\nResult:\n"
            "{ \"txid\", \"name\", \"tally_addresses\": [...] }\n"
            "\nExamples:\n"
            + HelpExampleCli("issuevotetoken", "\"ACME\" \"BOARD\" 3")
            + HelpExampleCli("issuevotetoken", "\"ACME\" \"BOARD\" 3 60000 '{\"document_hash\":\"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\"}'"));

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureVoteTokensActive();
    std::string strChange;
    bool fBroadcast = true;
    CVoteTokenRegistration reg = RegistrationFromParams(request, strChange, fBroadcast);
    UniValue result(UniValue::VOBJ);
    result.pushKV("name", reg.strName);
    result.pushKV("tally_addresses", TallyAddresses(reg));
    if (!fBroadcast) {
        result.pushKV("payload", HexStr(reg.EncodePayload()));
        return result;
    }
    EnsureWalletIsUnlocked(pwallet);
    CCoinControl control;
    if (!strChange.empty()) {
        CTxDestination dest = DecodeDestination(strChange);
        if (!IsValidDestination(dest))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid change address");
        control.destChange = dest;
    }
    CReserveKey reservekey(pwallet);
    CWalletTx wtx;
    CAmount nFee = 0;
    std::pair<int, std::string> error;
    if (!CreateVoteTokenRegistrationTransaction(pwallet, control, reg, error, wtx, reservekey, nFee))
        throw JSONRPCError(error.first, error.second);
    CValidationState state;
    if (!pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
        throw JSONRPCError(RPC_WALLET_ERROR, strprintf("The transaction was rejected: %s", state.GetRejectReason()));
    result.pushKV("txid", wtx.GetHash().GetHex());
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// From a token-controlled address (impact matrix G5): built as a spend of the address, signed in turn through PSBT

static const std::vector<std::string> vVoteFromAddressKeys = {"from_address", "roots", "preimage", "root_change", "token_outputs",
                                                             "fee_from", "broadcast"};

static const std::string strVoteFromAddressHelp =
    "     {\n"
    "       \"from_address\": \"address\"  (string) a token-controlled address that this wallet watches: the holder. The\n"
    "                                  transaction spends from it with the tokens that control it; the other holders of\n"
    "                                  those tokens sign the PSBT of the result in turn (walletprocesspsbt with\n"
    "                                  allow_assetauth=true), then finalizepsbt and sendrawtransaction. If this wallet's\n"
    "                                  tokens are enough it is sent at once\n"
    "       \"fee_from\": \"address|wallet\" (string, default address)\n"
    "       \"roots\", \"preimage\", \"root_change\", \"token_outputs\"  as for createassetauthtx\n"
    "       \"broadcast\": true|false    (boolean, default true) send a complete transaction\n"
    "     }\n";

static bool VoteFromAddress(const UniValue& options)
{
    if (options.isNull())
        return false;
    for (const std::string& key : options.getKeys())
        if (std::find(vVoteFromAddressKeys.begin(), vVoteFromAddressKeys.end(), key) == vVoteFromAddressKeys.end())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Unknown option " + key);
    if (!options.exists("from_address"))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "These options need from_address");
    return true;
}

/** Unspent outputs of the wallet whose holder (VoteTokenHolder) is holder, with their coins */
static std::vector<std::pair<COutPoint, Coin>> HolderCoins(CWallet* pwallet, const CScript& holder, int nAssetsV2Height)
{
    std::vector<std::pair<COutPoint, Coin>> v;
    for (const auto& entry : pwallet->mapWallet) {
        const CWalletTx& wtx = entry.second;
        for (unsigned int i = 0; i < wtx.tx->vout.size(); i++) {
            const COutPoint outpoint(entry.first, i);
            if (pwallet->IsSpent(entry.first, i))
                continue;
            const Coin& coin = pcoinsTip->AccessCoin(outpoint);
            if (coin.IsSpent() || VoteTokenHolder(coin, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height)) != holder)
                continue;
            v.emplace_back(outpoint, coin);
        }
    }
    return v;
}

static CScript VoteTokenOutput(const CScript& dest, const std::string& strName, CAmount nAmount)
{
    CScript script = dest;
    CAssetTransfer(strName, nAmount).ConstructTransaction(script);
    return script;
}

/**
 * A claim (nMintWanted, or all with fMintAll) and/or a cast of held tokens (nHeldToUse) by the token-controlled address in
 * options, tokens to destScript. Returns { psbt, complete, required_tokens, fee, minted, (txid) }.
 */
static UniValue BuildVoteTxFromAddress(CWallet* pwallet, const CVoteRecord& r, CAmount nMintWanted, bool fMintAll, CAmount nHeldToUse,
                                       const CScript& destScript, const UniValue& options)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    const std::string& strVote = r.reg.strName;
    const int nNext = chainActive.Height() + 1;
    const int nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    const std::string strAddress = options["from_address"].get_str();
    const CTxDestination dest = DecodeDestination(strAddress);
    const CScript holder = GetScriptForDestination(dest);
    if (!IsValidDestination(dest) || !holder.IsPayToAssetAuthHash())
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "from_address is not a token-controlled address");
    const VoteRightKey key(strVote, std::vector<unsigned char>(holder.begin(), holder.end()));
    {
        LOCK(mempool.cs);
        auto it = mempool.mapVoteClaimToHash.find(key);
        if (it != mempool.mapVoteClaimToHash.end() && (fMintAll || nMintWanted > 0))
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("A claim of %s for %s is waiting in the mempool (%s): one unconfirmed "
                "claim per vote and holder, claim the rest after it confirms", strVote, strAddress, it->second.GetHex()));
    }

    // What the address holds: snapshot coins of the source, and the vote token
    std::map<std::string, CAmount> mapSnapshot;
    CAmount nSnapshot = 0, nHeld = 0;
    for (const auto& item : HolderCoins(pwallet, holder, nAssetsV2Height)) {
        const bool fV2 = IsAssetsV2Coin(item.second.nHeight, nAssetsV2Height);
        std::string strName;
        CAmount nAmount = 0;
        if (!item.second.IsAsset(fV2) || !GetAssetInfoFromScript(item.second.out.scriptPubKey, strName, nAmount, fV2))
            continue;
        if (strName == strVote)
            nHeld += nAmount;
        else if (VoteTokenSourceMatches(r.reg.strSource, strName) && item.second.nHeight <= (uint32_t)r.nSnapshotHeight) {
            mapSnapshot[strName] += nAmount;
            nSnapshot += nAmount;
        }
    }
    if (nHeldToUse > nHeld)
        throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("%s holds %s of %s", strAddress, FormatMoney(nHeld), strVote));
    const bool fClaim = fMintAll || nMintWanted > 0;
    const CVoteRight right = voteRegistry.GetRight(strVote, holder);
    const auto Avail = [&](CAmount nSpent) {
        return VoteTokenRightsValue(right.nCredited + nSpent, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - right.nClaimed;
    };
    CAmount nMint = 0;
    AssetAuthSpendRequest spend;
    if (fClaim) {
        if (!r.InCreditWindow(nNext))
            throw JSONRPCError(RPC_INVALID_REQUEST, strprintf("Claims are possible in blocks %d to %d", r.nSnapshotHeight + 1, r.End()));
        const CAmount nAvail = Avail(nSnapshot);
        if (nAvail <= 0)
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Nothing to claim: %s has no rights in this vote, or all claimed", strAddress));
        if (!fMintAll && nMintWanted > nAvail)
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("%s can claim %s", strAddress, FormatMoney(nAvail)));
        nMint = fMintAll ? nAvail : nMintWanted;
        // The snapshot coins go back to the address; without them one of its coins authorises the claim
        for (const auto& a : mapSnapshot) {
            spend.vOuts.emplace_back(0, VoteTokenOutput(holder, a.first, a.second));
            spend.mapAssetsOut[a.first] = a.second;
        }
        spend.fNeedAddressInput = mapSnapshot.empty();
    }
    const size_t nTokenOut = spend.vOuts.size();
    spend.vOuts.emplace_back(0, VoteTokenOutput(destScript, strVote, nMint + nHeldToUse));
    if (nHeldToUse > 0) {
        spend.vOuts.back() = CTxOut(0, VoteTokenOutput(destScript, strVote, nMint + nHeldToUse));
        spend.mapAssetsOut[strVote] = nHeldToUse;
    }

    UniValue authOptions(UniValue::VOBJ);
    bool fBroadcast = true;
    std::string strFeeFrom = "address";
    for (const std::string& k : options.getKeys()) {
        if (k == "broadcast")
            fBroadcast = options[k].get_bool();
        else if (k == "fee_from")
            strFeeFrom = options[k].get_str();
        else if (k != "from_address")
            authOptions.pushKV(k, options[k]);
    }
    if (strFeeFrom != "address" && strFeeFrom != "wallet")
        throw JSONRPCError(RPC_INVALID_PARAMETER, "fee_from must be \"address\" or \"wallet\"");
    authOptions.pushKV("fee_from", strFeeFrom == "address" ? "vault" : "wallet"); // "vault": the builder's older name, still taken
    AssetAuthSpendResult built = BuildAssetAuthSpend(pwallet, strAddress, spend, authOptions);

    if (fClaim) {
        // The builder picks the address's coins: count the snapshot coins it took, and mint what they and the credit allow
        CAmount nSpent = 0;
        for (const CTxIn& in : built.mtx.vin) {
            const Coin& coin = pcoinsTip->AccessCoin(in.prevout);
            const bool fV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
            std::string strName;
            CAmount nAmount = 0;
            if (!coin.IsSpent() && coin.nHeight <= (uint32_t)r.nSnapshotHeight && VoteTokenHolder(coin, fV2) == holder &&
                coin.IsAsset(fV2) && GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, fV2) &&
                VoteTokenSourceMatches(r.reg.strSource, strName))
                nSpent += nAmount;
        }
        const CAmount nAvail = Avail(nSpent);
        if (nAvail < nMint) {
            if (!fMintAll || nAvail <= 0)
                throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("%s can claim %s with the coins chosen", strAddress, FormatMoney(std::max<CAmount>(nAvail, 0))));
            nMint = nAvail;
        }
        const CScript out = VoteTokenOutput(destScript, strVote, nMint + nHeldToUse);
        for (CTxOut& txout : built.mtx.vout)
            if (txout.scriptPubKey == spend.vOuts[nTokenOut].scriptPubKey)
                txout.scriptPubKey = out;
    }

    // The vote token rules of the next block, after the mempool
    {
        CCoinsViewMemPool viewPool(pcoinsTip, mempool);
        CCoinsViewCache view(&viewPool);
        std::set<VoteRightKey> setHolders;
        std::string strError;
        LOCK(mempool.cs);
        const CTransaction tx(built.mtx);
        const VotePriorTxs vPrior = VoteTokenMempoolAncestors(tx, mempool, pcoinsTip);
        if (!CheckVoteTokenMempoolTx(tx, view, GetCurrentAssetCache(), nNext, nAssetsV2Height, setHolders, strError, &vPrior))
            throw JSONRPCError(RPC_VERIFY_REJECTED, strError);
    }

    PartiallySignedTransaction psbt(built.mtx);
    psbt.SetChain(GetParams().GenesisBlock().GetHash());
    FillPSBTInputsFromChain(psbt);
    bool fComplete = false;
    std::vector<PSBTInputStatus> statuses;
    std::string strError;
    if (!FillPSBT(pwallet, psbt, SIGHASH_ALL, true, true, true, fComplete, statuses, strError))
        throw JSONRPCError(RPC_WALLET_ERROR, strError);
    UniValue o(UniValue::VOBJ);
    o.pushKV("psbt", EncodeBase64PSBT(psbt));
    o.pushKV("complete", fComplete);
    o.pushKV("required_tokens", built.requiredTokens);
    o.pushKV("fee", ValueFromAmount(built.nFee));
    o.pushKV("minted", ValueFromAmount(nMint));
    if (nHeldToUse > 0)
        o.pushKV("cast", ValueFromAmount(nHeldToUse + nMint));
    if (fComplete && fBroadcast) {
        CMutableTransaction mtx;
        if (!FinalizeAndExtractPSBT(psbt, mtx))
            throw JSONRPCError(RPC_WALLET_ERROR, "The transaction could not be finalized");
        CWalletTx wtx;
        wtx.fTimeReceivedIsTxTime = true;
        wtx.BindWallet(pwallet);
        wtx.SetTx(MakeTransactionRef(std::move(mtx)));
        CReserveKey reservekey(pwallet);
        CValidationState state;
        if (!pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
            throw JSONRPCError(RPC_WALLET_ERROR, strprintf("The transaction was rejected: %s", state.GetRejectReason()));
        o.pushKV("txid", wtx.GetHash().GetHex());
    }
    return o;
}

UniValue claimvotetokens(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 5)
        throw std::runtime_error(
            "claimvotetokens \"vote_name\" ( \"to_address\" amount [\"address\",...] options )\n"
            "\nTurns the claim rights of the wallet's holders into vote tokens: spends their snapshot coins of the source back to the\n"
            "same addresses and mints what the rights are worth. Holders with credited rights only need any coin to sign with.\n"
            + HelpRequiringPassphrase(pwallet) +
            "\nArguments:\n"
            "1. \"vote_name\"     (string, required)\n"
            "2. \"to_address\"    (string, optional) where the tokens go; default a new wallet address. A tally address casts at once\n"
            "3. amount          (numeric, optional) default everything claimable\n"
            "4. addresses       (array, optional) only these holders\n"
            "5. options         (object, optional) to claim as a token-controlled address:\n"
            + strVoteFromAddressHelp +
            "\nResult:\n"
            "{ \"txid\", \"minted\" }\n"
            "With from_address: { \"psbt\", \"complete\", \"required_tokens\", \"fee\", \"minted\", \"txid\" (when sent) }\n"
            "\nExamples:\n"
            + HelpExampleCli("claimvotetokens", "\"ACME^BOARD\""));
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureVoteTokensActive();
    EnsureWalletIsUnlocked(pwallet);
    CVoteRecord r = GetVoteOrThrow(request.params[0].get_str());
    if (!r.InCreditWindow(chainActive.Height() + 1))
        throw JSONRPCError(RPC_INVALID_REQUEST, strprintf("Claims are possible in blocks %d to %d", r.nSnapshotHeight + 1, r.End()));
    CScript dest;
    if (request.params.size() > 1 && !request.params[1].isNull() && !request.params[1].get_str().empty()) {
        CTxDestination d = DecodeDestination(request.params[1].get_str());
        if (!IsValidDestination(d))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid to_address");
        dest = GetScriptForDestination(d);
    } else {
        dest = NewWalletScript(pwallet);
    }
    bool fAll = true;
    CAmount nAmount = 0;
    if (request.params.size() > 2 && !request.params[2].isNull()) {
        nAmount = AmountFromValue(request.params[2]);
        fAll = false;
    }
    std::set<CScript> setAddresses;
    if (request.params.size() > 3 && !request.params[3].isNull())
        setAddresses = AddressesParam(request.params[3].get_array());
    if (request.params.size() > 4 && VoteFromAddress(request.params[4])) {
        if (!setAddresses.empty())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "addresses and from_address can't be used together");
        return BuildVoteTxFromAddress(pwallet, r, nAmount, fAll, 0, dest, request.params[4]);
    }
    CAmount nMinted = 0;
    const std::string txid = BuildVoteTx(pwallet, r, nAmount, fAll, 0, dest, setAddresses.empty() ? nullptr : &setAddresses, nMinted);
    UniValue result(UniValue::VOBJ);
    result.pushKV("txid", txid);
    result.pushKV("minted", ValueFromAmount(nMinted));
    return result;
}

UniValue castvotetoken(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 5)
        throw std::runtime_error(
            "castvotetoken \"vote_name\" option ( amount claim options )\n"
            "\nCasts vote tokens: sends them to the tally address of the option. Final: nobody can spend a tally address.\n"
            + HelpRequiringPassphrase(pwallet) +
            "\nArguments:\n"
            "1. \"vote_name\"   (string, required)\n"
            "2. option        (numeric, required) the option, from 0\n"
            "3. amount        (numeric, optional) default everything the wallet holds and (with claim) can claim\n"
            "4. claim         (boolean, optional, default=true) claim the wallet's rights in the same transaction\n"
            "5. options       (object, optional) to cast as a token-controlled address (its tokens, and its rights with claim):\n"
            + strVoteFromAddressHelp +
            "\nResult:\n"
            "{ \"txid\", \"cast\", \"minted\", \"tally_address\" }\n"
            "\nExamples:\n"
            + HelpExampleCli("castvotetoken", "\"ACME^BOARD\" 1"));
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureVoteTokensActive();
    EnsureWalletIsUnlocked(pwallet);
    CVoteRecord r = GetVoteOrThrow(request.params[0].get_str());
    const int nOption = request.params[1].get_int();
    if (nOption < 0 || nOption >= r.reg.nOptions)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("The vote has options 0 to %d", r.reg.nOptions - 1));
    if (r.IsExpired(chainActive.Height() + 1))
        throw JSONRPCError(RPC_INVALID_REQUEST, "The vote has ended");
    bool fClaim = true;
    if (request.params.size() > 3 && !request.params[3].isNull())
        fClaim = request.params[3].get_bool();
    if (!r.InCreditWindow(chainActive.Height() + 1))
        fClaim = false;

    // What the wallet holds of the token
    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);
    CAmount nHeld = 0;
    if (mapAssetCoins.count(r.reg.strName))
        for (const COutput& out : mapAssetCoins.at(r.reg.strName)) {
            CAssetOutputEntry data;
            if (!out.tx->tx->vout[out.i].scriptPubKey.IsAssetAuthScript() && GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
                nHeld += data.nAmount;
        }
    const CScript tally = VoteTokenTallyScript(r.reg.strName, nOption);
    if (request.params.size() > 4 && VoteFromAddress(request.params[4])) {
        CTxDestination dTally;
        ExtractDestination(tally, dTally);
        const UniValue& options = request.params[4];
        const CScript holder = GetScriptForDestination(DecodeDestination(options["from_address"].get_str()));
        CAmount nHeldAt = 0;
        for (const auto& item : HolderCoins(pwallet, holder, GetAssetsV2Height(chainActive.Tip()))) {
            std::string strName;
            CAmount nAmount = 0;
            if (GetAssetInfoFromScript(item.second.out.scriptPubKey, strName, nAmount) && strName == r.reg.strName)
                nHeldAt += nAmount;
        }
        UniValue o;
        if (request.params.size() > 2 && !request.params[2].isNull()) {
            const CAmount nAmount = AmountFromValue(request.params[2]);
            const CAmount nFromHeld = std::min(nAmount, nHeldAt);
            if (nAmount - nFromHeld > 0 && !fClaim)
                throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("The address holds %s", FormatMoney(nHeldAt)));
            o = BuildVoteTxFromAddress(pwallet, r, nAmount - nFromHeld, false, nFromHeld, tally, options);
        } else if (fClaim) {
            try {
                o = BuildVoteTxFromAddress(pwallet, r, 0, true, nHeldAt, tally, options);
            } catch (const UniValue& e) {
                if (nHeldAt <= 0)
                    throw;
                o = BuildVoteTxFromAddress(pwallet, r, 0, false, nHeldAt, tally, options);
            }
        } else {
            if (nHeldAt <= 0)
                throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "The address holds none of this vote token");
            o = BuildVoteTxFromAddress(pwallet, r, 0, false, nHeldAt, tally, options);
        }
        o.pushKV("tally_address", EncodeDestination(dTally));
        return o;
    }
    CAmount nMinted = 0;
    std::string txid;
    if (request.params.size() > 2 && !request.params[2].isNull()) {
        const CAmount nAmount = AmountFromValue(request.params[2]);
        const CAmount nFromHeld = std::min(nAmount, nHeld);
        const CAmount nToMint = nAmount - nFromHeld;
        if (nToMint > 0 && !fClaim)
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("The wallet holds %s", FormatMoney(nHeld)));
        txid = BuildVoteTx(pwallet, r, nToMint, false, nFromHeld, tally, nullptr, nMinted);
    } else {
        if (fClaim) {
            try {
                txid = BuildVoteTx(pwallet, r, 0, true, nHeld, tally, nullptr, nMinted);
            } catch (const UniValue& e) {
                if (nHeld <= 0)
                    throw;
                txid = BuildVoteTx(pwallet, r, 0, false, nHeld, tally, nullptr, nMinted);
            }
        } else {
            if (nHeld <= 0)
                throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "The wallet holds none of this vote token");
            txid = BuildVoteTx(pwallet, r, 0, false, nHeld, tally, nullptr, nMinted);
        }
    }
    CTxDestination dest;
    ExtractDestination(tally, dest);
    UniValue result(UniValue::VOBJ);
    result.pushKV("txid", txid);
    result.pushKV("minted", ValueFromAmount(nMinted));
    result.pushKV("tally_address", EncodeDestination(dest));
    return result;
}

UniValue listvotetokenbalances(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;
    if (request.fHelp || request.params.size() > 1)
        throw std::runtime_error(
            "listvotetokenbalances ( \"vote_name\" )\n"
            "\nThe wallet's vote tokens and claim rights per vote, with the state of each vote.\n"
            "\nArguments:\n"
            "1. \"vote_name\"       (string, optional) only this vote token, BASE^PART\n"
            "\nResult:\n"
            "[ { \"name\", \"state\", \"held\", \"credited\", \"claimed\", \"claimable\", \"end_height\" } ]\n"
            "\nExamples:\n"
            + HelpExampleCli("listvotetokenbalances", ""));
    LOCK2(cs_main, pwallet->cs_wallet);
    std::string strOnly;
    if (request.params.size() > 0 && !request.params[0].isNull())
        strOnly = request.params[0].get_str();
    const int nNext = chainActive.Height() + 1;
    const int nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    std::vector<COutput> vCoins;
    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    pwallet->AvailableCoinsAll(vCoins, mapAssetCoins, false, true, false);
    UniValue arr(UniValue::VARR);
    for (const auto& item : voteRegistry.mapVotes) {
        const CVoteRecord& r = item.second;
        if (!strOnly.empty() && item.first != strOnly)
            continue;
        CAmount nHeld = 0;
        if (mapAssetCoins.count(item.first))
            for (const COutput& out : mapAssetCoins.at(item.first)) {
                CAssetOutputEntry data;
                if (GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
                    nHeld += data.nAmount;
            }
        // Rights: credited rows of the wallet's holders, plus their snapshot coins
        std::map<CScript, CAmount> mapSnapshot;
        for (const auto& coins : mapAssetCoins) {
            if (!VoteTokenSourceMatches(r.reg.strSource, coins.first))
                continue;
            for (const COutput& out : coins.second) {
                const Coin& coin = pcoinsTip->AccessCoin(COutPoint(out.tx->GetHash(), out.i));
                if (coin.IsSpent() || coin.nHeight > (uint32_t)r.nSnapshotHeight)
                    continue;
                const bool fV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
                std::string strName;
                CAmount nAmount;
                if (GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, fV2))
                    mapSnapshot[VoteTokenHolder(coin, fV2)] += nAmount;
            }
        }
        CAmount nCredited = 0, nClaimed = 0, nClaimable = 0;
        std::set<CScript> seen;
        for (auto it = voteRegistry.mapRights.lower_bound(VoteRightKey(item.first, std::vector<unsigned char>()));
             it != voteRegistry.mapRights.end() && it->first.first == item.first; ++it) {
            const CScript holder(it->first.second.begin(), it->first.second.end());
            if (!(::IsMine(*pwallet, holder) & ISMINE_SPENDABLE))
                continue;
            seen.insert(holder);
            nCredited += it->second.nCredited;
            nClaimed += it->second.nClaimed;
            nClaimable += std::max<CAmount>(0, VoteTokenRightsValue(it->second.nCredited + mapSnapshot[holder], r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - it->second.nClaimed);
        }
        for (const auto& s : mapSnapshot)
            if (!seen.count(s.first))
                nClaimable += VoteTokenRightsValue(s.second, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits);
        if (!r.InCreditWindow(nNext))
            nClaimable = 0;
        if (nHeld == 0 && nCredited == 0 && nClaimable == 0 && strOnly.empty())
            continue;
        UniValue o(UniValue::VOBJ);
        o.pushKV("name", item.first);
        o.pushKV("source", r.reg.strSource);
        o.pushKV("state", nNext <= r.nSnapshotHeight ? "before_snapshot" : nNext <= r.End() ? "open" : r.fPruned ? "pruned" : "expired");
        o.pushKV("held", ValueFromAmount(nHeld));
        o.pushKV("credited", ValueFromAmount(nCredited));
        o.pushKV("claimed", ValueFromAmount(nClaimed));
        o.pushKV("claimable", ValueFromAmount(nClaimable));
        o.pushKV("end_height", r.End());
        arr.push_back(o);
    }
    return arr;
}
#endif

static const CRPCCommand commands[] =
{ //  category              name                            actor (function)               argNames
  //  --------------------- ------------------------------- ------------------------------ ----------
    { "votetokens",         "votetokenregistrationscript",  &votetokenregistrationscript,  {"source", "part", "options", "end_height", "settings"} },
    { "votetokens",         "getvotetoken",                 &getvotetoken,                 {"vote_name"} },
    { "votetokens",         "listvotetokens",               &listvotetokens,               {"source", "include_expired"} },
    { "votetokens",         "getvotetokentally",            &getvotetokentally,            {"vote_name", "with_snapshot"} },
    { "votetokens",         "getvotetokenrights",           &getvotetokenrights,           {"vote_name", "address"} },
#ifdef ENABLE_WALLET
    { "votetokens",         "issuevotetoken",               &issuevotetoken,               {"source", "part", "options", "end_height", "settings"} },
    { "votetokens",         "claimvotetokens",              &claimvotetokens,              {"vote_name", "to_address", "amount", "addresses", "options"} },
    { "votetokens",         "castvotetoken",                &castvotetoken,                {"vote_name", "option", "amount", "claim", "options"} },
    { "votetokens",         "listvotetokenbalances",        &listvotetokenbalances,        {"vote_name"} },
#endif
};

void RegisterVoteTokenRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
