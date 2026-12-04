// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// RPCs of fee_split: the split of asset fees, the future-miner pool and the community fund. The same names, arguments,
// results and errors on Ravencoin and Evrmore. docs/proposals/fee-split.md section 11.

#include <assets/feesplit.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/validation.h>
#include <core_io.h>
#include <policy/policy.h>
#include <rpc/safemode.h>
#include <rpc/server.h>
#include <script/standard.h>
#include <txmempool.h>
#include <univalue.h>
#include <util.h>
#include <utilmoneystr.h>
#include <utilstrencodings.h>
#include <validation.h>
#ifdef ENABLE_WALLET
#include <net.h>
#include <wallet/coincontrol.h>
#include <wallet/fees.h>
#include <wallet/rpcwallet.h>
#include <wallet/wallet.h>
#endif

#include <algorithm>

static const std::string FEE_SPLIT_NOT_ACTIVE = "fee_split is not active";

static void EnsureFeeSplitActive()
{
    if (!IsFeeSplitActiveAfter(chainActive.Tip()))
        throw JSONRPCError(RPC_INVALID_REQUEST, FEE_SPLIT_NOT_ACTIVE);
}

static uint256 TxidParam(const UniValue& v, const std::string& strName)
{
    const std::string s = v.get_str();
    if (s.size() != 64 || !IsHex(s))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strName + " must be a transaction id (64 hex characters)");
    return uint256S(s);
}

static CFundProposal GetProposalOrThrow(const uint256& txid)
{
    auto it = feeSplitRegistry.mapProposals.find(txid);
    if (it == feeSplitRegistry.mapProposals.end())
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Unknown fund proposal: " + txid.GetHex());
    return it->second;
}

static std::string ElectorateName(uint8_t n)
{
    switch ((FundElectorate)n) {
    case FundElectorate::COIN_AGE: return "coin_age";
    case FundElectorate::COIN_AGE_MINER_VETO: return "coin_age_miner_veto";
    }
    return "unknown";
}

static UniValue SharesJSON(const Consensus::Params& p)
{
    UniValue shares(UniValue::VOBJ);
    shares.push_back(Pair("burn", p.nFeeSplitBurnBps / 100.0));
    shares.push_back(Pair("pool", p.nFeeSplitPoolBps / 100.0));
    shares.push_back(Pair("fund", p.nFeeSplitFundBps / 100.0));
    return shares;
}

static UniValue getfeesplitinfo(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
            "getfeesplitinfo\n"
            "\nThe split of asset fees (fee_split): the future-miner pool, the community fund and the totals, at the tip.\n"
            "Asset fees are paid to the fee burn addresses as before; once active, consensus burns one share, adds one\n"
            "to the pool (paid to miners through the coinbase, a fixed fraction per block) and one to the fund.\n"
            "\nResult:\n"
            "{\n"
            "  \"active\": true|false,     (boolean) fee_split rules apply to the next block\n"
            "  \"height\": n,              (numeric) the tip\n"
            "  \"shares\": {\"burn\", \"pool\", \"fund\"}, (numeric) percent of every fee\n"
            "  \"pool\": {\"balance\", \"next_payout\", \"release_blocks\", \"half_life_blocks\", \"paid\", \"returned\"},\n"
            "  \"fund\": {\"balance\", \"cap_period\", \"cap_base\", \"cap\", \"spent\", \"available\", \"period_ends\"},\n"
            "  \"totals\": {\"fees\", \"burned\", \"to_pool\", \"to_fund\", \"deposits\", \"donations_pool\", \"donations_fund\"},\n"
            "  \"electorate\": \"name\",     (string) who votes on fund proposals\n"
            "  \"state_hash\": \"hex\"       (string) SHA256 of the whole state; equal on nodes at the same tip\n"
            "}\n"
            + HelpExampleCli("getfeesplitinfo", "") + HelpExampleRpc("getfeesplitinfo", ""));
    LOCK(cs_main);
    const Consensus::Params& params = GetParams().GetConsensus();
    const CFeeSplitScalars& s = feeSplitRegistry.scalars;
    const int nNext = chainActive.Height() + 1;
    UniValue r(UniValue::VOBJ);
    r.push_back(Pair("active", IsFeeSplitActiveAfter(chainActive.Tip())));
    r.push_back(Pair("height", chainActive.Height()));
    r.push_back(Pair("shares", SharesJSON(params)));
    UniValue pool(UniValue::VOBJ);
    pool.push_back(Pair("balance", ValueFromAmount(s.nPool)));
    pool.push_back(Pair("next_payout", ValueFromAmount(FeeSplitNextPayout())));
    pool.push_back(Pair("release_blocks", params.nFeePoolReleaseBlocks));
    pool.push_back(Pair("half_life_blocks", (int64_t)(params.nFeePoolReleaseBlocks * 0.6931471805599453 + 0.5)));
    pool.push_back(Pair("paid", ValueFromAmount(s.nPoolPaid)));
    pool.push_back(Pair("returned", ValueFromAmount(s.nPoolReturned)));
    r.push_back(Pair("pool", pool));
    // The cap as the next block sees it (a new period starts with the fund as it is)
    CFeeSplitView view(&feeSplitRegistry);
    FeeSplitBeginBlock(params, nNext, view);
    const CAmount nCap = view.scalars.Cap(params);
    UniValue fund(UniValue::VOBJ);
    fund.push_back(Pair("balance", ValueFromAmount(s.nFund)));
    fund.push_back(Pair("cap_period", view.scalars.nCapPeriod));
    fund.push_back(Pair("cap_base", ValueFromAmount(view.scalars.nCapBase)));
    fund.push_back(Pair("cap", ValueFromAmount(nCap)));
    fund.push_back(Pair("spent", ValueFromAmount(view.scalars.nSpent)));
    fund.push_back(Pair("available", ValueFromAmount(std::max<CAmount>(0, std::min(s.nFund, nCap - view.scalars.nSpent)))));
    fund.push_back(Pair("period_ends", (int64_t)(view.scalars.nCapPeriod + 1) * params.nFundCapPeriod - 1));
    r.push_back(Pair("fund", fund));
    UniValue totals(UniValue::VOBJ);
    totals.push_back(Pair("fees", ValueFromAmount(s.nFees)));
    totals.push_back(Pair("burned", ValueFromAmount(s.nBurned)));
    totals.push_back(Pair("to_pool", ValueFromAmount(s.nToPool)));
    totals.push_back(Pair("to_fund", ValueFromAmount(s.nToFund)));
    totals.push_back(Pair("deposits", ValueFromAmount(s.nDeposits)));
    totals.push_back(Pair("donations_pool", ValueFromAmount(s.nDonationsPool)));
    totals.push_back(Pair("donations_fund", ValueFromAmount(s.nDonationsFund)));
    r.push_back(Pair("totals", totals));
    r.push_back(Pair("electorate", ElectorateName(params.nFundElectorate)));
    r.push_back(Pair("state_hash", feeSplitRegistry.StateHash().GetHex()));
    return r;
}

static UniValue getfeesplitamounts(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getfeesplitamounts amount\n"
            "\nHow fee_split divides an asset fee of this size (rounded down for pool and fund; the rest is burned).\n"
            "\nArguments:\n1. amount   (numeric, required) the fee in coins\n"
            "\nResult:\n{\"amount\", \"burn\", \"pool\", \"fund\"}\n"
            + HelpExampleCli("getfeesplitamounts", "500"));
    const CAmount nAmount = AmountFromValue(request.params[0]);
    CAmount nBurn, nPool, nFund;
    FeeSplitAmounts(GetParams().GetConsensus(), nAmount, nBurn, nPool, nFund);
    UniValue r(UniValue::VOBJ);
    r.push_back(Pair("amount", ValueFromAmount(nAmount)));
    r.push_back(Pair("burn", ValueFromAmount(nBurn)));
    r.push_back(Pair("pool", ValueFromAmount(nPool)));
    r.push_back(Pair("fund", ValueFromAmount(nFund)));
    return r;
}

static UniValue getfundinfo(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
            "getfundinfo\n"
            "\nThe community fund (fee_split) and its rules: balance, this period's cap, open proposals, windows,\n"
            "quorum, approval and veto thresholds.\n"
            "\nResult:\n{\"balance\", \"cap\", \"spent\", \"available\", \"open\", \"max_open\", \"deposit\", \"vote_blocks\",\n"
            " \"objection_blocks\", \"execute_blocks\", \"cap_period\", \"cap_bps\", \"quorum_bps\", \"threshold_bps\", \"veto_bps\", \"electorate\", \"active\"}\n"
            + HelpExampleCli("getfundinfo", ""));
    LOCK(cs_main);
    const Consensus::Params& params = GetParams().GetConsensus();
    const int nNext = chainActive.Height() + 1;
    CFeeSplitView view(&feeSplitRegistry);
    FeeSplitBeginBlock(params, nNext, view);
    const CAmount nCap = view.scalars.Cap(params);
    UniValue r(UniValue::VOBJ);
    r.push_back(Pair("balance", ValueFromAmount(view.scalars.nFund)));
    r.push_back(Pair("cap", ValueFromAmount(nCap)));
    r.push_back(Pair("spent", ValueFromAmount(view.scalars.nSpent)));
    r.push_back(Pair("available", ValueFromAmount(std::max<CAmount>(0, std::min(view.scalars.nFund, nCap - view.scalars.nSpent)))));
    r.push_back(Pair("open", view.CountOpen(params, nNext)));
    r.push_back(Pair("max_open", params.nFundMaxOpen));
    r.push_back(Pair("deposit", ValueFromAmount(params.nFundProposalDeposit)));
    r.push_back(Pair("vote_blocks", params.nFundVoteBlocks));
    r.push_back(Pair("objection_blocks", params.nFundObjectionBlocks));
    r.push_back(Pair("execute_blocks", params.nFundExecuteBlocks));
    r.push_back(Pair("cap_period", params.nFundCapPeriod));
    r.push_back(Pair("cap_bps", params.nFundCapBps));
    r.push_back(Pair("quorum_bps", params.nFundQuorumBps));
    r.push_back(Pair("threshold_bps", params.nFundThresholdBps));
    r.push_back(Pair("veto_bps", params.nFundVetoBps));
    r.push_back(Pair("electorate", ElectorateName(params.nFundElectorate)));
    r.push_back(Pair("active", IsFeeSplitActiveAfter(chainActive.Tip())));
    return r;
}

static UniValue listfundproposals(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 1)
        throw std::runtime_error(
            "listfundproposals ( \"status\" )\n"
            "\nCommunity fund proposals, newest first, with their status for the next block.\n"
            "\nArguments:\n1. \"status\"  (string, optional) voting, rejected, objection, vetoed, payable, executed, expired,\n"
            "              or \"open\" (voting, objection and payable)\n"
            "\nResult:\n[ proposal objects as getfundproposal ]\n"
            + HelpExampleCli("listfundproposals", "") + HelpExampleCli("listfundproposals", "\"open\""));
    LOCK(cs_main);
    const Consensus::Params& params = GetParams().GetConsensus();
    const int nNext = chainActive.Height() + 1;
    bool fFilter = false, fOpen = false;
    FundStatus filter = FundStatus::VOTING;
    if (request.params.size() > 0 && !request.params[0].isNull()) {
        const std::string s = request.params[0].get_str();
        if (s == "open")
            fOpen = true;
        else if (!FundStatusFromName(s, filter))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Unknown status: " + s);
        fFilter = !fOpen;
    }
    std::vector<const CFundProposal*> v;
    for (const auto& item : feeSplitRegistry.mapProposals) {
        const CFundProposal& p = item.second;
        if (fOpen && !p.IsOpen(params, nNext))
            continue;
        if (fFilter && p.Status(params, nNext) != filter)
            continue;
        v.push_back(&p);
    }
    std::sort(v.begin(), v.end(), [](const CFundProposal* a, const CFundProposal* b) {
        return a->nHeight != b->nHeight ? a->nHeight > b->nHeight : a->txid < b->txid;
    });
    UniValue r(UniValue::VARR);
    for (const CFundProposal* p : v)
        r.push_back(FundProposalToJSON(*p, nNext));
    return r;
}

static UniValue getfundproposal(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getfundproposal \"txid\"\n"
            "\nOne community fund proposal, with its status for the next block.\n"
            "\nArguments:\n1. \"txid\"   (string, required) the proposal's transaction\n"
            "\nResult:\n"
            "{\n"
            "  \"txid\", \"height\", \"amount\", \"payee\", \"document_hash\", \"title\", \"deposit\",\n"
            "  \"status\": \"voting|rejected|objection|vetoed|payable|executed|expired\",\n"
            "  \"vote_end\", \"objection_end\", \"execute_end\", (numeric) last heights of the windows\n"
            "  \"yes\", \"no\", \"abstain\", \"cast\", \"quorum\", \"quorum_met\", \"approval_bps\", \"passed\",\n"
            "  \"vetoes\", \"veto_needed\", \"executed_height\"\n"
            "}\n"
            + HelpExampleCli("getfundproposal", "\"txid\""));
    LOCK(cs_main);
    return FundProposalToJSON(GetProposalOrThrow(TxidParam(request.params[0], "txid")), chainActive.Height() + 1);
}

static UniValue setfundveto(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 2)
        throw std::runtime_error(
            "setfundveto \"txid\" ( veto )\n"
            "\nMiner veto (electorate coin_age_miner_veto): blocks this node builds (generate, getblocktemplate's\n"
            "feesplit.veto_scripts) veto the proposal during its objection window. Not kept across restarts; use\n"
            "-fundveto=<txid> for that.\n"
            "\nArguments:\n1. \"txid\"  (string, required) the proposal\n2. veto    (boolean, optional, default true)\n"
            "\nResult:\n{\"txid\", \"veto\"}\n"
            + HelpExampleCli("setfundveto", "\"txid\" true"));
    const uint256 txid = TxidParam(request.params[0], "txid");
    const bool fVeto = request.params.size() < 2 || request.params[1].isNull() || request.params[1].get_bool();
    SetFundVeto(txid, fVeto);
    UniValue r(UniValue::VOBJ);
    r.push_back(Pair("txid", txid.GetHex()));
    r.push_back(Pair("veto", fVeto));
    return r;
}

static UniValue listfundvetoes(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
            "listfundvetoes\n\nThe proposals this node's miner vetoes (setfundveto and -fundveto).\n"
            "\nResult:\n[\"txid\", ...]\n" + HelpExampleCli("listfundvetoes", ""));
    UniValue r(UniValue::VARR);
    for (const uint256& txid : GetFundVetoes())
        r.push_back(txid.GetHex());
    return r;
}

#ifdef ENABLE_WALLET
namespace {
CWallet* FundWallet(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return nullptr;
    return pwallet;
}

CScript NewWalletScript(CWallet* pwallet)
{
    if (!pwallet->IsLocked())
        pwallet->TopUpKeyPool();
    CPubKey newKey;
    if (!pwallet->GetKeyFromPool(newKey))
        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
    pwallet->SetAddressBook(newKey.GetID(), "", "receive");
    return GetScriptForDestination(newKey.GetID());
}

/**
 * Build, check (consensus rules of fee_split for the next block) and send a transaction: vFixed inputs first, then
 * wallet coins as needed (unless fOnlyFixed); vOut outputs; nRelease coin taken from the fund (EXECUTE). The rest goes
 * back to a new wallet address. Returns the txid.
 */
uint256 SendFundTransaction(CWallet* pwallet, const std::vector<COutPoint>& vFixed, const std::vector<CTxOut>& vOut, CAmount nRelease, bool fOnlyFixed)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    const CScript changeScript = NewWalletScript(pwallet);
    std::vector<COutput> vCoins;
    pwallet->AvailableCoins(vCoins, true);
    std::sort(vCoins.begin(), vCoins.end(), [](const COutput& a, const COutput& b) {
        return a.tx->tx->vout[a.i].nValue > b.tx->tx->vout[b.i].nValue;
    });
    std::set<COutPoint> setFixed(vFixed.begin(), vFixed.end());
    CCoinControl coinControl;
    CMutableTransaction mtx;
    CAmount nFeeNeeded = 0;
    for (int nRound = 0;; nRound++) {
        if (nRound == 20)
            throw JSONRPCError(RPC_WALLET_ERROR, "Could not settle the fee");
        mtx = CMutableTransaction();
        for (const COutPoint& op : vFixed)
            mtx.vin.emplace_back(op);
        mtx.vout = vOut;
        CAmount nOut = 0;
        for (const CTxOut& out : mtx.vout)
            nOut += out.nValue;
        CAmount nIn = nRelease;
        for (const CTxIn& in : mtx.vin) {
            const CWalletTx* wtx = pwallet->GetWalletTx(in.prevout.hash);
            if (!wtx)
                throw JSONRPCError(RPC_WALLET_ERROR, "Input not in the wallet");
            nIn += wtx->tx->vout[in.prevout.n].nValue;
        }
        const CAmount nNeed = nOut + nFeeNeeded;
        for (const COutput& c : vCoins) {
            if (fOnlyFixed || nIn >= nNeed)
                break;
            const COutPoint op(c.tx->GetHash(), c.i);
            if (setFixed.count(op) || !c.fSpendable)
                continue;
            mtx.vin.emplace_back(op);
            nIn += c.tx->tx->vout[c.i].nValue;
        }
        if (nIn < nNeed)
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds: %s needed, %s available", FormatMoney(nNeed), FormatMoney(nIn)));
        CTxOut change(nIn - nNeed, changeScript);
        if (change.nValue > 0 && !IsDust(change, ::dustRelayFee))
            mtx.vout.push_back(change);
        else if (fOnlyFixed && vOut.size() == 1)
            throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "These coins don't cover the fee");
        if (!pwallet->SignTransaction(mtx))
            throw JSONRPCError(RPC_WALLET_ERROR, "Signing the transaction failed");
        const unsigned int nBytes = ::GetSerializeSize(mtx, SER_NETWORK, PROTOCOL_VERSION);
        const CAmount nFeeMin = GetMinimumFee(nBytes, coinControl, ::mempool, ::feeEstimator, nullptr);
        CAmount nPaid = nIn;
        for (const CTxOut& out : mtx.vout)
            nPaid -= out.nValue;
        if (nPaid >= nFeeMin)
            break;
        nFeeNeeded = nFeeMin;
    }

    // fee_split's own checks against the next block, so that the wallet keeps no transaction the mempool refuses
    std::vector<Coin> vSpent;
    {
        LOCK(mempool.cs);
        CCoinsViewMemPool viewMempool(pcoinsTip, mempool);
        for (const CTxIn& in : mtx.vin) {
            Coin coin;
            if (!viewMempool.GetCoin(in.prevout, coin))
                throw JSONRPCError(RPC_WALLET_ERROR, "An input is not available");
            vSpent.push_back(coin);
        }
    }
    std::string strReject;
    const CTransaction txCheck(mtx);
    if (!FeeSplitCheckTxNextBlock(txCheck, vSpent, strReject))
        throw JSONRPCError(RPC_VERIFY_REJECTED, strReject);
    // One unconfirmed proposal and one unconfirmed execution at a time (FM-3)
    CFundPayload mine;
    if (FindFundPayload(txCheck, mine, strReject) >= 0 && (mine.nOp == FUND_OP_PROPOSE || mine.nOp == FUND_OP_EXECUTE)) {
        LOCK(mempool.cs);
        for (CTxMemPool::txiter it = mempool.mapTx.begin(); it != mempool.mapTx.end(); ++it) {
            CFundPayload other;
            if (FindFundPayload(it->GetTx(), other, strReject) >= 0 && other.nOp == mine.nOp)
                throw JSONRPCError(RPC_VERIFY_REJECTED, std::string(mine.nOp == FUND_OP_PROPOSE ? "fund-proposal-in-mempool" : "fund-execute-in-mempool") +
                    ": one at a time, " + it->GetTx().GetHash().GetHex() + " waits for a block");
        }
    }

    CWalletTx wtx;
    wtx.fTimeReceivedIsTxTime = true;
    wtx.BindWallet(pwallet);
    wtx.SetTx(MakeTransactionRef(std::move(mtx)));
    CReserveKey reservekey(pwallet);
    CValidationState state;
    if (!pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
        throw JSONRPCError(RPC_VERIFY_REJECTED, state.GetRejectReason().empty() ? "the transaction was rejected" : state.GetRejectReason());
    if (state.IsInvalid())
        throw JSONRPCError(RPC_VERIFY_REJECTED, state.GetRejectReason());
    return wtx.GetHash();
}

CScript PayeeScript(const std::string& strAddress)
{
    CTxDestination dest = DecodeDestination(strAddress);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address: " + strAddress);
    CScript script = GetScriptForDestination(dest);
    if (!script.IsPayToPublicKeyHash() || script.size() != 25) {
        if (!script.IsPayToScriptHash())
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "The payee must be a key-hash or script-hash address");
    }
    return script;
}
} // namespace

static UniValue createfundproposal(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 4 || request.params.size() > 5)
        throw std::runtime_error(
            "createfundproposal amount \"payee_address\" \"title\" \"document_hash\" ( deposit )\n"
            "\nProposes a payment from the community fund (fee_split). Anyone may propose; the deposit goes to the fund\n"
            "and is not returned. Holders vote for vote_blocks blocks with coins older than the proposal; a passed\n"
            "proposal waits objection_blocks blocks (miners may veto), then anyone may execute it within\n"
            "execute_blocks blocks, within the fund's cap per period.\n"
            "\nArguments:\n"
            "1. amount            (numeric, required) coins to pay, at least 1\n"
            "2. \"payee_address\"  (string, required) a key-hash or script-hash address\n"
            "3. \"title\"          (string, required) 1 to 64 printable ASCII characters\n"
            "4. \"document_hash\"  (string, required) SHA256 of the proposal document (64 hex characters)\n"
            "5. deposit           (numeric, optional) at least the chain's minimum (getfundinfo), which is the default\n"
            "\nResult:\n{\"txid\", \"vote_end\", \"objection_end\", \"execute_end\"} (heights if mined in the next block)\n"
            + HelpExampleCli("createfundproposal", "25000 \"address\" \"Electrum asset support\" \"<sha256>\""));
    CWallet* const pwallet = FundWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureFeeSplitActive();
    const Consensus::Params& params = GetParams().GetConsensus();
    CFundPayload p;
    p.nOp = FUND_OP_PROPOSE;
    p.nAmount = AmountFromValue(request.params[0]);
    p.payee = PayeeScript(request.params[1].get_str());
    p.strTitle = request.params[2].get_str();
    p.documentHash = TxidParam(request.params[3], "document_hash");
    const CAmount nDeposit = request.params.size() > 4 && !request.params[4].isNull() ? AmountFromValue(request.params[4]) : params.nFundProposalDeposit;
    std::string strReject;
    CFundPayload check;
    if (!check.Decode(p.Encode(), strReject))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid proposal (amount at least 1 coin, title 1 to 64 printable ASCII characters)");
    if (nDeposit < params.nFundProposalDeposit)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The deposit must be at least " + FormatMoney(params.nFundProposalDeposit));
    const uint256 txid = SendFundTransaction(pwallet, {}, {CTxOut(nDeposit, p.GetScript())}, 0, false);
    CFundProposal fp;
    fp.nHeight = chainActive.Height() + 1;
    UniValue r(UniValue::VOBJ);
    r.push_back(Pair("txid", txid.GetHex()));
    r.push_back(Pair("vote_end", fp.VoteEnd(params)));
    r.push_back(Pair("objection_end", fp.ObjectionEnd(params)));
    r.push_back(Pair("execute_end", fp.ExecuteEnd(params)));
    return r;
}

static UniValue votefundproposal(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "votefundproposal \"txid\" \"choice\" ( max_inputs )\n"
            "\nVotes on a community fund proposal with every coin of this wallet created before the proposal's block\n"
            "(electorate coin_age): the coins go back to this wallet in transactions that carry the ballot. Coins moved\n"
            "since the proposal can't vote; a ballot can't be changed.\n"
            "\nArguments:\n"
            "1. \"txid\"      (string, required) the proposal\n"
            "2. \"choice\"    (string, required) \"yes\", \"no\" or \"abstain\"\n"
            "3. max_inputs  (numeric, optional, default 200) coins per transaction\n"
            "\nResult:\n{\"txids\": [\"txid\", ...], \"weight\": n}\n"
            + HelpExampleCli("votefundproposal", "\"txid\" \"yes\""));
    CWallet* const pwallet = FundWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureFeeSplitActive();
    const Consensus::Params& params = GetParams().GetConsensus();
    CFundPayload b;
    b.nOp = FUND_OP_BALLOT;
    b.proposal = TxidParam(request.params[0], "txid");
    const CFundProposal p = GetProposalOrThrow(b.proposal);
    const std::string strChoice = request.params[1].get_str();
    if (strChoice == "yes") b.nChoice = FUND_YES;
    else if (strChoice == "no") b.nChoice = FUND_NO;
    else if (strChoice == "abstain") b.nChoice = FUND_ABSTAIN;
    else throw JSONRPCError(RPC_INVALID_PARAMETER, "choice must be yes, no or abstain");
    const int nMax = request.params.size() > 2 && !request.params[2].isNull() ? request.params[2].get_int() : 200;
    if (nMax < 1 || nMax > 1000)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "max_inputs must be 1 to 1000");
    const int nNext = chainActive.Height() + 1;
    if (nNext <= p.nHeight || nNext > p.VoteEnd(params))
        throw JSONRPCError(RPC_INVALID_REQUEST, "The proposal is not open for votes in the next block (bad-fund-ballot-window)");

    std::vector<COutput> vCoins;
    pwallet->AvailableCoins(vCoins, true);
    std::vector<COutPoint> vEligible;
    std::vector<CAmount> vValue;
    for (const COutput& c : vCoins) {
        const int nCoinHeight = c.nDepth > 0 ? chainActive.Height() - c.nDepth + 1 : nNext;
        if (!c.fSpendable || nCoinHeight >= p.nHeight)
            continue;
        vEligible.emplace_back(c.tx->GetHash(), c.i);
        vValue.push_back(c.tx->tx->vout[c.i].nValue);
    }
    if (vEligible.empty())
        throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, "This wallet has no coin created before the proposal's block");
    UniValue txids(UniValue::VARR);
    CAmount nWeight = 0;
    for (size_t i = 0; i < vEligible.size(); i += nMax) {
        std::vector<COutPoint> vChunk(vEligible.begin() + i, vEligible.begin() + std::min(vEligible.size(), i + nMax));
        for (size_t k = i; k < i + vChunk.size(); k++)
            nWeight += vValue[k];
        txids.push_back(SendFundTransaction(pwallet, vChunk, {CTxOut(0, b.GetScript())}, 0, true).GetHex());
    }
    UniValue r(UniValue::VOBJ);
    r.push_back(Pair("txids", txids));
    r.push_back(Pair("weight", ValueFromAmount(nWeight)));
    return r;
}

static UniValue executefundproposal(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "executefundproposal \"txid\"\n"
            "\nPays a passed community fund proposal (status payable) to its payee, from the fund. Anyone may do it; this\n"
            "wallet pays the transaction fee. Refused above the period's cap (bad-fund-cap): try in a later period.\n"
            "\nArguments:\n1. \"txid\"  (string, required) the proposal\n"
            "\nResult:\n\"txid\"\n" + HelpExampleCli("executefundproposal", "\"txid\""));
    CWallet* const pwallet = FundWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureFeeSplitActive();
    CFundPayload e;
    e.nOp = FUND_OP_EXECUTE;
    e.proposal = TxidParam(request.params[0], "txid");
    const CFundProposal p = GetProposalOrThrow(e.proposal);
    e.nAmount = p.nAmount;
    return SendFundTransaction(pwallet, {}, {CTxOut(0, e.GetScript()), CTxOut(p.nAmount, p.payee)}, p.nAmount, false).GetHex();
}

static UniValue donatefeesplit(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2)
        throw std::runtime_error(
            "donatefeesplit \"target\" amount\n"
            "\nGives coins to the future-miner pool or to the community fund (fee_split). They can't be taken back.\n"
            "\nArguments:\n1. \"target\"  (string, required) \"pool\" or \"fund\"\n2. amount    (numeric, required) coins\n"
            "\nResult:\n\"txid\"\n" + HelpExampleCli("donatefeesplit", "\"fund\" 100"));
    CWallet* const pwallet = FundWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureFeeSplitActive();
    CFundPayload d;
    d.nOp = FUND_OP_DONATE;
    const std::string strTarget = request.params[0].get_str();
    if (strTarget == "pool") d.nTarget = FUND_TARGET_POOL;
    else if (strTarget == "fund") d.nTarget = FUND_TARGET_FUND;
    else throw JSONRPCError(RPC_INVALID_PARAMETER, "target must be pool or fund");
    const CAmount nAmount = AmountFromValue(request.params[1]);
    if (nAmount <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "amount must be above 0");
    return SendFundTransaction(pwallet, {}, {CTxOut(nAmount, d.GetScript())}, 0, false).GetHex();
}
#endif // ENABLE_WALLET

static const CRPCCommand commands[] =
{ //  category    name                      actor (function)         argNames
  //  ----------- ------------------------  -----------------------  ----------
    { "feesplit", "getfeesplitinfo",        &getfeesplitinfo,        {} },
    { "feesplit", "getfeesplitamounts",     &getfeesplitamounts,     {"amount"} },
    { "feesplit", "getfundinfo",            &getfundinfo,            {} },
    { "feesplit", "listfundproposals",      &listfundproposals,      {"status"} },
    { "feesplit", "getfundproposal",        &getfundproposal,        {"txid"} },
    { "feesplit", "setfundveto",            &setfundveto,            {"txid", "veto"} },
    { "feesplit", "listfundvetoes",         &listfundvetoes,         {} },
#ifdef ENABLE_WALLET
    { "feesplit", "createfundproposal",     &createfundproposal,     {"amount", "payee_address", "title", "document_hash", "deposit"} },
    { "feesplit", "votefundproposal",       &votefundproposal,       {"txid", "choice", "max_inputs"} },
    { "feesplit", "executefundproposal",    &executefundproposal,    {"txid"} },
    { "feesplit", "donatefeesplit",         &donatefeesplit,         {"target", "amount"} },
#endif
};

void RegisterFeeSplitRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
