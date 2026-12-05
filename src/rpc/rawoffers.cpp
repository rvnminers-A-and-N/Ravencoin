// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "rpc/rawoffers.h"

#include "assets/assets.h"
#include "assets/assetsv3.h"
#include "assets/tolls.h"

#include "base58.h"
#include "chainparams.h"
#include "coins.h"
#include "core_io.h"
#include "rpc/server.h"
#include "txmempool.h"
#include "utilstrencodings.h"
#include "validation.h"
#ifdef ENABLE_WALLET
#include "wallet/offerwallet.h"
#include "wallet/rpcwallet.h"
#include "wallet/wallet.h"
#endif

TradeLeg TradeLegFromUniv(const UniValue& value, const std::string& what)
{
    if (!value.isObject())
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be {\"asset\":\"NAME\",\"quantity\":n} or {\"coins\":x}", what));
    RPCTypeCheckObj(value, {{"asset", UniValueType(UniValue::VSTR)}, {"quantity", UniValueType()}, {"coins", UniValueType()}}, true, true);
    TradeLeg leg;
    const bool fAsset = value.exists("asset"), fCoins = value.exists("coins");
    if (fAsset == fCoins)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s: give either asset and quantity, or coins", what));
    if (fAsset) {
        leg.fAsset = true;
        leg.asset = value["asset"].get_str();
        if (!IsAssetNameValid(leg.asset))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s: %s is not an asset name", what, leg.asset));
        if (!value.exists("quantity"))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s: quantity missing", what));
        leg.amount = AmountFromValue(value["quantity"], false);
    } else {
        leg.amount = AmountFromValue(value["coins"]);
    }
    if (leg.amount <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s: the amount must be positive", what));
    return leg;
}

UniValue TradeLegToUniv(const TradeLeg& leg)
{
    UniValue o(UniValue::VOBJ);
    if (leg.fAsset) {
        o.pushKV("asset", leg.asset);
        o.pushKV("kind", OfferAssetKind(leg.asset));
        o.pushKV("quantity", ValueFromAmount(leg.amount));
        if (leg.coins)
            o.pushKV("coins", ValueFromAmount(leg.coins));
    } else {
        o.pushKV("coins", ValueFromAmount(leg.amount));
    }
    return o;
}

static UniValue StringsToUniv(const std::vector<std::string>& v)
{
    UniValue a(UniValue::VARR);
    for (const std::string& s : v)
        a.push_back(s);
    return a;
}

UniValue OfferInfoToUniv(const OfferInfo& info, CWallet* pwallet)
{
    UniValue o(UniValue::VOBJ);
    o.pushKV("valid", UniValue(info.IsValid()));
    o.pushKV("state", info.State());
    o.pushKV("kind", info.kind);
    o.pushKV("legacy", UniValue(info.legacy));
    o.pushKV("outpoint", info.outpoint.hash.GetHex() + ":" + std::to_string(info.outpoint.n));
    o.pushKV("give", TradeLegToUniv(info.give));
    o.pushKV("want", TradeLegToUniv(info.want));
    o.pushKV("taker_gives", TradeLegToUniv(info.want));
    o.pushKV("taker_receives", TradeLegToUniv(info.give));
    const std::string price = info.Price();
    if (!price.empty())
        o.pushKV("price", price);
    if (IsValidDestination(info.makerInputDest))
        o.pushKV("maker_input_address", EncodeDestination(info.makerInputDest));
    if (IsValidDestination(info.makerReceiveDest))
        o.pushKV("maker_receive_address", EncodeDestination(info.makerReceiveDest));
    if (info.fChain) {
        o.pushKV("chain", info.hashChain.GetHex());
        o.pushKV("this_chain", UniValue(info.hashChain == GetParams().GenesisBlock().GetHash()));
    }
    if (info.fEnvelope) {
        o.pushKV("envelope_version", info.envelope.version);
        o.pushKV("created_height", (int64_t)info.envelope.created_height);
        if (info.envelope.HasExpiry()) {
            o.pushKV("expiry_height", (int64_t)info.envelope.expiry_height);
            o.pushKV("blocks_left", std::max<int64_t>(0, (int64_t)info.envelope.expiry_height - info.nTipHeight - 1));
        } else {
            o.pushKV("expiry_height", NullUniValue);
        }
        if (info.envelope.IsRung()) {
            UniValue r(UniValue::VOBJ);
            r.pushKV("index", info.envelope.rung_index);
            r.pushKV("count", info.envelope.rung_count);
            o.pushKV("rung", r);
        }
    }
    o.pushKV("confirmations", info.nConfirmations);
    bool fMine = false;
#ifdef ENABLE_WALLET
    if (pwallet) {
        LOCK(pwallet->cs_wallet);
        fMine = pwallet->IsMine(info.prevout) != ISMINE_NO;
    }
#endif
    o.pushKV("mine", UniValue(fMine));
    // Tolls (feat/tolls): what the take owes the holders of tolled assets; the taker's transaction pays it, the maker's
    // signed part never does
    UniValue tolls(UniValue::VARR);
    CAmount nTolls = 0;
    const bool fTollsDeployed = AreTollsDeployed();
    for (const auto& side : {std::make_pair("give", &info.give), std::make_pair("want", &info.want)}) {
        const TradeLeg& leg = *side.second;
        CNewAsset record;
        if (!fTollsDeployed || !leg.fAsset || !GetCurrentAssetCache() || !GetCurrentAssetCache()->GetAssetMetaDataIfExists(leg.asset, record) ||
            !record.HasActiveToll())
            continue;
        const CAmount nFixed = CalculateToll(leg.amount, record.nTollAmount);
        CAmount nToll = nFixed;
        UniValue t(UniValue::VOBJ);
        t.pushKV("side", side.first);
        t.pushKV("asset", leg.asset);
        t.pushKV("quantity", ValueFromAmount(leg.amount));
        t.pushKV("toll_fee", ValueFromAmount(record.nTollAmount));
        t.pushKV("toll_address", TollHolderToString(record.strTollHolder));
        // assets_v3 PT-4 to PT-6, PT-10: a percentage of the coin the seller of the asset receives in the trade, with the
        // fixed toll and the minimum as floors. The offer pays the seller on the asset's source script (spec section 9)
        t.pushKV("toll_mode", record.nTollBps ? "percentage" : "fixed");
        if (record.nTollBps) {
            const TradeLeg& other = side.second == &info.give ? info.want : info.give;
            CAmount nPaid = other.fAsset ? other.coins : other.amount;
            // PT-7: the maker selling counts only if output 0 pays the script the asset comes from; a taker selling is
            // paid on its source script by takeoffer
            if (side.second == &info.give && info.psbt.tx && !info.psbt.tx->vout.empty()) {
                const CScript& pay = info.psbt.tx->vout[0].scriptPubKey;
                if (std::string(pay.begin(), pay.end()) != GetAssetBaseScript(info.prevout.scriptPubKey)) {
                    nPaid = 0;
                    t.pushKV("toll_percent_note", "the maker is paid on another script than the asset's: only the floor applies");
                }
            }
            const CAmount nPercent = PercentToll(nPaid, record.nTollBps);
            nToll = std::max(nFixed, std::max(nPercent, std::min(record.nTollMin, MAX_TOLL_AMOUNT)));
            t.pushKV("toll_bps", (int)record.nTollBps);
            t.pushKV("toll_fixed", ValueFromAmount(nFixed));
            t.pushKV("toll_percent", ValueFromAmount(nPercent));
            if (record.nTollMin > 0)
                t.pushKV("toll_min", ValueFromAmount(record.nTollMin));
        }
        t.pushKV("toll", ValueFromAmount(nToll));
        t.pushKV("paid_by", "taker");
        tolls.push_back(t);
        nTolls += nToll;
    }
    o.pushKV("tolls", tolls);
    o.pushKV("total_toll", ValueFromAmount(nTolls));
    o.pushKV("tolls_deployed", UniValue(fTollsDeployed));

    // assets_v3: offers that can never fill (the maker's input can't be spent while the offer is open) and what the taker
    // must see to first
    UniValue neverFills(UniValue::VARR), fillWarnings(UniValue::VARR);
    const int nAssetsV3Height = GetAssetsV3Height(chainActive.Tip());
    if (nAssetsV3Height >= 0 && GetCurrentAssetCache()) {
        const int nNext = info.nTipHeight + 1;
        // NB-4: a lock at or after the envelope's expiry
        const int32_t nNotBefore = info.give.fAsset ? GetTransferNotBefore(info.prevout.scriptPubKey) : 0;
        const int nCoinHeight = info.nConfirmations > 0 ? info.nTipHeight - info.nConfirmations + 1 : (int)MEMPOOL_HEIGHT;
        if (nNotBefore > 0 && IsAssetsV3Coin(nCoinHeight, nAssetsV3Height)) {
            if (info.fEnvelope && info.envelope.HasExpiry() && (int64_t)nNotBefore >= (int64_t)info.envelope.expiry_height)
                neverFills.push_back(strprintf("the offered output is locked until block %d, and the offer expires at block %d",
                                               nNotBefore, info.envelope.expiry_height));
            else if (nNotBefore > nNext)
                fillWarnings.push_back(strprintf("the offered output is locked until block %d: no take before it", nNotBefore));
        }
        // EX-4, RI-3: an expired unique (or one of an earlier generation of its name) only goes to a burn
        CNewAsset record;
        if (info.give.fAsset && GetCurrentAssetCache()->GetAssetMetaDataIfExists(info.give.asset, record)) {
            if (record.nGenerationHeight > 0 && nCoinHeight < record.nGenerationHeight)
                neverFills.push_back("the offered unique is of an earlier generation of its name: it can only be burned");
            else if (record.IsExpiredAt(nNext))
                neverFills.push_back(strprintf("the offered unique expired at block %d: it can only be burned, consumed or renewed by its holder", record.nExpiryHeight));
            else if (record.nExpiryHeight > 0 && info.fEnvelope && info.envelope.HasExpiry() && record.nExpiryHeight < (int64_t)info.envelope.expiry_height)
                fillWarnings.push_back(strprintf("the offered unique expires at block %d, before the offer does", record.nExpiryHeight));
        }
        if (info.want.fAsset && GetCurrentAssetCache()->GetAssetMetaDataIfExists(info.want.asset, record) && record.IsExpiredAt(nNext))
            fillWarnings.push_back(strprintf("the wanted unique expired at block %d: no taker can deliver it unless its holder renews it", record.nExpiryHeight));
    }
    o.pushKV("never_fills", neverFills);
    o.pushKV("can_fill", UniValue(neverFills.empty() && info.errors.empty()));
    o.pushKV("fill_warnings", fillWarnings);
    o.pushKV("errors", StringsToUniv(info.errors));
    o.pushKV("warnings", StringsToUniv(info.warnings));
    return o;
}

UniValue HTLCContractToUniv(const HTLCContract& c)
{
    UniValue o(UniValue::VOBJ);
    const CScript script = c.Script();
    o.pushKV("template", HTLCTemplateName(c.tmpl));
    o.pushKV("script", HexStr(script.begin(), script.end()));
    o.pushKV("address", EncodeDestination(CScriptID(script)));
    o.pushKV("hash", HexStr(c.hash.begin(), c.hash.end()));
    o.pushKV("recipient_pubkey", HexStr(c.recipient));
    o.pushKV("recipient_address", EncodeDestination(c.recipient.GetID()));
    o.pushKV("refund_pubkey", HexStr(c.refund));
    o.pushKV("refund_address", EncodeDestination(c.refund.GetID()));
    o.pushKV("locktime", c.locktime);
    o.pushKV("locktime_type", c.IsTimeLock() ? "time" : "height");
    return o;
}

bool HTLCContractFromParam(const std::string& param, CWallet* pwallet, HTLCContract& c, uint256& txidSeen, std::string& strError)
{
    if (IsHex(param) && param.size() != 64) {
        const std::vector<unsigned char> v = ParseHex(param);
        return c.Parse(CScript(v.begin(), v.end()), strError);
    }
    const CTxDestination dest = DecodeDestination(param);
    if (IsValidDestination(dest)) {
        const CScriptID* id = boost::get<CScriptID>(&dest);
#ifdef ENABLE_WALLET
        CWalletHTLC record;
        if (id && pwallet) {
            LOCK(pwallet->cs_wallet);
            if (GetWalletHTLC(pwallet, *id, c, record))
                return true;
        }
#endif
        strError = "This wallet has no contract at that address; give the script";
        return false;
    }
    if (IsHex(param) && param.size() == 64) {
        // A transaction that spends a contract shows its script as the last push of the scriptSig
        const uint256 txid = uint256S(param);
        CTransactionRef tx;
        uint256 hashBlock;
#ifdef ENABLE_WALLET
        if (pwallet) {
            LOCK(pwallet->cs_wallet);
            auto it = pwallet->mapWallet.find(txid);
            if (it != pwallet->mapWallet.end())
                tx = it->second.tx;
        }
#endif
        if (!tx) {
            LOCK(cs_main);
            GetTransaction(txid, tx, GetParams().GetConsensus(), hashBlock, true);
        }
        if (!tx) {
            strError = "Transaction not known (wallet, mempool, or -txindex)";
            return false;
        }
        for (const CTxIn& txin : tx->vin) {
            CScript::const_iterator pc = txin.scriptSig.begin();
            std::vector<unsigned char> last, data;
            opcodetype op;
            while (pc < txin.scriptSig.end() && txin.scriptSig.GetOp(pc, op, data))
                last = data;
            std::string strIgnore;
            if (!last.empty() && c.Parse(CScript(last.begin(), last.end()), strIgnore)) {
                txidSeen = txid;
                return true;
            }
        }
#ifdef ENABLE_WALLET
        if (pwallet) {
            LOCK(pwallet->cs_wallet);
            for (const auto& entry : pwallet->mapHTLCRecords) {
                CWalletHTLC record;
                HTLCContract stored;
                if (!GetWalletHTLC(pwallet, entry.first, stored, record))
                    continue;
                for (const CTxOut& out : tx->vout) {
                    const CScript& s = out.scriptPubKey;
                    if ((s.IsPayToScriptHash() || s.IsP2SHAssetScript()) && std::equal(s.begin() + 2, s.begin() + 22, entry.first.begin())) {
                        c = stored;
                        txidSeen = txid;
                        return true;
                    }
                }
            }
        }
#endif
        strError = "The transaction neither spends a contract nor pays one that this wallet knows";
        return false;
    }
    strError = "Give the script hex, the contract's address or a transaction";
    return false;
}

static UniValue decodeoffer(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "decodeoffer \"offer\"\n"
            "\nReads a trade offer (base64 PSBT with an offer envelope, or the hex of a legacy signed partial order) and checks it\n"
            "against this node: chain, the maker's signature, the offered output in the UTXO set, the terms and the asset rules.\n"
            "What is offered comes from this node's UTXO set, never from text next to the offer.\n"
            "\nArguments:\n"
            "1. \"offer\"     (string, required) The offer text\n"
            "\nResult:\n"
            "{\n"
            "  \"valid\" : true|false,        (boolean) No errors\n"
            "  \"state\" : \"open\",            (string) open, unconfirmed, expired, spent, invalid\n"
            "  \"kind\" : \"sell\",             (string) sell (asset for coins), buy (coins for asset), swap (asset for asset)\n"
            "  \"legacy\" : true|false,       (boolean) A signed partial without envelope: no expiry, no chain field\n"
            "  \"outpoint\" : \"txid:n\",       (string) The maker's input\n"
            "  \"give\" : {...},              (object) What the maker gives: {\"asset\",\"kind\",\"quantity\"} or {\"coins\"}\n"
            "  \"want\" : {...},              (object) What the maker asks for\n"
            "  \"taker_gives\" : {...},       (object) = want\n"
            "  \"taker_receives\" : {...},    (object) = give\n"
            "  \"price\" : \"n\",               (string) Coins per unit of the asset (sell and buy)\n"
            "  \"maker_input_address\" : \"..\",\n"
            "  \"maker_receive_address\" : \"..\",\n"
            "  \"chain\" : \"hash\", \"this_chain\" : true|false,\n"
            "  \"created_height\" : n, \"expiry_height\" : n|null, \"blocks_left\" : n,\n"
            "  \"rung\" : {\"index\":n,\"count\":n},  (object) Part of a ladder\n"
            "  \"confirmations\" : n,         (numeric) Of the offered input; 0 in the mempool, -1 spent or unknown\n"
            "  \"mine\" : true|false,         (boolean) The offered input is this wallet's\n"
            "  \"tolls\" : [                  (array) Tolls the take owes (tolls.md): per tolled asset leg {\"side\": \"give\"|\"want\",\n"
            "      \"asset\", \"quantity\", \"toll_fee\", \"toll_address\", \"toll\", \"paid_by\": \"taker\"}; the maker's signed\n"
            "      part never pays them, takeoffer adds them to the taker's transaction\n"
            "  ],\n"
            "  \"total_toll\" : x,            (numeric) Sum of the tolls\n"
            "  \"tolls_deployed\" : true|false, (boolean) Tolls active for the next block; before, tolls is empty\n"
            "      A percentage toll (assets_v3) also has \"toll_mode\": \"percentage\", \"toll_bps\", \"toll_fixed\", \"toll_percent\"\n"
            "      (of the coin the seller receives) and \"toll_min\"; \"toll\" is the largest of the three\n"
            "  \"never_fills\" : [ \"text\" ],  (array) assets_v3: why no take can ever succeed (a lock past the expiry, an expired\n"
            "      or earlier-generation unique offered)\n"
            "  \"can_fill\" : true|false,     (boolean) No errors and nothing in never_fills\n"
            "  \"fill_warnings\" : [ \"text\" ], (array) assets_v3: what delays a take (a lock not yet mature, a wanted unique\n"
            "      that has expired)\n"
            "  \"errors\" : [ \"text\" ],       (array) Any error makes the offer unusable\n"
            "  \"warnings\" : [ \"text\" ]\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("decodeoffer", "\"cHNidP8B...\"")
            + HelpExampleRpc("decodeoffer", "\"cHNidP8B...\""));
    RPCTypeCheck(request.params, {UniValue::VSTR});
    OfferInfo info;
    std::string strError;
    if (!DecodeOffer(request.params[0].get_str(), info, strError))
        throw JSONRPCError(RPC_DESERIALIZATION_ERROR, strError);
    CheckOffer(info);
#ifdef ENABLE_WALLET
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
#else
    CWallet* const pwallet = nullptr;
#endif
    return OfferInfoToUniv(info, pwallet);
}

static UniValue decodehtlc(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 2)
        throw std::runtime_error(
            "decodehtlc \"contract\" ( \"txid\" )\n"
            "\nShows an HTLC (templates evrlight and sisyphus, docs/proposals/asset-offers.md), its outputs and whether its secret\n"
            "is revealed.\n"
            "\nArguments:\n"
            "1. \"contract\"   (string, required) Script hex, the contract's address (if this wallet stored it), or the txid of a\n"
            "                 transaction that claims or refunds it\n"
            "2. \"txid\"       (string, optional) Funding transaction, to list its outputs to the contract\n"
            "\nResult:\n"
            "{\n"
            "  \"template\" : \"evrlight\",     (string) evrlight or sisyphus\n"
            "  \"script\" : \"hex\", \"address\" : \"..\", \"hash\" : \"hex\",\n"
            "  \"recipient_pubkey\", \"recipient_address\", \"refund_pubkey\", \"refund_address\",\n"
            "  \"locktime\" : n, \"locktime_type\" : \"height\"|\"time\",\n"
            "  \"refund_opens_in\" : n,       (numeric) Blocks (or seconds) until a refund can be sent; 0 when it can\n"
            "  \"mine\" : {\"recipient\":bool,\"refund\":bool},\n"
            "  \"outputs\" : [ {\"txid\",\"vout\",\"coins\",\"asset\",\"quantity\",\"confirmations\"} ],\n"
            "  \"secret\" : \"hex\",            (string) If this wallet has it or a known claim revealed it\n"
            "  \"claim_txid\" : \"..\",\n"
            "  \"state\" : \"funded\"           (string) unfunded, funded, claimed, spent\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("decodehtlc", "\"8201208...\"")
            + HelpExampleRpc("decodehtlc", "\"8201208...\""));
    RPCTypeCheck(request.params, {UniValue::VSTR, UniValue::VSTR}, true);
#ifdef ENABLE_WALLET
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
#else
    CWallet* const pwallet = nullptr;
#endif
    HTLCContract c;
    uint256 txidSeen;
    std::string strError;
    if (!HTLCContractFromParam(request.params[0].get_str(), pwallet, c, txidSeen, strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
    UniValue o = HTLCContractToUniv(c);
    {
        LOCK(cs_main);
        // as in SpendHTLC: final once the locktime has passed
        if (c.IsTimeLock())
            o.pushKV("refund_opens_in", std::max<int64_t>(0, c.locktime - chainActive.Tip()->GetMedianTimePast() + 1));
        else
            o.pushKV("refund_opens_in", std::max<int64_t>(0, c.locktime - chainActive.Height()));
    }
    std::vector<unsigned char> secret;
    uint256 claimTxid;
    bool fSecret = false;
    UniValue outs(UniValue::VARR);
    std::string state = "unfunded";
#ifdef ENABLE_WALLET
    UniValue mine(UniValue::VOBJ);
    mine.pushKV("recipient", UniValue(pwallet ? pwallet->HaveKey(c.recipient.GetID()) : false));
    mine.pushKV("refund", UniValue(pwallet ? pwallet->HaveKey(c.refund.GetID()) : false));
    o.pushKV("mine", mine);
    if (pwallet) {
        LOCK(pwallet->cs_wallet);
        HTLCContract stored;
        CWalletHTLC record;
        if (GetWalletHTLC(pwallet, CScriptID(c.Script()), stored, record) && !record.vchSecret.empty()) {
            secret = record.vchSecret;
            fSecret = true;
        }
    }
    uint256 fundTxid = request.params[1].isNull() ? uint256() : ParseHashV(request.params[1], "txid");
    std::vector<HTLCOutput> outputs;
    std::string strIgnore;
    if (FindHTLCOutputs(pwallet, c, {}, fundTxid, outputs, strIgnore)) {
        state = "funded";
        for (const HTLCOutput& h : outputs) {
            UniValue e(UniValue::VOBJ);
            e.pushKV("txid", h.outpoint.hash.GetHex());
            e.pushKV("vout", (int)h.outpoint.n);
            TradeLeg leg;
            TradeLegFromTxOut(h.out, leg);
            e.pushKV("coins", ValueFromAmount(h.out.nValue));
            if (leg.fAsset) {
                e.pushKV("asset", leg.asset);
                e.pushKV("quantity", ValueFromAmount(leg.amount));
            }
            e.pushKV("confirmations", h.nDepth);
            outs.push_back(e);
        }
    } else if (strIgnore.find("spent") != std::string::npos) {
        state = "spent";
    }
    std::vector<unsigned char> revealed;
    if (FindRevealedSecret(pwallet, c, txidSeen, revealed, claimTxid)) {
        secret = revealed;
        fSecret = true;
        o.pushKV("claim_txid", claimTxid.GetHex());
        if (state != "funded")
            state = "claimed";
    }
#endif
    o.pushKV("outputs", outs);
    if (fSecret)
        o.pushKV("secret", HexStr(secret));
    o.pushKV("state", state);
    return o;
}

static const CRPCCommand commands[] =
{ //  category              name                      actor (function)         argNames
  //  --------------------- ------------------------  -----------------------  ----------
    { "rawtransactions",    "decodeoffer",            &decodeoffer,            {"offer"} },
    { "rawtransactions",    "decodehtlc",             &decodehtlc,             {"contract","txid"} },
};

void RegisterOfferRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
