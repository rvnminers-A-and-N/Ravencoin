// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// RPCs of vault assets (vault_assets), the same names, arguments, results and errors on Ravencoin and Evrmore.
// docs/proposals/vault-assets.md section 13.

#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/vault.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <core_io.h>
#include <policy/policy.h>
#include <rpc/safemode.h>
#include <rpc/server.h>
#include <script/standard.h>
#include <univalue.h>
#include <util.h>
#include <utilmoneystr.h>
#include <utilstrencodings.h>
#include <txmempool.h>
#include <validation.h>
#ifdef ENABLE_WALLET
#include <assets/vaultwallet.h>
#include <psbt.h>
#include <rpc/assetauth.h>
#include <rpc/rpcpsbt.h>
#include <wallet/psbtwallet.h>
#include <wallet/rpcwallet.h>
#include <wallet/wallet.h>
#endif

#include <algorithm>

static const std::string VAULT_NOT_ACTIVE = "vault_assets is not active";

static std::string VaultNameParam(const UniValue& v)
{
    std::string strName = v.get_str();
    if (!strName.empty() && strName[0] != '^')
        strName = "^" + strName;
    if (!IsVaultName(strName))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid vault name: " + strName + " (\"^\" and a root or sub-asset name)");
    return strName;
}

static CVaultState GetStoredVault(const std::string& strName)
{
    CVaultState st;
    if (!vaultRegistry.GetVault(strName, st))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Unknown vault: " + strName);
    return st;
}

static CScript ScriptFromAddress(const std::string& strAddress)
{
    CTxDestination dest = DecodeDestination(strAddress);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address: " + strAddress);
    return GetScriptForDestination(dest);
}

static CAmount AmountParam(const UniValue& v)
{
    return AmountFromValue(v);
}

//! A rate in parts per 10^9 from "rate" (integer) or "rate_percent" (decimal per period)
static int32_t RateFromOptions(const UniValue& options, int32_t nDefault)
{
    if (options.exists("rate") && options.exists("rate_percent"))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Give rate or rate_percent, not both");
    if (options.exists("rate")) {
        const int64_t n = options["rate"].get_int64();
        if (n > VAULT_MAX_RATE || n < -VAULT_MAX_RATE)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "rate is at most 100000000 (10% per period) either way");
        return (int32_t)n;
    }
    if (options.exists("rate_percent")) {
        // percent with up to 7 decimals = parts per 10^9
        const UniValue& v = options["rate_percent"];
        std::string s = v.isNum() ? v.getValStr() : v.get_str();
        bool fNeg = !s.empty() && s[0] == '-';
        if (fNeg) s = s.substr(1);
        int64_t nUnits = 0;
        if (!ParseFixedPoint(s, 7, &nUnits))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "rate_percent: a decimal with at most 7 places");
        if (nUnits > VAULT_MAX_RATE)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "rate_percent is at most 10 either way");
        return (int32_t)(fNeg ? -nUnits : nUnits);
    }
    return nDefault;
}

static void CheckOptionKeys(const UniValue& options, const std::vector<std::string>& keys)
{
    for (const std::string& k : options.getKeys())
        if (std::find(keys.begin(), keys.end(), k) == keys.end())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Unknown option: " + k);
}

//! The vault as getvaultinfo shows it, with its operation in the mempool (one at a time, VL-2)
static UniValue VaultInfo(const CVaultState& state)
{
    UniValue o = VaultToJSON(state, chainActive.Height(), vaultRegistry);
    LOCK(mempool.cs);
    auto it = mempool.mapVaultToHash.find(state.strName);
    o.push_back(Pair("pending_txid", it == mempool.mapVaultToHash.end() ? NullUniValue : UniValue(it->second.GetHex())));
    return o;
}

static CVaultAction ActionFromParam(const UniValue& v, const CVaultState* pstate)
{
    if (!v.isObject())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "action must be an object");
    CVaultAction a;
    const std::string strType = find_value(v.get_obj(), "type").get_str();
    if (strType == "unmelt") a.nType = VAULT_ACTION_UNMELT;
    else if (strType == "zero_remint") a.nType = VAULT_ACTION_ZERO_REMINT;
    else if (strType == "terms") a.nType = VAULT_ACTION_TERMS;
    else if (strType == "withdraw") a.nType = VAULT_ACTION_WITHDRAW;
    else throw JSONRPCError(RPC_INVALID_PARAMETER, "action type: unmelt, zero_remint, terms or withdraw");
    if (a.nType == VAULT_ACTION_TERMS) {
        CheckOptionKeys(v, {"type", "period", "rate", "rate_percent", "fixed", "interest_address"});
        a.terms.nPeriod = v.exists("period") ? v["period"].get_int() : (pstate ? pstate->terms.nPeriod : VAULT_DEFAULT_PERIOD);
        a.terms.nRate = RateFromOptions(v, 0);
        a.terms.nFixed = v.exists("fixed") ? (v["fixed"].get_real() < 0 ? -AmountFromValue(UniValue(-v["fixed"].get_real())) : AmountFromValue(v["fixed"])) : 0;
        if (v.exists("interest_address") && !v["interest_address"].get_str().empty())
            a.terms.interestScript = ScriptFromAddress(v["interest_address"].get_str());
        std::string strError;
        if (!a.terms.IsValid(strError))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid terms: period 60-525600, |rate| <= 10%, rate and fixed of one sign, and an interest_address exactly when one is not 0");
    } else {
        CheckOptionKeys(v, {"type", "amount"});
        a.nAmount = AmountFromValue(find_value(v.get_obj(), "amount"));
        if (a.nAmount <= 0)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "amount must be above 0");
    }
    return a;
}

static UniValue ActionToJSON(const CVaultAction& a)
{
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("type", a.TypeName()));
    if (a.nType == VAULT_ACTION_TERMS) {
        o.push_back(Pair("period", (int64_t)a.terms.nPeriod));
        o.push_back(Pair("rate", (int64_t)a.terms.nRate));
        o.push_back(Pair("fixed", ValueFromAmount(a.terms.nFixed)));
        CTxDestination dest;
        o.push_back(Pair("interest_address", ExtractDestination(a.terms.interestScript, dest) ? EncodeDestination(dest) : ""));
    } else {
        o.push_back(Pair("amount", ValueFromAmount(a.nAmount)));
    }
    return o;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Read-only calls                                                                                                    */

UniValue getvaultinfo(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getvaultinfo \"name\"\n"
            "\nThe state of a vault asset, settled to the tip: units, the fund behind them (face value), the reserve,\n"
            "the interest or demurrage terms and the binding proposal with its tally.\n"
            "\nArguments:\n"
            "1. \"name\"   (string, required) the vault, \"^NAME\" (the \"^\" may be left out)\n"
            "\nResult: an object with name, base, owner_token, flags, units, total, melted, circulating, fund, reserve,\n"
            "escrow, face_value (one unit, rounded down), face_value_exact, terms, settled_to, next_block, quorum_min,\n"
            "threshold_min, mint_height, mint_txid, metadata_hash, proposal (or null), pending_txid (the vault's operation in the\n"
            "mempool, or null: a vault takes one at a time, as each is checked against its state at the next block), active\n"
            "\nExamples:\n"
            + HelpExampleCli("getvaultinfo", "\"^ACME\"") + HelpExampleRpc("getvaultinfo", "\"^ACME\""));
    LOCK(cs_main);
    const std::string strName = VaultNameParam(request.params[0]);
    UniValue o = VaultInfo(GetStoredVault(strName));
    o.push_back(Pair("active", IsVaultAssetsActiveAfter(chainActive.Tip())));
    return o;
}

UniValue listvaults(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 1)
        throw std::runtime_error(
            "listvaults ( filter )\n"
            "\nAll vault assets, as getvaultinfo shows them.\n"
            "\nArguments:\n"
            "1. filter   (string or object, optional) a name prefix, or {\"prefix\": \"^A\", \"mine\": true}: \"mine\" lists\n"
            "            the vaults this wallet holds units or the owner token of\n"
            "\nResult:\n"
            "[                    (array) one object per vault, the same fields as getvaultinfo\n"
            "  { \"name\": \"^NAME\", ... }\n"
            "]\n"
            "\nExamples:\n"
            + HelpExampleCli("listvaults", "") + HelpExampleCli("listvaults", "\"^AC\""));
    LOCK(cs_main);
    std::string strPrefix;
    bool fMine = false;
    if (request.params.size() > 0 && !request.params[0].isNull()) {
        if (request.params[0].isStr()) {
            strPrefix = request.params[0].get_str();
        } else {
            const UniValue& f = request.params[0].get_obj();
            CheckOptionKeys(f, {"prefix", "mine"});
            if (f.exists("prefix")) strPrefix = f["prefix"].get_str();
            if (f.exists("mine")) fMine = f["mine"].get_bool();
        }
    }
    if (!strPrefix.empty() && strPrefix[0] != '^')
        strPrefix = "^" + strPrefix;
    std::set<std::string> setMine;
#ifdef ENABLE_WALLET
    if (fMine) {
        CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
        if (!EnsureWalletIsAvailable(pwallet, false))
            return NullUniValue;
        LOCK(pwallet->cs_wallet);
        std::map<std::string, std::vector<COutput>> mapAssetCoins;
        pwallet->AvailableAssets(mapAssetCoins);
        for (const auto& item : mapAssetCoins)
            setMine.insert(item.first);
    }
#endif
    UniValue arr(UniValue::VARR);
    for (const auto& item : vaultRegistry.mapVaults) {
        if (item.first.compare(0, strPrefix.size(), strPrefix) != 0)
            continue;
        if (fMine && !setMine.count(item.first) && !setMine.count(VaultOwnerToken(item.first)))
            continue;
        arr.push_back(VaultInfo(item.second));
    }
    return arr;
}

UniValue getvaultsupply(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
            "getvaultsupply\n"
            "\nCoin held in vault escrows. Escrowed coin is part of the coin supply: the supply is the UTXO set\n"
            "(gettxoutsetinfo) plus this escrow. Interest and demurrage move coin between a vault's fund and reserve\n"
            "only, so they never change it.\n"
            "\nResult:\n"
            "{ \"vaults\": n, \"fund\": x, \"reserve\": x, \"escrow\": x, \"height\": n, \"active\": bool }\n"
            "\nExamples:\n"
            + HelpExampleCli("getvaultsupply", ""));
    LOCK(cs_main);
    CAmount nFund = 0, nReserve = 0;
    for (const auto& item : vaultRegistry.mapVaults) {
        nFund += item.second.nFund;
        nReserve += item.second.nReserve;
    }
    // Stored values: settling moves coin between fund and reserve; show the settled split too
    CAmount nFundSettled = 0, nReserveSettled = 0;
    for (const auto& item : vaultRegistry.mapVaults) {
        const CVaultState s = VaultSettledAt(item.second, chainActive.Height());
        nFundSettled += s.nFund;
        nReserveSettled += s.nReserve;
    }
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("vaults", (int64_t)vaultRegistry.mapVaults.size()));
    o.push_back(Pair("fund", ValueFromAmount(nFundSettled)));
    o.push_back(Pair("reserve", ValueFromAmount(nReserveSettled)));
    o.push_back(Pair("escrow", ValueFromAmount(nFund + nReserve)));
    o.push_back(Pair("height", chainActive.Height()));
    o.push_back(Pair("active", IsVaultAssetsActiveAfter(chainActive.Tip())));
    return o;
}

UniValue getvaultschedule(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 2)
        throw std::runtime_error(
            "getvaultschedule \"name\" ( periods )\n"
            "\nThe next interest or demurrage periods of a vault if nothing else happens: when each boundary comes,\n"
            "what moves, the fund, the reserve and the face value of one unit after it, and when the reserve runs dry.\n"
            "\nArguments:\n"
            "1. \"name\"     (string, required) the vault\n"
            "2. periods    (numeric, optional, default=12) how many periods, at most 1000\n"
            "\nResult:\n"
            "{ \"name\", \"now\": height, \"kind\": \"interest\"|\"demurrage\"|\"none\", \"periods\": [ {\"period\", \"height\", \"change\",\n"
            "  \"fund\", \"reserve\", \"face_value\"} ], \"reserve_empty_at\": height or null, \"periods_covered\": n or null }\n"
            "\nExamples:\n"
            + HelpExampleCli("getvaultschedule", "\"^ACME\" 24"));
    LOCK(cs_main);
    const std::string strName = VaultNameParam(request.params[0]);
    const int nPeriods = request.params.size() > 1 ? request.params[1].get_int() : 12;
    if (nPeriods < 1 || nPeriods > 1000)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "periods: 1 to 1000");
    const int nTip = chainActive.Height();
    CVaultState s = VaultSettledAt(GetStoredVault(strName), nTip);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("name", strName));
    o.push_back(Pair("now", nTip));
    o.push_back(Pair("kind", s.terms.IsPositive() ? "interest" : s.terms.IsNegative() ? "demurrage" : "none"));
    UniValue arr(UniValue::VARR);
    UniValue emptyAt = NullUniValue, covered = NullUniValue;
    for (int k = 1; k <= nPeriods; k++) {
        const int64_t nHeight = (int64_t)s.nStart + (s.nSettled + 1) * (int64_t)s.terms.nPeriod;
        const CAmount nChange = s.NextChange();
        s.Step();
        s.nSettled++;
        UniValue p(UniValue::VOBJ);
        p.push_back(Pair("period", s.nSettled));
        p.push_back(Pair("height", nHeight));
        p.push_back(Pair("change", ValueFromAmount(nChange)));
        p.push_back(Pair("fund", ValueFromAmount(s.nFund)));
        p.push_back(Pair("reserve", ValueFromAmount(s.nReserve)));
        const CAmount nOne = s.Circulating() > 0 ? std::min<CAmount>(COIN, s.Circulating()) : 0;
        p.push_back(Pair("face_value", ValueFromAmount(nOne > 0 ? s.FaceDown(nOne) * (COIN / nOne) : 0)));
        arr.push_back(p);
        if (s.terms.IsPositive() && s.nReserve == 0 && emptyAt.isNull()) {
            emptyAt = UniValue(nHeight);
            covered = UniValue(k);
        }
    }
    o.push_back(Pair("periods", arr));
    o.push_back(Pair("reserve_empty_at", emptyAt));
    o.push_back(Pair("periods_covered", covered));
    return o;
}

UniValue getvaultvote(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getvaultvote \"name_or_proposal\"\n"
            "\nThe binding proposal of a vault (its last one) and its tally: eligible supply after the snapshot,\n"
            "yes, no and abstain weights, whether it passed and whether it can be executed in the next block.\n"
            "\nArguments:\n"
            "1. \"name_or_proposal\"   (string, required) the vault, or the txid of its proposal\n"
            "\nResult:\n"
            "{\n"
            "  \"name\": \"^NAME\",       (string) the vault\n"
            "  \"proposal\": { ... },     (object or null) the binding proposal: txid, epoch, height, snapshot_height,\n"
            "                           voting_starts, end_height, quorum, threshold, action_hash, yes, no, abstain,\n"
            "                           eligible, passed, executed, executable, state\n"
            "  \"quorum_min\": n,         (numeric) the lowest quorum a proposal may set, 1/10000 of the supply\n"
            "  \"threshold_min\": n       (numeric) the lowest threshold a proposal may set, 1/10000 of yes+no\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("getvaultvote", "\"^ACME\""));
    LOCK(cs_main);
    std::string strName = request.params[0].get_str();
    if (IsHex(strName) && strName.size() == 64) {
        auto it = vaultRegistry.mapProposals.find(uint256S(strName));
        if (it == vaultRegistry.mapProposals.end())
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "No binding proposal with this txid");
        strName = it->second;
    } else {
        strName = VaultNameParam(request.params[0]);
    }
    const UniValue info = VaultToJSON(GetStoredVault(strName), chainActive.Height(), vaultRegistry);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("name", strName));
    o.push_back(Pair("proposal", find_value(info, "proposal")));
    o.push_back(Pair("quorum_min", find_value(info, "quorum_min")));
    o.push_back(Pair("threshold_min", find_value(info, "threshold_min")));
    return o;
}

UniValue vaultactionhash(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2)
        throw std::runtime_error(
            "vaultactionhash \"name\" action\n"
            "\nThe document hash of a binding proposal for this action: SHA256 of \"VLT\" 01 08 str(name) action.\n"
            "\nArguments:\n"
            "1. \"name\"     (string, required) the vault\n"
            "2. action     (object, required) {\"type\": \"unmelt\"|\"zero_remint\"|\"withdraw\", \"amount\": x} or\n"
            "              {\"type\": \"terms\", \"period\": n, \"rate\": n, \"fixed\": x, \"interest_address\": \"addr\"}\n"
            "\nResult:\n"
            "\"hex\"   (string) the hash, byte order as in the proposal\n"
            "\nExamples:\n"
            + HelpExampleCli("vaultactionhash", "\"^ACME\" '{\"type\":\"zero_remint\",\"amount\":10}'"));
    const std::string strName = VaultNameParam(request.params[0]);
    const CVaultAction a = ActionFromParam(request.params[1], nullptr);
    const uint256 h = VaultActionHash(strName, a);
    return HexStr(h.begin(), h.end());
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Wallet calls                                                                                                       */

#ifdef ENABLE_WALLET

static CWallet* VaultWallet(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return nullptr;
    return pwallet;
}

static void EnsureVaultActive()
{
    if (!IsVaultAssetsActiveAfter(chainActive.Tip()))
        throw JSONRPCError(RPC_INVALID_REQUEST, VAULT_NOT_ACTIVE);
}

static std::string Send(CWallet* pwallet, const CVaultTxRequest& req, CAmount* pnFee = nullptr)
{
    std::string txid, strError;
    CAmount nFee = 0;
    int nCode = 0;
    if (!SendVaultTransaction(pwallet, req, txid, nFee, nCode, strError))
        throw JSONRPCError(nCode, strError);
    if (pnFee)
        *pnFee = nFee;
    return txid;
}

static CScript DestinationOrNew(CWallet* pwallet, const UniValue& v)
{
    if (!v.isNull() && !v.get_str().empty())
        return ScriptFromAddress(v.get_str());
    CScript script;
    std::string strError;
    if (!VaultNewWalletScript(pwallet, script, strError))
        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, strError);
    return script;
}

//! Options of an operation from a token-controlled address
static const std::string strFromAddressHelp =
    "                  \"from_address\": \"address\" a token-controlled address that this wallet watches. The operation\n"
    "                  takes units and coins from it, and change goes back to it. The wallet signs for the tokens it\n"
    "                  holds; the other holders sign the PSBT of the result in turn (walletprocesspsbt with\n"
    "                  allow_assetauth=true, or Token-controlled addresses > Sign in the GUI), then finalizepsbt and\n"
    "                  sendrawtransaction\n"
    "                  \"roots\": {\"NAME!\":{\"txid\":\"id\",\"vout\":n}} outputs of other holders that hold tokens\n"
    "                  \"preimage\": \"hex\" the address's preimage, if the wallet does not know it\n"
    "                  \"root_change\", \"token_outputs\": as in createassetauthtx\n"
    "                  \"broadcast\": true send it at once if this wallet's signatures complete it\n";

static const std::string strFromAddressResult =
    "\nResult with from_address:\n"
    "{ \"psbt\": \"base64\", \"complete\": true|false, \"required_tokens\": [\"NAME!\",...], \"fee\": x,\n"
    "  \"txid\": \"hex\" (if it was sent) }\n"
    "decodepsbt counts coin that leaves the vault's escrow (a melt) as a negative fee.\n";

static bool FromAddress(const UniValue& options)
{
    return options.isObject() && options.exists("from_address");
}

//! A vault takes one operation at a time (VL-2)
static void EnsureNoPendingOperation(const std::string& strName)
{
    uint256 pending;
    if (!strName.empty() && GetPendingVaultOperation(strName, pending))
        throw JSONRPCError(RPC_VERIFY_REJECTED, strprintf("vault-op-already-in-mempool: %s has an unconfirmed operation, %s. A vault takes one at "
            "a time, as each is checked against its state at the next block: wait until it is mined", strName, pending.GetHex()));
}

//! Builds the operation as a spend of the token-controlled address, signs what this wallet can and sends it if complete
static UniValue SendFromAddress(CWallet* pwallet, const UniValue& options, const std::string& strFeeFrom, const AssetAuthSpendRequest& spend)
{
    // A vault takes one operation at a time (VL-2): say so before the inputs, which the pending one may have spent
    std::string strName;
    for (const CTxOut& out : spend.vOuts) {
        CVaultPayload payload;
        std::string strReject;
        if (VaultPayloadFromScript(out.scriptPubKey, payload, strReject))
            strName = payload.strName;
    }
    EnsureNoPendingOperation(strName);
    UniValue authOptions(UniValue::VOBJ);
    bool fBroadcast = true;
    for (const std::string& key : options.getKeys()) {
        if (key == "broadcast")
            fBroadcast = options[key].get_bool();
        else if (key == "roots" || key == "preimage" || key == "root_change" || key == "token_outputs")
            authOptions.push_back(Pair(key, options[key]));
    }
    authOptions.push_back(Pair("fee_from", strFeeFrom));
    AssetAuthSpendResult built = BuildAssetAuthSpend(pwallet, options["from_address"].get_str(), spend, authOptions);
    int nCode = 0;
    std::string strError;
    if (!CheckVaultTransaction(CTransaction(built.mtx), nCode, strError))
        throw JSONRPCError(nCode, strError);

    PartiallySignedTransaction psbt(built.mtx);
    psbt.SetChain(GetParams().GenesisBlock().GetHash());
    FillPSBTInputsFromChain(psbt);
    bool fComplete = false;
    std::vector<PSBTInputStatus> statuses;
    if (!FillPSBT(pwallet, psbt, SIGHASH_ALL, true, true, true, fComplete, statuses, strError))
        throw JSONRPCError(RPC_WALLET_ERROR, strError);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("psbt", EncodeBase64PSBT(psbt)));
    o.push_back(Pair("complete", UniValue(fComplete)));
    o.push_back(Pair("required_tokens", built.requiredTokens));
    o.push_back(Pair("fee", ValueFromAmount(built.nFee)));
    if (fComplete && fBroadcast) {
        CMutableTransaction mtx;
        if (!FinalizeAndExtractPSBT(psbt, mtx))
            throw JSONRPCError(RPC_WALLET_ERROR, "The transaction could not be finalized");
        std::string txid;
        if (!CommitVaultTransaction(pwallet, std::move(mtx), txid, nCode, strError))
            throw JSONRPCError(nCode, strError);
        o.push_back(Pair("txid", txid));
    }
    return o;
}

static std::string FeeFromOption(const UniValue& options, const std::vector<std::string>& vAllowed)
{
    const std::string str = options.exists("fee_from") ? options["fee_from"].get_str() : vAllowed[0];
    if (std::find(vAllowed.begin(), vAllowed.end(), str) == vAllowed.end()) {
        std::string strAllowed;
        for (const std::string& a : vAllowed)
            strAllowed += (strAllowed.empty() ? "\"" : ", \"") + a + "\"";
        throw JSONRPCError(RPC_INVALID_PARAMETER, "fee_from must be one of " + strAllowed);
    }
    return str;
}

static const std::vector<std::string> vFromAddressKeys = {"from_address", "roots", "preimage", "root_change", "token_outputs", "broadcast"};

static uint8_t FlagsFromOptions(const UniValue& options, uint8_t nFlags)
{
    const std::vector<std::pair<std::string, uint8_t>> v = {{"remintable", VAULT_FLAG_REMINTABLE}, {"unmelt_by_vote", VAULT_FLAG_UNMELT_BY_VOTE},
        {"zero_remint_by_vote", VAULT_FLAG_ZERO_REMINT_BY_VOTE}, {"terms_by_vote", VAULT_FLAG_TERMS_BY_VOTE}, {"metadata_mutable", VAULT_FLAG_METADATA_MUTABLE}};
    for (const auto& item : v) {
        if (!options.exists(item.first))
            continue;
        if (options[item.first].get_bool())
            nFlags |= item.second;
        else
            nFlags &= ~item.second;
    }
    return nFlags;
}

UniValue issuevault(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 4)
        throw std::runtime_error(
            "issuevault \"name\" qty fund ( options )\n"
            "The 2022 vault sketch called this mintasset; that name is not an alias.\n"
            "\nIssues a vault asset ^NAME: qty units backed by fund coins held in escrow by consensus. Needs the owner\n"
            "token NAME! and burns what issuing NAME's type costs (500 coins for a root, 100 for a sub-asset). The face\n"
            "value of a unit is fund / units. Interest or demurrage, if any, is set here and paid from or into the\n"
            "reserve; it can change later only by a holder vote, and only if terms_by_vote is set.\n"
            "\nArguments:\n"
            "1. \"name\"      (string, required) \"^\" and an existing root or sub-asset name you hold the owner token of\n"
            "2. qty         (numeric, required) units to issue\n"
            "3. fund        (numeric, required) coins to put in escrow behind them (0 allowed)\n"
            "4. options     (object, optional)\n"
            "   {\n"
            "     \"units\": n,                  (numeric, default 0) decimals of the asset, 0-8\n"
            "     \"reserve\": x,                (numeric, default 0) coins for the reserve (interest source)\n"
            "     \"to_address\": \"addr\",        (string) where the units go; a new address if absent\n"
            "     \"change_address\": \"addr\",    (string) coin change\n"
            "     \"remintable\": bool,          (default true) new units may be reminted at face value\n"
            "     \"unmelt_by_vote\": bool,      (default false) unmelting needs a holder vote\n"
            "     \"zero_remint_by_vote\": bool, (default false) holders may vote a remint at zero value\n"
            "     \"terms_by_vote\": bool,       (default false) holders may vote new interest terms\n"
            "     \"metadata_mutable\": bool,    (default false) remint may set a new ipfs_hash\n"
            "     \"ipfs_hash\": \"hash\",         (string) metadata\n"
            "     \"period\": n,                 (numeric, default 1440) blocks per interest period, 60-525600\n"
            "     \"rate\": n,                   (numeric, default 0) parts per 10^9 of the fund per period, + interest, - demurrage\n"
            "     \"rate_percent\": x,           (numeric) the same in percent per period (instead of rate)\n"
            "     \"fixed\": x,                  (numeric, default 0) coins per period, same sign as rate\n"
            "     \"interest_address\": \"addr\",  (string) where reserve withdrawals go; required when rate or fixed is not 0\n"
            "     \"quorum_min\": n,             (numeric, default 5000) lowest quorum of a binding vote, 1/10000 of the supply\n"
            "     \"threshold_min\": n           (numeric, default 5001) lowest threshold, 1/10000 of yes+no, at least 5001\n"
            "   }\n"
            "\nResult:\n"
            "\"txid\"\n"
            "\nExamples:\n"
            + HelpExampleCli("issuevault", "\"^ACME\" 1000 500")
            + HelpExampleCli("issuevault", "\"^ACME\" 1000 500 '{\"reserve\":50,\"rate_percent\":0.01,\"interest_address\":\"mxxx\"}'"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();

    CVaultPayload p;
    p.nOp = VAULT_OP_MINT;
    p.strName = VaultNameParam(request.params[0]);
    CVaultState existing;
    if (vaultRegistry.GetVault(p.strName, existing))
        throw JSONRPCError(RPC_INVALID_PARAMETER, p.strName + " already exists");
    p.nAmount = AmountParam(request.params[1]);
    p.nFund = AmountParam(request.params[2]);
    UniValue options = request.params.size() > 3 && !request.params[3].isNull() ? request.params[3].get_obj() : UniValue(UniValue::VOBJ);
    CheckOptionKeys(options, {"units", "reserve", "to_address", "change_address", "remintable", "unmelt_by_vote", "zero_remint_by_vote",
                              "terms_by_vote", "metadata_mutable", "ipfs_hash", "period", "rate", "rate_percent", "fixed",
                              "interest_address", "quorum_min", "threshold_min"});
    const int nUnits = options.exists("units") ? options["units"].get_int() : 0;
    if (nUnits < 0 || nUnits > MAX_UNIT)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "units: 0 to 8");
    p.nUnits = nUnits;
    if (!CheckAmountWithUnits(p.nAmount, p.nUnits) || p.nAmount <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "qty must be above 0 and fit the units");
    p.nReserve = options.exists("reserve") ? AmountFromValue(options["reserve"]) : 0;
    p.nFlags = FlagsFromOptions(options, VAULT_FLAG_REMINTABLE);
    if (options.exists("ipfs_hash") && !options["ipfs_hash"].get_str().empty()) {
        p.strMetadataHash = DecodeAssetHashText(options["ipfs_hash"].get_str());
        if (p.strMetadataHash.empty())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "ipfs_hash: a CIDv0, CIDv1 or txid");
        p.nFlags |= VAULT_FLAG_HAS_METADATA;
    }
    p.terms.nPeriod = options.exists("period") ? options["period"].get_int() : VAULT_DEFAULT_PERIOD;
    p.terms.nRate = RateFromOptions(options, 0);
    if (options.exists("fixed")) {
        const double d = options["fixed"].get_real();
        p.terms.nFixed = d < 0 ? -AmountFromValue(UniValue(-d)) : AmountFromValue(options["fixed"]);
    }
    if (options.exists("interest_address") && !options["interest_address"].get_str().empty())
        p.terms.interestScript = ScriptFromAddress(options["interest_address"].get_str());
    std::string strError;
    if (!p.terms.IsValid(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid terms: period 60-525600, |rate| <= 10% per period, rate and fixed of one sign, and an interest_address exactly when one is not 0");
    p.nQuorumMin = options.exists("quorum_min") ? options["quorum_min"].get_int() : VAULT_DEFAULT_QUORUM;
    p.nThresholdMin = options.exists("threshold_min") ? options["threshold_min"].get_int() : VAULT_MIN_THRESHOLD;
    if (p.nQuorumMin < 1 || p.nQuorumMin > VAULT_MAX_BP || p.nThresholdMin < VAULT_MIN_THRESHOLD || p.nThresholdMin > VAULT_MAX_BP)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "quorum_min 1-10000, threshold_min 5001-10000");

    const std::string strBase = VaultBaseName(p.strName);
    const AssetType baseType = strBase.find('/') != std::string::npos ? AssetType::SUB : AssetType::ROOT;
    CVaultTxRequest req;
    req.strOwnerToken = VaultOwnerToken(p.strName);
    req.dataScript = p.GetScript();
    req.nDataValue = p.Deposit();
    req.strVault = p.strName;
    req.nCreated = p.nAmount;
    req.createdTo = DestinationOrNew(pwallet, options.exists("to_address") ? options["to_address"] : NullUniValue);
    req.vOutputs.emplace_back(GetBurnAmount(baseType), ScriptFromAddress(GetBurnAddress(baseType)));
    if (options.exists("change_address"))
        req.changeDest = DecodeDestination(options["change_address"].get_str());
    return Send(pwallet, req);
}

UniValue topupvault(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "topupvault \"name\" amount ( options )\n"
            "The 2022 vault sketch called this monetizeasset; that name is not an alias.\n"
            "\nPuts coins into a vault's fund: every unit's face value rises. Anybody may do it,\n"
            "and the coins can then only leave by melting. Refused while no units circulate.\n"
            "\nArguments:\n"
            "1. \"name\"    (string, required) the vault\n"
            "2. amount    (numeric, required) coins\n"
            "3. options   (object, optional)\n"
            + strFromAddressHelp +
            "                  \"fee_from\": \"address\" (default) or \"wallet\", with from_address\n"
            "\nResult:\n\"txid\"\n" + strFromAddressResult +
            "\nExamples:\n"
            + HelpExampleCli("topupvault", "\"^ACME\" 100")
            + HelpExampleCli("topupvault", "\"^ACME\" 100 '{\"from_address\":\"address\"}'"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    CVaultPayload p;
    p.nOp = VAULT_OP_TOPUP;
    p.strName = VaultNameParam(request.params[0]);
    GetStoredVault(p.strName);
    p.nDeposit = AmountParam(request.params[1]);
    if (p.nDeposit <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "amount must be above 0");
    const UniValue options = request.params.size() > 2 && !request.params[2].isNull() ? request.params[2].get_obj() : UniValue(UniValue::VOBJ);
    std::vector<std::string> vKeys = vFromAddressKeys;
    vKeys.push_back("fee_from");
    CheckOptionKeys(options, vKeys);
    if (FromAddress(options)) {
        AssetAuthSpendRequest spend;
        spend.vOuts.emplace_back(p.nDeposit, p.GetScript());
        return SendFromAddress(pwallet, options, FeeFromOption(options, {"address", "wallet"}), spend);
    }
    if (options.size())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "These options need from_address");
    CVaultTxRequest req;
    req.dataScript = p.GetScript();
    req.nDataValue = p.nDeposit;
    req.strVault = p.strName;
    return Send(pwallet, req);
}

UniValue fundvaultreserve(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2)
        throw std::runtime_error(
            "fundvaultreserve \"name\" amount\n"
            "\nPuts coins into a vault's reserve, the source of its interest. Anybody may do it. While interest is\n"
            "positive the reserve leaves only by a holder vote (or as interest into the fund).\n"
            "\nArguments:\n"
            "1. \"name\"    (string, required) the vault\n"
            "2. amount    (numeric, required) coins\n"
            "\nResult:\n\"txid\"\n" "\nExamples:\n"
            + HelpExampleCli("fundvaultreserve", "\"^ACME\" 10"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    CVaultPayload p;
    p.nOp = VAULT_OP_RESERVE;
    p.strName = VaultNameParam(request.params[0]);
    GetStoredVault(p.strName);
    p.nDeposit = AmountParam(request.params[1]);
    if (p.nDeposit <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "amount must be above 0");
    CVaultTxRequest req;
    req.dataScript = p.GetScript();
    req.nDataValue = p.nDeposit;
    req.strVault = p.strName;
    return Send(pwallet, req);
}

UniValue meltvault(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
            "meltvault \"name\" qty ( \"to_address\" options )\n"
            "The 2022 vault sketch called this meltasset; that name is not an alias.\n"
            "\nMelts units of a vault: they leave circulation and their face value (rounded down) is paid out of the\n"
            "fund. The last units take the whole fund.\n"
            "\nArguments:\n"
            "1. \"name\"         (string, required) the vault\n"
            "2. qty            (numeric, required) units to melt, from this wallet (or from from_address)\n"
            "3. \"to_address\"   (string, optional) where the coins go; a new address if empty (the token-controlled\n"
            "                  address with from_address)\n"
            "4. options        (object, optional) {\"payout\": x (default: the face value at the next block),\n"
            "                  \"fee_from\": \"payout\" (default) or \"wallet\" (or \"address\" with from_address)\n"
            + strFromAddressHelp +
            "                  }\n"
            "\nResult:\n{ \"txid\": \"hex\", \"payout\": x, \"fee\": x }\n" + strFromAddressResult
            + "(and \"payout\": what the coin output gets)\n"
            "\nExamples:\n"
            + HelpExampleCli("meltvault", "\"^ACME\" 2")
            + HelpExampleCli("meltvault", "\"^ACME\" 2 \"\" '{\"from_address\":\"address\",\"roots\":{\"BETA!\":{\"txid\":\"id\",\"vout\":1}}}'"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    CVaultPayload p;
    p.nOp = VAULT_OP_MELT;
    p.strName = VaultNameParam(request.params[0]);
    CVaultState st;
    if (!GetVaultForNextBlock(p.strName, st))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Unknown vault: " + p.strName);
    p.nAmount = AmountParam(request.params[1]);
    if (p.nAmount <= 0 || p.nAmount > st.Circulating())
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("qty must be above 0 and at most the circulating %s", FormatMoney(st.Circulating())));
    UniValue options = request.params.size() > 3 && !request.params[3].isNull() ? request.params[3].get_obj() : UniValue(UniValue::VOBJ);
    std::vector<std::string> vKeys = vFromAddressKeys;
    vKeys.push_back("payout");
    vKeys.push_back("fee_from");
    CheckOptionKeys(options, vKeys);
    p.nPayout = options.exists("payout") ? AmountFromValue(options["payout"]) : st.FaceDown(p.nAmount);
    if (p.nPayout < 0 || p.nPayout > st.FaceDown(p.nAmount))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("payout is at most the face value %s", FormatMoney(st.FaceDown(p.nAmount))));
    if (FromAddress(options)) {
        const std::string strFeeFrom = FeeFromOption(options, {"payout", "address", "wallet"});
        EnsureNoPendingOperation(p.strName);
        const std::string strAddress = options["from_address"].get_str();
        const UniValue& to = request.params.size() > 2 ? request.params[2] : NullUniValue;
        const CScript payTo = ScriptFromAddress(!to.isNull() && !to.get_str().empty() ? to.get_str() : strAddress);
        AssetAuthSpendRequest spend;
        spend.vOuts.emplace_back(0, p.GetScript());
        spend.mapAssetsTaken[p.strName] = p.nAmount;
        spend.nCoinIn = p.nPayout;
        CAmount nPaid = p.nPayout;
        if (strFeeFrom == "payout" && p.nPayout > 0) {
            // First with a payout of half, to learn the fee; then the payout is what is left of it
            AssetAuthSpendRequest trial = spend;
            trial.vOuts.emplace_back(p.nPayout / 2, payTo);
            const AssetAuthSpendResult estimate = BuildAssetAuthSpend(pwallet, strAddress, trial, [&]() {
                UniValue o(UniValue::VOBJ);
                for (const std::string& key : {"roots", "preimage", "root_change", "token_outputs"})
                    if (options.exists(key))
                        o.push_back(Pair(key, options[key]));
                o.push_back(Pair("fee_from", "address"));
                return o;
            }());
            nPaid = p.nPayout - estimate.nFee;
            if (nPaid <= 0 || IsDust(CTxOut(nPaid, payTo), ::dustRelayFee))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "The payout is too small to pay the fee: use fee_from \"address\" or \"wallet\"");
        }
        if (nPaid > 0)
            spend.vOuts.emplace_back(nPaid, payTo);
        UniValue o = SendFromAddress(pwallet, options, strFeeFrom == "wallet" ? "wallet" : "address", spend);
        o.push_back(Pair("payout", ValueFromAmount(nPaid)));
        return o;
    }
    const bool fFromWallet = options.exists("fee_from") && options["fee_from"].get_str() == "wallet";
    if (options.exists("fee_from") && !fFromWallet && options["fee_from"].get_str() != "payout")
        throw JSONRPCError(RPC_INVALID_PARAMETER, "fee_from must be \"payout\" or \"wallet\"");
    for (const std::string& key : vFromAddressKeys)
        if (options.exists(key))
            throw JSONRPCError(RPC_INVALID_PARAMETER, key + " needs from_address");
    CVaultTxRequest req;
    req.dataScript = p.GetScript();
    req.strVault = p.strName;
    req.nMelted = p.nAmount;
    req.nRelease = p.nPayout;
    if (p.nPayout > 0) {
        req.vOutputs.emplace_back(p.nPayout, DestinationOrNew(pwallet, request.params.size() > 2 ? request.params[2] : NullUniValue));
        if (!fFromWallet)
            req.nPayoutOutput = 0;
    }
    CAmount nFee = 0;
    const std::string txid = Send(pwallet, req, &nFee);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("txid", txid));
    o.push_back(Pair("payout", ValueFromAmount(p.nPayout)));
    o.push_back(Pair("fee", ValueFromAmount(nFee)));
    return o;
}

static UniValue CreateUnits(const JSONRPCRequest& request, bool fRemint)
{
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    CVaultPayload p;
    p.nOp = fRemint ? VAULT_OP_REMINT : VAULT_OP_UNMELT;
    p.strName = VaultNameParam(request.params[0]);
    CVaultState st;
    if (!GetVaultForNextBlock(p.strName, st))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Unknown vault: " + p.strName);
    p.nAmount = AmountParam(request.params[1]);
    UniValue options = request.params.size() > 3 && !request.params[3].isNull() ? request.params[3].get_obj() : UniValue(UniValue::VOBJ);
    if (fRemint)
        CheckOptionKeys(options, {"deposit", "remintable", "unmelt_by_vote", "zero_remint_by_vote", "terms_by_vote", "metadata_mutable", "units", "ipfs_hash", "change_address"});
    else
        CheckOptionKeys(options, {"deposit", "change_address"});
    if (!fRemint && (p.nAmount <= 0 || p.nAmount > st.nMelted))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("qty must be above 0 and at most the melted %s", FormatMoney(st.nMelted)));
    if (fRemint && p.nAmount < 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "qty must not be negative");
    const CAmount nFace = st.FaceUp(p.nAmount);
    if (nFace < 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "the face value of qty does not fit");
    p.nDeposit = options.exists("deposit") ? AmountFromValue(options["deposit"]) : nFace;
    if (p.nDeposit < nFace)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("deposit must be at least the face value %s", FormatMoney(nFace)));
    if (fRemint) {
        if (p.nAmount == 0)
            p.nDeposit = 0;
        p.nFlags = FlagsFromOptions(options, st.nFlags);
        p.nUnits = options.exists("units") ? options["units"].get_int() : 0xff;
        if (options.exists("ipfs_hash") && !options["ipfs_hash"].get_str().empty()) {
            p.strMetadataHash = DecodeAssetHashText(options["ipfs_hash"].get_str());
            if (p.strMetadataHash.empty())
                throw JSONRPCError(RPC_INVALID_PARAMETER, "ipfs_hash: a CIDv0, CIDv1 or txid");
            p.nFlags |= VAULT_FLAG_HAS_METADATA;
        }
    }
    CVaultTxRequest req;
    req.strOwnerToken = VaultOwnerToken(p.strName);
    req.dataScript = p.GetScript();
    req.nDataValue = p.nDeposit;
    req.strVault = p.strName;
    req.nCreated = p.nAmount;
    if (p.nAmount > 0)
        req.createdTo = DestinationOrNew(pwallet, request.params.size() > 2 ? request.params[2] : NullUniValue);
    if (fRemint)
        req.vOutputs.emplace_back(p.nAmount > 0 ? VAULT_REMINT_BURN : VAULT_METADATA_BURN, ScriptFromAddress(GetParams().ReissueAssetBurnAddress()));
    if (options.exists("change_address"))
        req.changeDest = DecodeDestination(options["change_address"].get_str());
    const std::string txid = Send(pwallet, req);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("txid", txid));
    o.push_back(Pair("deposit", ValueFromAmount(p.nDeposit)));
    return o;
}

UniValue unmeltvault(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
            "unmeltvault \"name\" qty ( \"to_address\" options )\n"
            "The 2022 vault sketch called this unmeltasset; that name is not an alias.\n"
            "\nPuts melted units back into circulation; needs the owner token and a deposit of their face value\n"
            "(rounded up) into the fund, so nobody's face value drops. Refused if the vault needs a vote for it.\n"
            "\nArguments:\n"
            "1. \"name\"         (string, required) the vault\n"
            "2. qty            (numeric, required) units, at most the melted ones\n"
            "3. \"to_address\"   (string, optional) where the units go; a new address if empty\n"
            "4. options        (object, optional) {\"deposit\": x (default: the face value at the next block), \"change_address\"}\n"
            "\nResult:\n{ \"txid\": \"hex\", \"deposit\": x }\n" "\nExamples:\n"
            + HelpExampleCli("unmeltvault", "\"^ACME\" 1"));
    return CreateUnits(request, false);
}

UniValue remintvault(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
            "remintvault \"name\" qty ( \"to_address\" options )\n"
            "The 2022 vault sketch called this remintasset; that name is not an alias.\n"
            "\nCreates new units of a remintable vault at face value (rounded up), paid into the fund; needs the owner\n"
            "token and burns 100 coins. With qty 0 it only changes flags, units or metadata and burns 1 coin. Flags\n"
            "can only be made stricter.\n"
            "\nArguments:\n"
            "1. \"name\"         (string, required) the vault\n"
            "2. qty            (numeric, required) new units (0: flags, units or metadata only)\n"
            "3. \"to_address\"   (string, optional) where the units go; a new address if empty\n"
            "4. options        (object, optional) {\"deposit\": x, \"remintable\", \"unmelt_by_vote\", \"zero_remint_by_vote\",\n"
            "                  \"terms_by_vote\", \"metadata_mutable\": bool, \"units\": n, \"ipfs_hash\": \"hash\", \"change_address\"}\n"
            "\nResult:\n{ \"txid\": \"hex\", \"deposit\": x }\n" "\nExamples:\n"
            + HelpExampleCli("remintvault", "\"^ACME\" 100"));
    return CreateUnits(request, true);
}

UniValue withdrawvaultreserve(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2)
        throw std::runtime_error(
            "withdrawvaultreserve \"name\" amount\n"
            "\nTakes coins out of a vault's reserve to its interest address (or to the wallet if it has none). Needs the\n"
            "owner token. While interest is positive and units circulate this needs a holder vote instead\n"
            "(proposevaultaction with a \"withdraw\" action).\n"
            "\nArguments:\n"
            "1. \"name\"    (string, required) the vault\n"
            "2. amount    (numeric, required) coins\n"
            "\nResult:\n\"txid\"\n" "\nExamples:\n"
            + HelpExampleCli("withdrawvaultreserve", "\"^ACME\" 5"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    CVaultPayload p;
    p.nOp = VAULT_OP_WITHDRAW;
    p.strName = VaultNameParam(request.params[0]);
    const CVaultState st = GetStoredVault(p.strName);
    p.nAmount = AmountParam(request.params[1]);
    if (p.nAmount <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "amount must be above 0");
    CVaultTxRequest req;
    req.strOwnerToken = VaultOwnerToken(p.strName);
    req.dataScript = p.GetScript();
    req.strVault = p.strName;
    req.nRelease = p.nAmount;
    req.vOutputs.emplace_back(p.nAmount, st.terms.interestScript.empty() ? DestinationOrNew(pwallet, NullUniValue) : st.terms.interestScript);
    return Send(pwallet, req);
}

UniValue proposevaultaction(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "proposevaultaction \"name\" action ( options )\n"
            "\nMakes a binding holder vote (an asset voting proposal, signed with the owner token) on one action. If it\n"
            "passes, executevaultaction may carry out exactly that action after the end height. Holders vote with\n"
            "votevault; their weight is what they held after the snapshot block.\n"
            "\nArguments:\n"
            "1. \"name\"     (string, required) the vault\n"
            "2. action     (object, required) {\"type\": \"unmelt\"|\"zero_remint\"|\"withdraw\", \"amount\": x} or\n"
            "              {\"type\": \"terms\", \"period\", \"rate\" or \"rate_percent\", \"fixed\", \"interest_address\"}\n"
            "3. options    (object, optional) {\"snapshot_delay\": n (default 10 blocks after the next), \"duration\": n\n"
            "              (default 1440 blocks of voting), \"quorum\": n, \"threshold\": n (default the vault's minima)}\n"
            "\nResult:\n{ \"txid\", \"action_hash\", \"snapshot_height\", \"voting_starts\", \"end_height\" }\n"
            "\nExamples:\n"
            + HelpExampleCli("proposevaultaction", "\"^ACME\" '{\"type\":\"zero_remint\",\"amount\":100}'"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    const std::string strName = VaultNameParam(request.params[0]);
    const CVaultState st = GetStoredVault(strName);
    const CVaultAction a = ActionFromParam(request.params[1], &st);
    UniValue options = request.params.size() > 2 && !request.params[2].isNull() ? request.params[2].get_obj() : UniValue(UniValue::VOBJ);
    CheckOptionKeys(options, {"snapshot_delay", "duration", "quorum", "threshold"});
    const int nNext = chainActive.Height() + 1;
    if (st.HasOpenProposal(nNext))
        throw JSONRPCError(RPC_INVALID_REQUEST, strprintf("The vault's proposal %s is open until block %d", st.proposal.GetHex(), st.nEndHeight));
    const int nDelay = options.exists("snapshot_delay") ? options["snapshot_delay"].get_int() : 10;
    const int nDuration = options.exists("duration") ? options["duration"].get_int() : 1440;
    if (nDelay < 0 || nDuration < 0 || nDuration > VAULT_MAX_VOTE_WINDOW)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "snapshot_delay >= 0, duration 0-525600");
    const int nQuorum = options.exists("quorum") ? options["quorum"].get_int() : st.nQuorumMin;
    const int nThreshold = options.exists("threshold") ? options["threshold"].get_int() : st.nThresholdMin;
    if (nQuorum < st.nQuorumMin || nQuorum > VAULT_MAX_BP || nThreshold < st.nThresholdMin || nThreshold > VAULT_MAX_BP)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("quorum %d-10000, threshold %d-10000 (the vault's minima)", st.nQuorumMin, st.nThresholdMin));
    const uint32_t nSnapshot = nNext + nDelay;
    const uint32_t nEnd = nSnapshot + VAULT_VOTE_DELAY + nDuration;
    const uint256 h = VaultActionHash(strName, a);
    CVaultTxRequest req;
    req.strOwnerToken = VaultOwnerToken(strName);
    req.dataScript = VaultProposalScript(strName, nSnapshot, nEnd, nQuorum, nThreshold, h);
    req.strVault = strName;
    const std::string txid = Send(pwallet, req);
    UniValue o(UniValue::VOBJ);
    o.push_back(Pair("txid", txid));
    o.push_back(Pair("action", ActionToJSON(a)));
    o.push_back(Pair("action_hash", HexStr(h.begin(), h.end())));
    o.push_back(Pair("snapshot_height", (int64_t)nSnapshot));
    o.push_back(Pair("voting_starts", (int64_t)nSnapshot + VAULT_VOTE_DELAY));
    o.push_back(Pair("end_height", (int64_t)nEnd));
    return o;
}

UniValue votevault(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "votevault \"proposal_txid\" \"choice\" ( options )\n"
            "\nVotes on a vault's binding proposal with every address of this wallet that held units of the vault after\n"
            "the snapshot block: one transaction with an asset voting ballot that spends one coin of each such address\n"
            "(its units of the vault go back to it). An address that has no coin left can't vote: send it a little coin\n"
            "first. A later ballot replaces an earlier one. The weight is what each address held after the snapshot block.\n"
            "\nArguments:\n"
            "1. \"proposal_txid\"   (string, required)\n"
            "2. \"choice\"          (string, required) \"yes\", \"no\" or \"abstain\"\n"
            "3. options           (object, optional) To vote with the units of a token-controlled address instead: the\n"
            "                  ballot spends its units (they go back to it) or, if it has none left, one of its coins\n"
            + strFromAddressHelp +
            "                  \"fee_from\": \"address\" (default) or \"wallet\"\n"
            "\nResult:\n\"txid\"\n" + strFromAddressResult +
            "\nExamples:\n"
            + HelpExampleCli("votevault", "\"txid\" \"yes\"")
            + HelpExampleCli("votevault", "\"txid\" \"yes\" '{\"from_address\":\"address\"}'"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    const uint256 txid = ParseHashV(request.params[0], "proposal_txid");
    auto it = vaultRegistry.mapProposals.find(txid);
    if (it == vaultRegistry.mapProposals.end())
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "No binding proposal with this txid");
    const CVaultState st = GetStoredVault(it->second);
    const std::string strChoice = request.params[1].get_str();
    const uint16_t nChoice = strChoice == "yes" ? 0 : strChoice == "no" ? 1 : strChoice == "abstain" ? 0xffff : 0xfffe;
    if (nChoice == 0xfffe)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "choice: yes, no or abstain");
    const int nNext = chainActive.Height() + 1;
    if (nNext < st.nSnapshotHeight + VAULT_VOTE_DELAY || nNext > st.nEndHeight)
        throw JSONRPCError(RPC_INVALID_REQUEST, strprintf("Voting is open in blocks %d to %d", st.nSnapshotHeight + VAULT_VOTE_DELAY, st.nEndHeight));
    const CScript ballot = VaultBallotScript(txid, chainActive[st.nSnapshotHeight]->GetBlockHash(), nChoice);
    const UniValue options = request.params.size() > 2 && !request.params[2].isNull() ? request.params[2].get_obj() : UniValue(UniValue::VOBJ);
    std::vector<std::string> vKeys = vFromAddressKeys;
    vKeys.push_back("fee_from");
    CheckOptionKeys(options, vKeys);
    if (FromAddress(options)) {
        const std::string strAddress = options["from_address"].get_str();
        const CScript holder = ScriptFromAddress(strAddress);
        if (!holder.IsPayToAssetAuthHash())
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "from_address is not a token-controlled address");
        auto itHolder = vaultRegistry.mapHolders.find(CVaultHolderKey(st.strName, holder));
        if (itHolder == vaultRegistry.mapHolders.end() || itHolder->second.Weight(st.nEpoch) <= 0)
            throw JSONRPCError(RPC_INVALID_REQUEST, "The token-controlled address held no " + st.strName + " after the snapshot block");
        AssetAuthSpendRequest spend;
        spend.vOuts.emplace_back(0, ballot);
        // Its units go back to it; without units, one of its coins does
        if (itHolder->second.nBalance > 0) {
            CScript back = holder;
            CAssetTransfer(st.strName, itHolder->second.nBalance).ConstructTransaction(back);
            spend.vOuts.emplace_back(0, back);
            spend.mapAssetsOut[st.strName] = itHolder->second.nBalance;
        } else {
            spend.fNeedAddressInput = true;
        }
        return SendFromAddress(pwallet, options, FeeFromOption(options, {"address", "wallet"}), spend);
    }
    if (options.size())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "These options need from_address");
    CVaultTxRequest req;
    req.dataScript = ballot;
    req.strVault = st.strName;
    req.fBallot = true;
    return Send(pwallet, req);
}

UniValue executevaultaction(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "executevaultaction \"name\" action ( options )\n"
            "\nCarries out the action of the vault's passed proposal, after its end height. The action must be the one\n"
            "voted on (its hash is in the proposal). Needs the owner token.\n"
            "\nArguments:\n"
            "1. \"name\"     (string, required) the vault\n"
            "2. action     (object, required) as given to proposevaultaction\n"
            "3. options    (object, optional) {\"deposit\": x (unmelt: default the face value; zero_remint: default 0),\n"
            "              \"to_address\": \"addr\" (units of unmelt and zero_remint), \"change_address\"}\n"
            "\nResult:\n\"txid\"\n" "\nExamples:\n"
            + HelpExampleCli("executevaultaction", "\"^ACME\" '{\"type\":\"zero_remint\",\"amount\":100}'"));
    CWallet* const pwallet = VaultWallet(request);
    if (!pwallet)
        return NullUniValue;
    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureVaultActive();
    CVaultPayload p;
    p.nOp = VAULT_OP_EXECUTE;
    p.strName = VaultNameParam(request.params[0]);
    CVaultState st;
    if (!GetVaultForNextBlock(p.strName, st))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Unknown vault: " + p.strName);
    if (st.proposal.IsNull())
        throw JSONRPCError(RPC_INVALID_REQUEST, p.strName + " has no binding proposal");
    p.proposal = st.proposal;
    p.action = ActionFromParam(request.params[1], &st);
    if (VaultActionHash(p.strName, p.action) != st.actionHash)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "This is not the action of the proposal (its hash differs)");
    UniValue options = request.params.size() > 2 && !request.params[2].isNull() ? request.params[2].get_obj() : UniValue(UniValue::VOBJ);
    CheckOptionKeys(options, {"deposit", "to_address", "change_address"});
    if (p.action.nType == VAULT_ACTION_UNMELT)
        p.nDeposit = options.exists("deposit") ? AmountFromValue(options["deposit"]) : st.FaceUp(p.action.nAmount);
    else if (p.action.nType == VAULT_ACTION_ZERO_REMINT)
        p.nDeposit = options.exists("deposit") ? AmountFromValue(options["deposit"]) : 0;
    CVaultTxRequest req;
    req.strOwnerToken = VaultOwnerToken(p.strName);
    req.dataScript = p.GetScript();
    req.nDataValue = p.nDeposit;
    req.strVault = p.strName;
    req.nCreated = p.Created();
    if (req.nCreated > 0)
        req.createdTo = DestinationOrNew(pwallet, options.exists("to_address") ? options["to_address"] : NullUniValue);
    if (p.action.nType == VAULT_ACTION_ZERO_REMINT)
        req.vOutputs.emplace_back(VAULT_REMINT_BURN, ScriptFromAddress(GetParams().ReissueAssetBurnAddress()));
    if (p.action.nType == VAULT_ACTION_WITHDRAW) {
        req.nRelease = p.action.nAmount;
        req.vOutputs.emplace_back(p.action.nAmount, st.terms.interestScript.empty() ? DestinationOrNew(pwallet, NullUniValue) : st.terms.interestScript);
    }
    if (options.exists("change_address"))
        req.changeDest = DecodeDestination(options["change_address"].get_str());
    return Send(pwallet, req);
}
#endif // ENABLE_WALLET

static const CRPCCommand commands[] =
{ //  category    name                      actor (function)         argNames
  //  ----------- ------------------------  -----------------------  ----------
    { "vaults",   "getvaultinfo",           &getvaultinfo,           {"name"} },
    { "vaults",   "listvaults",             &listvaults,             {"filter"} },
    { "vaults",   "getvaultsupply",         &getvaultsupply,         {} },
    { "vaults",   "getvaultschedule",       &getvaultschedule,       {"name", "periods"} },
    { "vaults",   "getvaultvote",           &getvaultvote,           {"name_or_proposal"} },
    { "vaults",   "vaultactionhash",        &vaultactionhash,        {"name", "action"} },
#ifdef ENABLE_WALLET
    { "vaults",   "issuevault",             &issuevault,             {"name", "qty", "fund", "options"} },
    { "vaults",   "topupvault",             &topupvault,             {"name", "amount", "options"} },
    { "vaults",   "meltvault",              &meltvault,              {"name", "qty", "to_address", "options"} },
    { "vaults",   "unmeltvault",            &unmeltvault,            {"name", "qty", "to_address", "options"} },
    { "vaults",   "remintvault",            &remintvault,            {"name", "qty", "to_address", "options"} },
    { "vaults",   "fundvaultreserve",       &fundvaultreserve,       {"name", "amount"} },
    { "vaults",   "withdrawvaultreserve",   &withdrawvaultreserve,   {"name", "amount"} },
    { "vaults",   "proposevaultaction",     &proposevaultaction,     {"name", "action", "options"} },
    { "vaults",   "votevault",              &votevault,              {"proposal_txid", "choice", "options"} },
    { "vaults",   "executevaultaction",     &executevaultaction,     {"name", "action", "options"} },
#endif
};

void RegisterVaultRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
