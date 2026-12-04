// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/assets.h"
#include "assets/assetsv2.h"
#include "assets/assettypes.h"

#include "amount.h"
#include "base58.h"
#include "chain.h"
#include "consensus/tx_verify.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "policy/policy.h"
#include "rpc/assetauth.h"
#include "rpc/safemode.h"
#include "rpc/server.h"
#include "script/script.h"
#include "script/standard.h"
#include "script/sign.h"
#include "txmempool.h"
#include "util.h"
#include "utilmoneystr.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "net.h"

#ifdef ENABLE_WALLET
#include "wallet/coincontrol.h"
#include "wallet/fees.h"
#include "wallet/wallet.h"
#include "wallet/rpcwallet.h"
#endif

#include <algorithm>
#include <map>
#include <set>

#include <univalue.h>

std::string AssetAuthActivationWarning()
{
    return AreAssetsV2Deployed() ? "" : "\nTHIS COMMAND IS NOT YET ACTIVE! P2AH (pay-to-asset-hash) has not been activated on this network.\n";
}

/**
 * Used by createassetauthaddress / addassetauthaddress:
 * Parses and validates (nrequired, [owner asset names]) into a canonical preimage
 */
static CAssetAuthPreimage _createassetauth_preimage(const UniValue& params)
{
    int nRequired = params[0].get_int();
    const UniValue& names = params[1].get_array();

    if (nRequired < 1)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "a P2AH address must require at least one owner asset to authorize spends");
    if ((int)names.size() < nRequired)
        throw JSONRPCError(RPC_INVALID_PARAMETER,
            strprintf("not enough owner assets supplied (got %u assets, but need at least %d to authorize)", names.size(), nRequired));
    if (names.size() > MAX_ASSET_AUTH_NAMES)
        throw JSONRPCError(RPC_INVALID_PARAMETER,
            strprintf("number of owner assets in a P2AH address can't be larger than %d", MAX_ASSET_AUTH_NAMES));

    std::vector<std::string> vNames;
    for (unsigned int i = 0; i < names.size(); i++) {
        std::string name = names[i].get_str();
        if (!IsAssetAuthName(name))
            throw JSONRPCError(RPC_INVALID_PARAMETER,
                strprintf("%s is not a valid owner asset name (NAME%s) or unique asset name (ROOT#TAG)", name, OWNER_TAG));
        vNames.push_back(name);
    }

    // Canonicalize: sort ascending and reject duplicates so a given set of names
    // always produces the same preimage and address
    std::sort(vNames.begin(), vNames.end());
    for (size_t i = 1; i < vNames.size(); i++) {
        if (vNames[i] == vNames[i - 1])
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("duplicate owner asset name: %s", vNames[i]));
    }

    CAssetAuthPreimage preimage((uint8_t)nRequired, vNames);

    std::string strError;
    if (!preimage.IsValid(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);

    return preimage;
}

static std::vector<unsigned char> SerializePreimage(const CAssetAuthPreimage& preimage)
{
    CDataStream ssPreimage(SER_NETWORK, PROTOCOL_VERSION);
    ssPreimage << preimage;
    return std::vector<unsigned char>(ssPreimage.begin(), ssPreimage.end());
}

static UniValue PreimageToUniValue(const CAssetAuthPreimage& preimage)
{
    UniValue result(UniValue::VOBJ);
    CAssetAuthID id(preimage.GetHash());
    std::vector<unsigned char> vchPreimage = SerializePreimage(preimage);

    result.push_back(Pair("address", EncodeDestination(id)));
    result.push_back(Pair("hash", HexStr(id.begin(), id.end()))); // script byte order
    result.push_back(Pair("preimage", HexStr(vchPreimage)));
    result.push_back(Pair("nrequired", preimage.nRequired));
    result.push_back(Pair("total", (int)preimage.vOwnerAssetNames.size()));

    UniValue assets(UniValue::VARR);
    for (const std::string& name : preimage.vOwnerAssetNames)
        assets.push_back(name);
    result.push_back(Pair("owner_assets", assets));

    // Whoever issues a name that isn't issued yet will control what is sent to the address
    UniValue warnings(UniValue::VARR);
    {
        LOCK(cs_main);
        CAssetsCache* cache = GetCurrentAssetCache();
        for (const std::string& name : preimage.vOwnerAssetNames) {
            const std::string strIssued = IsAssetNameAnOwner(name) ? name.substr(0, name.size() - 1) : name;
            if (cache && !cache->CheckIfAssetExists(strIssued))
                warnings.push_back(strprintf("%s is not issued on this chain", name));
        }
    }
    result.push_back(Pair("warnings", warnings));

    return result;
}

UniValue createassetauthaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2)
        throw std::runtime_error(
            "createassetauthaddress nrequired [\"owner_asset\",...]\n"
            + AssetAuthActivationWarning() +
            "\nCreates a pay-to-asset-hash (P2AH) address that requires nrequired of the given owner assets\n"
            "to move through any transaction that spends from it. Does not modify the wallet.\n"
            "\nKEEP THE RETURNED PREIMAGE: it is required to spend from the address.\n"

            "\nArguments:\n"
            "1. nrequired        (numeric, required) The number of owner assets that must move in the spending transaction\n"
            "2. \"owner_assets\"   (array, required) A json array of owner asset names (owner tokens NAME! and unique assets ROOT#TAG)\n"
            "     [\n"
            "       \"asset_name!\"   (string) owner asset name\n"
            "       ,...\n"
            "     ]\n"

            "\nResult:\n"
            "{\n"
            "  \"address\":\"address\",        (string) The P2AH address\n"
            "  \"hash\":\"hex\",               (string) The hash160 of the preimage\n"
            "  \"preimage\":\"hex\",           (string) The serialized preimage. KEEP THIS - it is required to spend\n"
            "  \"nrequired\": n,             (numeric) Number of owner assets that must move to authorize a spend\n"
            "  \"total\": n,                 (numeric) Total number of owner assets committed to\n"
            "  \"owner_assets\": [...],      (array) The canonical (sorted) owner asset names\n"
            "  \"warnings\": [...]           (array) Names that are not issued\n"
            "}\n"

            "\nExamples:\n"
            + HelpExampleCli("createassetauthaddress", "1 \"[\\\"MYASSET!\\\"]\"")
            + HelpExampleCli("createassetauthaddress", "2 \"[\\\"ALPHA!\\\",\\\"BETA!\\\",\\\"GAMMA!\\\"]\"")
            + HelpExampleRpc("createassetauthaddress", "2, \"[\\\"ALPHA!\\\",\\\"BETA!\\\",\\\"GAMMA!\\\"]\"")
        );

    CAssetAuthPreimage preimage = _createassetauth_preimage(request.params);
    return PreimageToUniValue(preimage);
}

UniValue getassetauthaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getassetauthaddress \"asset_name\"\n"
            + AssetAuthActivationWarning() +
            "\nThe P2AH address that the holder of one token controls, from the name alone.\n"

            "\nArguments:\n"
            "1. \"asset_name\"   (string, required) An asset (its owner token is meant), owner token or unique asset\n"

            "\nResult:\n"
            "{ ... }          (object) As createassetauthaddress 1 [\"NAME!\"]\n"

            "\nExamples:\n"
            + HelpExampleCli("getassetauthaddress", "\"ACME\"")
            + HelpExampleRpc("getassetauthaddress", "\"ACME#CFO\"")
        );

    std::string name = request.params[0].get_str();
    if (!IsAssetAuthName(name))
        name += OWNER_TAG;
    if (!IsAssetAuthName(name))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s has no owner token and is not a unique asset", request.params[0].get_str()));
    return PreimageToUniValue(CAssetAuthPreimage(1, {name}));
}

UniValue getassetauthinfo(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getassetauthinfo \"address_or_hex\"\n"
            + AssetAuthActivationWarning() +
            "\nDecodes a P2AH address or a hex-encoded P2AH preimage.\n"
            "\nIf an address is given, the preimage is looked up in the wallet (if available).\n"
            "If a hex preimage is given, it is decoded directly.\n"

            "\nArguments:\n"
            "1. \"address_or_hex\"   (string, required) A P2AH address or hex-encoded preimage\n"

            "\nResult (preimage known):\n"
            "{\n"
            "  \"address\":\"address\",        (string) The P2AH address\n"
            "  \"hash\":\"hex\",               (string) The hash160 of the preimage\n"
            "  \"known\": true,              (boolean) Whether the preimage is known\n"
            "  \"preimage\":\"hex\",           (string) The serialized preimage\n"
            "  \"nrequired\": n,             (numeric) Number of owner assets that must move to authorize a spend\n"
            "  \"total\": n,                 (numeric) Total number of owner assets committed to\n"
            "  \"owner_assets\": [...]       (array) The owner asset names\n"
            "}\n"
            "\nResult (preimage unknown):\n"
            "{\n"
            "  \"address\":\"address\",        (string) The P2AH address\n"
            "  \"hash\":\"hex\",               (string) The committed hash\n"
            "  \"known\": false              (boolean) The preimage is not known to this node\n"
            "}\n"

            "\nExamples:\n"
            + HelpExampleCli("getassetauthinfo", "\"address\"")
            + HelpExampleRpc("getassetauthinfo", "\"hexpreimage\"")
        );

    std::string param = request.params[0].get_str();

    // Case 1: hex preimage
    if (IsHex(param)) {
        std::vector<unsigned char> vchPreimage = ParseHex(param);
        CAssetAuthPreimage preimage;
        std::string strError;
        if (!AssetAuthPreimageStrictFromRaw(vchPreimage, preimage, strError))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Failed to decode hex as a P2AH preimage: %s", strError));

        UniValue result = PreimageToUniValue(preimage);
        result.push_back(Pair("known", true));
        return result;
    }

    // Case 2: P2AH address
    CTxDestination dest = DecodeDestination(param);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid address or hex preimage: ") + param);

    const CAssetAuthID* assetAuthID = boost::get<CAssetAuthID>(&dest);
    if (!assetAuthID)
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Not a P2AH address: ") + param);

    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("address", param));
    result.push_back(Pair("hash", HexStr(assetAuthID->begin(), assetAuthID->end())));

#ifdef ENABLE_WALLET
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (pwallet) {
        std::vector<unsigned char> vchPreimage;
        if (pwallet->GetAssetAuthPreimage(*assetAuthID, vchPreimage)) {
            CAssetAuthPreimage preimage;
            std::string strStrictError;
            if (AssetAuthPreimageStrictFromRaw(vchPreimage, preimage, strStrictError)) {
                UniValue full = PreimageToUniValue(preimage);
                full.push_back(Pair("known", true));
                return full;
            }
            // fall through to unknown on strict-validation failure
        }
    }
#endif

    result.push_back(Pair("known", false));
    return result;
}

UniValue verifyassetauth(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 2)
        throw std::runtime_error(
            "verifyassetauth \"hexstring\" ( [{\"txid\":\"id\",\"vout\":n,\"scriptPubKey\":\"hex\"},...] )\n"
            + AssetAuthActivationWarning() +
            "\nVerifies the P2AH (pay-to-asset-hash) authorization of a raw transaction.\n"
            "\nFor each P2AH input, reports whether the revealed preimage matches the committed hash and\n"
            "whether enough of the committed owner assets move through the transaction to authorize the spend.\n"
            "\nThis checks the authorization graph only. It does not verify signatures, fees or value\n"
            "conservation, and a \"valid\" result does not mean the transaction would be accepted into the\n"
            "mempool. Inputs provided through prevtxs override the chain and mempool view for those\n"
            "prevouts, so the result is only as accurate as the supplied context.\n"
            "\nThe transaction's inputs are looked up in the UTXO set and mempool. Inputs that are not found\n"
            "there can be provided through the prevtxs parameter.\n"

            "\nArguments:\n"
            "1. \"hexstring\"     (string, required) The hex string of the raw transaction\n"
            "2. \"prevtxs\"       (array, optional) An array of previous dependent transaction outputs\n"
            "     [\n"
            "       {\n"
            "         \"txid\":\"id\",            (string, required) The transaction id\n"
            "         \"vout\":n,               (numeric, required) The output number\n"
            "         \"scriptPubKey\": \"hex\",  (string, required) The output script\n"
            "         \"amount\": value         (numeric, optional) The amount spent\n"
            "       }\n"
            "       ,...\n"
            "     ]\n"

            "\nResult:\n"
            "{\n"
            "  \"valid\": true|false,          (boolean) Whether every P2AH input in the transaction is authorized\n"
            "  \"active\": true|false,         (boolean) Whether the P2AH deployment is active\n"
            "  \"inputs\": [                   (array) Details for each P2AH input\n"
            "    {\n"
            "      \"vin\": n,                 (numeric) The input index\n"
            "      \"txid\": \"id\",             (string) The previous transaction id\n"
            "      \"vout\": n,                (numeric) The previous output index\n"
            "      \"nrequired\": n,           (numeric) Owner assets required to move\n"
            "      \"total\": n,               (numeric) Total owner assets committed to\n"
            "      \"owner_assets\": [...],    (array) The committed owner asset names\n"
            "      \"moved\": [...],           (array) The committed owner assets that move in this transaction\n"
            "      \"authorized\": true|false  (boolean) Whether this input is authorized\n"
            "    }\n"
            "    ,...\n"
            "  ]\n"
            "}\n"

            "\nExamples:\n"
            + HelpExampleCli("verifyassetauth", "\"hexstring\"")
            + HelpExampleRpc("verifyassetauth", "\"hexstring\"")
        );

    ObserveSafeMode();

    CMutableTransaction mtx;
    if (!DecodeHexTx(mtx, request.params[0].get_str(), true))
        throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "TX decode failed");
    CTransaction tx(mtx);

    // Build a view of the inputs from the UTXO set, mempool, and any provided prevtxs
    CCoinsView viewDummy;
    CCoinsViewCache view(&viewDummy);
    {
        LOCK2(cs_main, mempool.cs);
        CCoinsViewCache &viewChain = *pcoinsTip;
        CCoinsViewMemPool viewMempool(&viewChain, mempool);
        view.SetBackend(viewMempool); // temporarily switch cache backend to db+mempool view

        for (const CTxIn& txin : tx.vin) {
            view.AccessCoin(txin.prevout); // Load entries from viewChain into view; can fail.
        }

        view.SetBackend(viewDummy); // switch back to avoid locking mempool for too long
    }

    // Overlay user-provided prevouts
    if (request.params.size() > 1 && !request.params[1].isNull()) {
        UniValue prevTxs = request.params[1].get_array();
        for (unsigned int idx = 0; idx < prevTxs.size(); idx++) {
            const UniValue& p = prevTxs[idx];
            if (!p.isObject())
                throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "expected object with {\"txid\",\"vout\",\"scriptPubKey\"}");

            UniValue prevOut = p.get_obj();
            RPCTypeCheckObj(prevOut,
                {
                    {"txid", UniValueType(UniValue::VSTR)},
                    {"vout", UniValueType(UniValue::VNUM)},
                    {"scriptPubKey", UniValueType(UniValue::VSTR)},
                });

            uint256 txid = ParseHashO(prevOut, "txid");
            int nOut = find_value(prevOut, "vout").get_int();
            if (nOut < 0)
                throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "vout must be positive");

            COutPoint out(txid, nOut);
            std::vector<unsigned char> pkData(ParseHexO(prevOut, "scriptPubKey"));
            CScript scriptPubKey(pkData.begin(), pkData.end());

            Coin newcoin;
            newcoin.out.scriptPubKey = scriptPubKey;
            newcoin.out.nValue = 0;
            if (prevOut.exists("amount")) {
                newcoin.out.nValue = AmountFromValue(find_value(prevOut, "amount"));
            }
            newcoin.nHeight = MEMPOOL_HEIGHT; // counts as created with P2AH active
            view.AddCoin(out, std::move(newcoin), true);
        }
    }

    // Make sure all inputs are available; report which are missing
    UniValue inputs(UniValue::VARR);
    bool fAllInputsAvailable = true;
    for (size_t i = 0; i < tx.vin.size(); i++) {
        const Coin& coin = view.AccessCoin(tx.vin[i].prevout);
        if (coin.IsSpent()) {
            fAllInputsAvailable = false;
            UniValue input(UniValue::VOBJ);
            input.push_back(Pair("vin", (int)i));
            input.push_back(Pair("txid", tx.vin[i].prevout.hash.GetHex()));
            input.push_back(Pair("vout", (int)tx.vin[i].prevout.n));
            input.push_back(Pair("error", "input not found in UTXO set, mempool, or prevtxs"));
            inputs.push_back(input);
        }
    }

    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("active", AreAssetsV2Deployed()));

    if (!fAllInputsAvailable) {
        result.push_back(Pair("valid", false));
        result.push_back(Pair("inputs", inputs));
        return result;
    }

    // Run the same authorization check that consensus runs
    std::string strError;
    std::vector<CAssetAuthInputInfo> vInfo;
    int nAssetsV2Height;
    {
        LOCK(cs_main);
        nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    }
    // Not active yet: say what the result will be, as if every output of the form were P2AH
    bool fValid = CheckTxAssetAuthInputs(tx, view, std::max(nAssetsV2Height, 0), strError, &vInfo);

    for (const auto& info : vInfo) {
        UniValue input(UniValue::VOBJ);
        input.push_back(Pair("vin", (int)info.nIndex));
        input.push_back(Pair("txid", tx.vin[info.nIndex].prevout.hash.GetHex()));
        input.push_back(Pair("vout", (int)tx.vin[info.nIndex].prevout.n));
        input.push_back(Pair("nrequired", info.preimage.nRequired));
        input.push_back(Pair("total", (int)info.preimage.vOwnerAssetNames.size()));

        UniValue assets(UniValue::VARR);
        for (const std::string& name : info.preimage.vOwnerAssetNames)
            assets.push_back(name);
        input.push_back(Pair("owner_assets", assets));

        UniValue moved(UniValue::VARR);
        for (const std::string& name : info.vAuthorizingAssets)
            moved.push_back(name);
        input.push_back(Pair("moved", moved));

        input.push_back(Pair("authorized", info.fAuthorized));
        if (!info.fAuthorized)
            input.push_back(Pair("error", "bad-txns-assetauth-insufficient-owner-movement"));
        inputs.push_back(input);
    }

    result.push_back(Pair("valid", fValid));
    if (!fValid && !strError.empty())
        result.push_back(Pair("error", strError));
    result.push_back(Pair("inputs", inputs));
    return result;
}

#ifdef ENABLE_WALLET

UniValue addassetauthaddress(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "addassetauthaddress nrequired [\"owner_asset\",...] ( \"account\" )\n"
            + AssetAuthActivationWarning() +
            "\nCreates a pay-to-asset-hash (P2AH) address, stores the preimage in the wallet, and starts\n"
            "watching the address so its UTXOs are tracked. Returns the same information as createassetauthaddress.\n"
            "Earlier transactions of the address are found with rescanblockchain. Back up the preimage.\n"

            "\nArguments:\n"
            "1. nrequired        (numeric, required) The number of owner assets that must move in the spending transaction\n"
            "2. \"owner_assets\"   (array, required) A json array of owner asset names (owner tokens NAME! and unique assets ROOT#TAG)\n"
            "     [\n"
            "       \"asset_name!\"   (string) owner asset name\n"
            "       ,...\n"
            "     ]\n"
            "3. \"account\"        (string, optional) DEPRECATED. An account to assign the address to\n"

            "\nResult:\n"
            "{\n"
            "  \"address\":\"address\",        (string) The P2AH address\n"
            "  \"hash\":\"hex\",               (string) The hash160 of the preimage\n"
            "  \"preimage\":\"hex\",           (string) The serialized preimage (also stored in the wallet)\n"
            "  \"nrequired\": n,             (numeric) Number of owner assets that must move to authorize a spend\n"
            "  \"total\": n,                 (numeric) Total number of owner assets committed to\n"
            "  \"owner_assets\": [...],      (array) The canonical (sorted) owner asset names\n"
            "  \"warnings\": [...]           (array) Names that are not issued\n"
            "}\n"

            "\nExamples:\n"
            + HelpExampleCli("addassetauthaddress", "1 \"[\\\"MYASSET!\\\"]\"")
            + HelpExampleRpc("addassetauthaddress", "2, \"[\\\"ALPHA!\\\",\\\"BETA!\\\",\\\"GAMMA!\\\"]\"")
        );

    LOCK2(cs_main, pwallet->cs_wallet);

    std::string strAccount;
    if (request.params.size() > 2 && !request.params[2].isNull()) {
        strAccount = request.params[2].get_str();
        if (strAccount == "*")
            throw JSONRPCError(RPC_WALLET_INVALID_ACCOUNT_NAME, "Invalid account name");
    }

    CAssetAuthPreimage preimage = _createassetauth_preimage(request.params);
    CAssetAuthID id(preimage.GetHash());

    if (!pwallet->WatchAssetAuth(preimage, 0))
        throw JSONRPCError(RPC_WALLET_ERROR, "Failed to add the P2AH address to the wallet");

    pwallet->SetAddressBook(id, strAccount, "send");

    return PreimageToUniValue(preimage);
}

/** A P2AH output of this wallet's transactions */
struct P2AHUtxo {
    COutPoint outpoint;
    CTxOut txout;
    std::string assetName; // empty if RVN-only
    CAmount assetAmount;
    uint160 vault;
    int nDepth;
};

/** Every unspent P2AH output in the wallet: the form, and created with P2AH active */
static std::vector<P2AHUtxo> CollectVaultUtxos(CWallet* pwallet)
{
    std::vector<P2AHUtxo> result;
    for (const auto& entry : pwallet->mapWallet) {
        const CWalletTx& wtx = entry.second;
        if (wtx.IsCoinBase() && wtx.GetBlocksToMaturity() > 0)
            continue;
        for (unsigned int i = 0; i < wtx.tx->vout.size(); i++) {
            const CTxOut& txout = wtx.tx->vout[i];
            P2AHUtxo utxo;
            if (!AssetAuthHashFromScript(txout.scriptPubKey, utxo.vault) || !pwallet->IsAssetAuthOutput(wtx, i) ||
                pwallet->IsSpent(entry.first, i) || pwallet->IsLockedCoin(entry.first, i))
                continue;
            utxo.outpoint = COutPoint(entry.first, i);
            utxo.txout = txout;
            utxo.assetAmount = 0;
            utxo.nDepth = wtx.GetDepthInMainChain();
            if (txout.scriptPubKey.IsAnyAssetScript())
                GetAssetInfoFromScript(txout.scriptPubKey, utxo.assetName, utxo.assetAmount);
            result.push_back(utxo);
        }
    }
    return result;
}

UniValue listassetauthutxos(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "listassetauthutxos \"address\"\n"
            + AssetAuthActivationWarning() +
            "\nLists the UTXOs held at a P2AH address that this wallet is watching.\n"
            "The address must have been added with addassetauthaddress.\n"

            "\nArguments:\n"
            "1. \"address\"   (string, required) The P2AH address\n"

            "\nResult:\n"
            "[\n"
            "  {\n"
            "    \"txid\": \"id\",          (string) The transaction id\n"
            "    \"vout\": n,             (numeric) The output index\n"
            "    \"amount\": x.xxx,       (numeric) The RVN amount\n"
            "    \"confirmations\": n,    (numeric) The number of confirmations\n"
            "    \"asset\": {             (object, optional) Asset held at this output, if any\n"
            "      \"name\": \"name\",      (string) The asset name\n"
            "      \"amount\": x.xxx      (numeric) The asset amount\n"
            "    }\n"
            "  }\n"
            "  ,...\n"
            "]\n"

            "\nExamples:\n"
            + HelpExampleCli("listassetauthutxos", "\"address\"")
            + HelpExampleRpc("listassetauthutxos", "\"address\"")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    CTxDestination dest = DecodeDestination(request.params[0].get_str());
    const CAssetAuthID* assetAuthID = boost::get<CAssetAuthID>(&dest);
    if (!assetAuthID)
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Not a P2AH address");

    UniValue results(UniValue::VARR);
    for (const P2AHUtxo& utxo : CollectVaultUtxos(pwallet)) {
        if (utxo.vault != *assetAuthID)
            continue;
        UniValue entry(UniValue::VOBJ);
        entry.push_back(Pair("txid", utxo.outpoint.hash.GetHex()));
        entry.push_back(Pair("vout", (int)utxo.outpoint.n));
        entry.push_back(Pair("amount", ValueFromAmount(utxo.txout.nValue)));
        entry.push_back(Pair("confirmations", utxo.nDepth));
        if (!utxo.assetName.empty()) {
            UniValue asset(UniValue::VOBJ);
            asset.push_back(Pair("name", utxo.assetName));
            asset.push_back(Pair("amount", ValueFromAmount(utxo.assetAmount)));
            entry.push_back(Pair("asset", asset));
        }
        results.push_back(entry);
    }

    return results;
}

static bool GetVaultPreimage(const CWallet* pwallet, const uint160& hash, CAssetAuthPreimage& preimage)
{
    std::vector<unsigned char> vchPreimage;
    std::string strError;
    return pwallet->GetAssetAuthPreimage(hash, vchPreimage) && AssetAuthPreimageStrictFromRaw(vchPreimage, preimage, strError);
}

UniValue listassetauthaddresses(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
            "listassetauthaddresses\n"
            + AssetAuthActivationWarning() +
            "\nLists the P2AH addresses whose preimage this wallet knows. Back up the preimages of addresses with more\n"
            "than one name: they can't be derived from the seed.\n"

            "\nResult:\n"
            "[\n"
            "  {\n"
            "    \"address\": \"address\",      (string) The P2AH address\n"
            "    \"preimage\": \"hex\",         (string) The preimage\n"
            "    \"nrequired\": n,            (numeric) Number of tokens that must move to authorize a spend\n"
            "    \"owner_assets\": [...],     (array) The asset names committed to\n"
            "    \"held_by_wallet\": [...],   (array) The ones this wallet can sign for\n"
            "    \"balance\": x.xxx,          (numeric) RVN at the address\n"
            "    \"assets\": {\"NAME\": x}      (object) Assets at the address\n"
            "  }\n"
            "  ,...\n"
            "]\n"

            "\nExamples:\n"
            + HelpExampleCli("listassetauthaddresses", "")
            + HelpExampleRpc("listassetauthaddresses", "")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    pwallet->WatchAssetAuthOfHeldTokens();

    std::set<std::string> setHeld;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
    for (const auto& item : mapAssetCoins) {
        for (const COutput& out : item.second) {
            if (out.fSpendable && !out.tx->tx->vout[out.i].scriptPubKey.IsAssetAuthScript())
                setHeld.insert(item.first);
        }
    }

    const std::vector<P2AHUtxo> vUtxos = CollectVaultUtxos(pwallet);
    UniValue results(UniValue::VARR);
    for (const auto& item : pwallet->GetAssetAuthPreimages()) {
        CAssetAuthPreimage preimage;
        if (!GetVaultPreimage(pwallet, item.first, preimage))
            continue;
        UniValue entry(UniValue::VOBJ);
        entry.push_back(Pair("address", EncodeDestination(CAssetAuthID(item.first))));
        entry.push_back(Pair("preimage", HexStr(item.second)));
        entry.push_back(Pair("nrequired", preimage.nRequired));
        UniValue names(UniValue::VARR), held(UniValue::VARR), assets(UniValue::VOBJ);
        for (const std::string& name : preimage.vOwnerAssetNames) {
            names.push_back(name);
            if (setHeld.count(name))
                held.push_back(name);
        }
        CAmount nBalance = 0;
        std::map<std::string, CAmount> mapAssets;
        for (const P2AHUtxo& utxo : vUtxos) {
            if (utxo.vault != item.first)
                continue;
            nBalance += utxo.txout.nValue;
            if (!utxo.assetName.empty())
                mapAssets[utxo.assetName] += utxo.assetAmount;
        }
        for (const auto& asset : mapAssets)
            assets.push_back(Pair(asset.first, ValueFromAmount(asset.second)));
        entry.push_back(Pair("owner_assets", names));
        entry.push_back(Pair("held_by_wallet", held));
        entry.push_back(Pair("balance", ValueFromAmount(nBalance)));
        entry.push_back(Pair("assets", assets));
        results.push_back(entry);
    }
    return results;
}

/** Token that the wallet (or, as a root named by the caller, somebody else) can sign for */
struct AuthKeyInput {
    std::string assetName;
    COutPoint outpoint;
    CTxOut txout;
    bool fMine;
};

/** Watched P2AH input spent to authorize a chained spend; its token returns to this P2AH */
struct AuthP2AHInput {
    P2AHUtxo utxo;
    CAssetAuthPreimage preimage;
};

/** Maximum chained-P2AH resolution depth and total candidate attempts.
 *  Both bounds only guard pathological wallet states; realistic chains are tiny. */
static const unsigned int MAX_ASSET_AUTH_RESOLVE_DEPTH = 8;
static const unsigned long MAX_ASSET_AUTH_RESOLVE_STEPS = 8192;

/**
 * Finds tokens that satisfy the preimages. A token exists once, so it is in one place: held by a key (or script) the
 * wallet can sign for, named by the caller, or at a vault of this wallet, which then has to be opened too. Selected
 * tokens serve every preimage that names them, as in consensus.
 */
struct AssetAuthResolver {
    CWallet* pwallet;
    std::map<std::string, AuthKeyInput> mapRoots;   // tokens that can be moved by signing
    std::map<std::string, P2AHUtxo> mapVaultTokens; // tokens held at vaults
    std::vector<AuthKeyInput> vKeyInputs;
    std::vector<AuthP2AHInput> vP2AHInputs;
    std::set<std::string> setSelected;
    std::set<uint160> setOpening; // vaults being resolved, to stop at rings
    unsigned long nSteps = 0;

    AssetAuthResolver(CWallet* pwalletIn, const std::vector<P2AHUtxo>& vUtxos, const std::map<std::string, COutPoint>& mapGivenRoots) : pwallet(pwalletIn)
    {
        std::map<std::string, std::vector<COutput> > mapAssetCoins;
        pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
        for (const auto& item : mapAssetCoins) {
            if (!IsAssetAuthName(item.first))
                continue;
            for (const COutput& out : item.second) {
                const CTxOut& txout = out.tx->tx->vout[out.i];
                if (out.fSpendable && !txout.scriptPubKey.IsAssetAuthScript())
                    mapRoots[item.first] = AuthKeyInput{item.first, COutPoint(out.tx->GetHash(), out.i), txout, true};
            }
        }
        for (const auto& root : mapGivenRoots) {
            Coin coin;
            {
                LOCK(mempool.cs);
                CCoinsViewMemPool view(pcoinsTip, mempool);
                if (!view.GetCoin(root.second, coin) || mempool.isSpent(root.second))
                    throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Root %s: output not found or spent", root.first));
            }
            std::string strName;
            CAmount nAmount = 0;
            if (!GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount) || strName != root.first)
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Root %s: the output does not hold it", root.first));
            if (IsAssetAuthInput(coin, GetAssetsV2Height(chainActive.Tip())))
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Root %s: the output is a P2AH output", root.first));
            if (!mapRoots.count(root.first))
                mapRoots[root.first] = AuthKeyInput{root.first, root.second, coin.out, false};
        }
        for (const P2AHUtxo& utxo : vUtxos) {
            if (IsAssetAuthName(utxo.assetName))
                mapVaultTokens[utxo.assetName] = utxo;
        }
    }

    bool Token(const std::string& name, unsigned int nDepth)
    {
        if (++nSteps > MAX_ASSET_AUTH_RESOLVE_STEPS)
            return false;
        if (setSelected.count(name))
            return true;
        auto root = mapRoots.find(name);
        if (root != mapRoots.end()) {
            vKeyInputs.push_back(root->second);
            setSelected.insert(name);
            return true;
        }
        auto held = mapVaultTokens.find(name);
        CAssetAuthPreimage preimage;
        if (held == mapVaultTokens.end() || !GetVaultPreimage(pwallet, held->second.vault, preimage))
            return false;
        // All or nothing: a vault that can't be opened leaves nothing selected
        const AssetAuthResolver saved(*this);
        if (Vault(held->second.vault, preimage, nDepth + 1)) {
            vP2AHInputs.push_back(AuthP2AHInput{held->second, preimage});
            setSelected.insert(name);
            return true;
        }
        const unsigned long nStepsUsed = nSteps;
        *this = saved;
        nSteps = nStepsUsed;
        return false;
    }

    //! Any nRequired of the names
    bool Vault(const uint160& hash, const CAssetAuthPreimage& preimage, unsigned int nDepth)
    {
        if (nDepth > MAX_ASSET_AUTH_RESOLVE_DEPTH || setOpening.count(hash))
            return false;
        setOpening.insert(hash);
        unsigned int nFound = 0;
        for (const std::string& name : preimage.vOwnerAssetNames) {
            if (nFound < preimage.nRequired && Token(name, nDepth))
                nFound++;
        }
        setOpening.erase(hash);
        return nFound >= preimage.nRequired;
    }
};

/** Options of spendassetauth, createassetauthtx and walletassetauthop */
struct AssetAuthOptions {
    bool fFeeFromWallet = false;
    bool fRootSame = false;
    std::map<std::string, CTxDestination> mapTokenOutputs; // from root_change and token_outputs
    std::map<std::string, COutPoint> mapRoots;
    bool fAllowUnissued = false;
    bool fAllowSelfLock = false;
    bool fBroadcast = true;
};

static const std::string strAssetAuthOptionsHelp =
    "       \"fee_from\": \"address|wallet\" (string, default address) Where the fee comes from. If the token-controlled\n"
    "                                  address can't pay it, the wallet does. Change always goes back to its source: coin\n"
    "                                  of the wallet never goes to the token-controlled address. (\"vault\" is a deprecated\n"
    "                                  name for \"address\")\n"
    "       \"root_change\": \"fresh|same\" or {\"NAME!\":\"address\"}  (string or object, default fresh) Where tokens held by\n"
    "                                  keys of this wallet go: a new address, or the address they came from\n"
    "       \"token_outputs\": {\"NAME!\":\"address\"}  (object) New holders for tokens that authorize this spend\n"
    "       \"allow_unissued\": bool     (boolean, default false) Allow outputs to P2AH addresses that name unissued assets\n"
    "       \"allow_selflock\": bool     (boolean, default false) Allow outputs that lock a token for ever\n";

static CTxDestination ParseAssetAuthDestination(const std::string& str)
{
    CTxDestination dest = DecodeDestination(str);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + str);
    return dest;
}

static AssetAuthOptions ParseAssetAuthOptions(const UniValue& value)
{
    AssetAuthOptions options;
    if (value.isNull())
        return options;
    const UniValue& obj = value.get_obj();
    for (const std::string& key : obj.getKeys()) {
        const UniValue& v = obj[key];
        if (key == "fee_from") {
            // "vault": the name before token-controlled addresses were called so; still accepted
            if (v.get_str() != "address" && v.get_str() != "vault" && v.get_str() != "wallet")
                throw JSONRPCError(RPC_INVALID_PARAMETER, "fee_from must be \"address\" or \"wallet\"");
            options.fFeeFromWallet = v.get_str() == "wallet";
        } else if (key == "root_change" && v.isStr()) {
            if (v.get_str() != "fresh" && v.get_str() != "same")
                throw JSONRPCError(RPC_INVALID_PARAMETER, "root_change must be \"fresh\", \"same\" or an object");
            options.fRootSame = v.get_str() == "same";
        } else if (key == "root_change" || key == "token_outputs") {
            for (const std::string& name : v.get_obj().getKeys())
                options.mapTokenOutputs[name] = ParseAssetAuthDestination(v[name].get_str());
        } else if (key == "roots") {
            for (const std::string& name : v.get_obj().getKeys()) {
                const int nOut = find_value(v[name].get_obj(), "vout").get_int();
                if (nOut < 0)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "vout must be positive");
                options.mapRoots[name] = COutPoint(ParseHashO(v[name].get_obj(), "txid"), nOut);
            }
        } else if (key == "allow_unissued") {
            options.fAllowUnissued = v.get_bool();
        } else if (key == "allow_selflock") {
            options.fAllowSelfLock = v.get_bool();
        } else if (key == "broadcast") {
            options.fBroadcast = v.get_bool();
        } else {
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Unknown option %s", key));
        }
    }
    return options;
}

/** A transaction that spends from a vault */
struct AssetAuthTx {
    CMutableTransaction mtx;
    std::vector<CTxOut> vPrevouts; // by input
    UniValue tokensMoved{UniValue::VARR};
    UniValue tokenDestinations{UniValue::VARR};
    CAmount nFee = 0;
};

/** What the caller wants from the vault */
struct AssetAuthRequest {
    std::vector<CTxOut> vOuts;                  // first outputs
    std::vector<CTxOut> vLastOuts;              // last outputs: new assets and reissues
    std::map<std::string, CAmount> mapAssetsOut; // assets in vOuts that come from the vault
    CTxDestination changeDest;                  // vault change
    bool fWalletMayPayOuts = false;             // the wallet pays the coin of vOuts (burns) if the vault can't
};

static size_t EstimateInputSize(CWallet* pwallet, const CTxOut& prevout, SignatureData& sigdata)
{
    if (ProduceSignature(DummySignatureCreator(pwallet), prevout.scriptPubKey, sigdata))
        return 0; // in the transaction
    // Somebody else signs this one: a key, or a few signatures and a redeem script
    sigdata = SignatureData();
    return prevout.scriptPubKey.IsP2SHAssetScript() ? 400 : 110;
}

/**
 * Build the unsigned transaction: the tokens that open the vault, the vault's coins and assets, the outputs, and the
 * fee. Change goes back to where it came from: the vault's to the vault (or the change address the caller gave), the
 * wallet's to a new wallet address.
 */
static AssetAuthTx BuildAssetAuthTx(CWallet* pwallet, const CAssetAuthID& vault, const CAssetAuthPreimage& preimage,
                                    const AssetAuthRequest& requested, const AssetAuthOptions& options, CReserveKey& reservekey)
{
    const std::vector<P2AHUtxo> vUtxos = CollectVaultUtxos(pwallet);

    // ---- Authorization ----
    AssetAuthResolver resolver(pwallet, vUtxos, options.mapRoots);
    if (!resolver.Vault(vault, preimage, 0)) {
        std::string strNeed;
        for (const auto& name : preimage.vOwnerAssetNames)
            strNeed += (strNeed.empty() ? "" : ", ") + name;
        throw JSONRPCError(RPC_WALLET_ERROR,
            strprintf("Wallet cannot authorize this spend. Need %d of [%s] from keys or a watched P2AH chain",
                preimage.nRequired, strNeed));
    }

    AssetAuthTx result;
    CMutableTransaction& mtx = result.mtx;
    std::set<COutPoint> setUsed;
    auto addInput = [&](const COutPoint& outpoint, const CTxOut& prevout) {
        if (!setUsed.insert(outpoint).second)
            throw JSONRPCError(RPC_WALLET_ERROR, "Internal error: input selected twice");
        mtx.vin.push_back(CTxIn(outpoint));
        result.vPrevouts.push_back(prevout);
    };

    // Where each token goes that is moved only to authorize
    std::vector<CTxOut> vTokenOuts;
    auto addToken = [&](const std::string& name, const CScript& defaultScript) {
        result.tokensMoved.push_back(name);
        CScript script = defaultScript;
        if (options.mapTokenOutputs.count(name))
            script = GetScriptForDestination(options.mapTokenOutputs.at(name));
        else if (requested.mapAssetsOut.count(name)) {
            // The caller's own output moves it
            CTxDestination dest;
            for (const CTxOut& out : requested.vOuts) {
                std::string strName;
                CAmount nAmount;
                if (out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(out.scriptPubKey, strName, nAmount) && strName == name)
                    ExtractDestination(out.scriptPubKey, dest);
            }
            result.tokenDestinations.push_back(EncodeDestination(dest));
            return;
        }
        CTxDestination dest;
        ExtractDestination(script, dest);
        result.tokenDestinations.push_back(EncodeDestination(dest));
        CAssetTransfer(name, OWNER_ASSET_AMOUNT).ConstructTransaction(script);
        vTokenOuts.push_back(CTxOut(0, script));
    };
    for (const AuthKeyInput& in : resolver.vKeyInputs) {
        addInput(in.outpoint, in.txout);
        CTxDestination dest;
        ExtractDestination(in.txout.scriptPubKey, dest);
        // A token of somebody else, or one behind a script, returns to where it was
        if (in.fMine && !options.fRootSame && !options.mapTokenOutputs.count(in.assetName) &&
            !requested.mapAssetsOut.count(in.assetName) && boost::get<CKeyID>(&dest)) {
            CPubKey newKey;
            if (!pwallet->GetKeyFromPool(newKey))
                throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Keypool ran out, please call keypoolrefill first");
            dest = newKey.GetID();
        }
        addToken(in.assetName, GetScriptForDestination(dest));
    }
    std::set<std::string> setChained;
    for (const AuthP2AHInput& in : resolver.vP2AHInputs) {
        addInput(in.utxo.outpoint, in.utxo.txout);
        setChained.insert(in.utxo.assetName);
        addToken(in.utxo.assetName, GetScriptForDestination(CAssetAuthID(in.utxo.vault)));
    }
    for (const auto& item : options.mapTokenOutputs) {
        if (!resolver.setSelected.count(item.first))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s does not authorize this spend, use an output for it", item.first));
        if (requested.mapAssetsOut.count(item.first))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s is in both the outputs and the options", item.first));
    }

    // ---- Assets from the vault ----
    CAmount nVaultIn = 0;
    std::map<std::string, CAmount> mapAssetsIn;
    for (const auto& assetOut : requested.mapAssetsOut) {
        if (resolver.setSelected.count(assetOut.first)) {
            if (assetOut.second != OWNER_ASSET_AMOUNT)
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("The amount of %s must be 1", assetOut.first));
            continue; // in already, as a token
        }
        CAmount& nGathered = mapAssetsIn[assetOut.first];
        for (const P2AHUtxo& utxo : vUtxos) {
            if (nGathered >= assetOut.second)
                break;
            if (utxo.vault != vault || utxo.assetName != assetOut.first || setUsed.count(utxo.outpoint))
                continue;
            addInput(utxo.outpoint, utxo.txout);
            nGathered += utxo.assetAmount;
        }
        if (nGathered < assetOut.second)
            throw JSONRPCError(RPC_WALLET_ERROR,
                strprintf("Not enough of asset %s at the P2AH address (need %s, have %s)",
                    assetOut.first, FormatMoney(assetOut.second), FormatMoney(nGathered)));
    }

    // ---- Outputs ----
    mtx.vout = requested.vOuts;
    mtx.vout.insert(mtx.vout.end(), vTokenOuts.begin(), vTokenOuts.end());
    const CScript vaultChangeScript = GetScriptForDestination(requested.changeDest);
    for (const auto& assetIn : mapAssetsIn) {
        const CAmount nChange = assetIn.second - requested.mapAssetsOut.at(assetIn.first);
        if (nChange > 0) {
            CScript changeScript = vaultChangeScript;
            CAssetTransfer(assetIn.first, nChange).ConstructTransaction(changeScript);
            mtx.vout.push_back(CTxOut(0, changeScript));
        }
    }

    std::string strDepositError;
    for (const CTxOut& out : mtx.vout) {
        // Links of the chain go back to where they were, which can't lock anything that wasn't
        std::string strName;
        CAmount nAmount;
        uint160 hash;
        if (AssetAuthHashFromScript(out.scriptPubKey, hash) && out.scriptPubKey.IsAnyAssetScript() &&
            GetAssetInfoFromScript(out.scriptPubKey, strName, nAmount) && setChained.count(strName) &&
            resolver.mapVaultTokens.count(strName) && resolver.mapVaultTokens.at(strName).vault == hash)
            continue;
        if (!pwallet->CheckAssetAuthDeposit(out.scriptPubKey, strDepositError, options.fAllowUnissued, options.fAllowSelfLock))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strDepositError);
    }

    // ---- Coin: the outputs from the vault, the fee from the vault or the wallet ----
    CAmount nRvnOut = 0;
    for (const CTxOut& out : requested.vOuts)
        nRvnOut += out.nValue;

    std::vector<P2AHUtxo> vVaultCoins;
    for (const P2AHUtxo& utxo : vUtxos) {
        if (utxo.vault == vault && utxo.assetName.empty() && !setUsed.count(utxo.outpoint))
            vVaultCoins.push_back(utxo);
    }
    std::sort(vVaultCoins.begin(), vVaultCoins.end(),
        [](const P2AHUtxo& a, const P2AHUtxo& b) { return a.txout.nValue > b.txout.nValue; });
    std::vector<std::pair<COutPoint, CTxOut> > vWalletCoins;
    {
        std::vector<COutput> vAvailable;
        pwallet->AvailableCoins(vAvailable, true, nullptr);
        for (const COutput& out : vAvailable) {
            const CTxOut& txout = out.tx->tx->vout[out.i];
            if (out.fSpendable && !txout.scriptPubKey.IsAnyAssetScript() && !txout.scriptPubKey.IsAssetAuthScript())
                vWalletCoins.emplace_back(COutPoint(out.tx->GetHash(), out.i), txout);
        }
        std::sort(vWalletCoins.begin(), vWalletCoins.end(),
            [](const std::pair<COutPoint, CTxOut>& a, const std::pair<COutPoint, CTxOut>& b) { return a.second.nValue > b.second.nValue; });
    }

    CPubKey changeKey;
    CScript walletChangeScript;
    auto getWalletChangeScript = [&]() {
        if (walletChangeScript.empty()) {
            if (!reservekey.GetReservedKey(changeKey, true))
                throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Keypool ran out, please call keypoolrefill first");
            walletChangeScript = GetScriptForDestination(changeKey.GetID());
        }
        return walletChangeScript;
    };

    const CFeeRate discardRate = GetDiscardRate(::feeEstimator);
    const CMutableTransaction mtxBase = mtx;
    const std::vector<CTxOut> vPrevoutsBase = result.vPrevouts;
    bool fFeeFromWallet = options.fFeeFromWallet;
    bool fOutsFromWallet = requested.fWalletMayPayOuts && options.fFeeFromWallet;
    size_t nVaultCoins = 0, nWalletCoins = 0;
    CAmount nFee = 0;
    for (int nTry = 0; ; nTry++) {
        if (nTry > 2000)
            throw JSONRPCError(RPC_WALLET_ERROR, "Could not find inputs for this transaction");
        mtx = mtxBase;
        result.vPrevouts = vPrevoutsBase;
        nVaultIn = 0;
        CAmount nWalletIn = 0;
        for (size_t i = 0; i < nVaultCoins; i++) {
            mtx.vin.push_back(CTxIn(vVaultCoins[i].outpoint));
            result.vPrevouts.push_back(vVaultCoins[i].txout);
            nVaultIn += vVaultCoins[i].txout.nValue;
        }
        for (size_t i = 0; i < nWalletCoins; i++) {
            mtx.vin.push_back(CTxIn(vWalletCoins[i].first));
            result.vPrevouts.push_back(vWalletCoins[i].second);
            nWalletIn += vWalletCoins[i].second.nValue;
        }
        const CAmount nVaultNeeded = (fOutsFromWallet ? 0 : nRvnOut) + (fFeeFromWallet ? 0 : nFee);
        const CAmount nWalletNeeded = (fOutsFromWallet ? nRvnOut : 0) + (fFeeFromWallet ? nFee : 0);
        if (nVaultIn < nVaultNeeded) {
            if (nVaultCoins < vVaultCoins.size()) {
                nVaultCoins++;
                continue;
            }
            if (requested.fWalletMayPayOuts) {
                fOutsFromWallet = fFeeFromWallet = true;
                nVaultCoins = 0;
                continue;
            }
            if (nVaultIn < nRvnOut)
                throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds at the P2AH address: need %s, have %s", FormatMoney(nRvnOut), FormatMoney(nVaultIn)));
            // The vault can pay the outputs but not the fee
            fFeeFromWallet = true;
            continue;
        }
        if (nWalletIn < nWalletNeeded) {
            if (nWalletCoins >= vWalletCoins.size())
                throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds in the wallet to cover %s", FormatMoney(nWalletNeeded)));
            nWalletCoins++;
            continue;
        }

        const CAmount nVaultChange = nVaultIn - nVaultNeeded;
        const CAmount nWalletChange = nWalletIn - nWalletNeeded;
        const CTxOut vaultChange(nVaultChange, vaultChangeScript);
        // Too little to be an output: it goes to the fee
        if (nVaultChange > 0 && !IsDust(vaultChange, discardRate))
            mtx.vout.push_back(vaultChange);
        if (nWalletChange > 0) {
            const CTxOut walletChange(nWalletChange, getWalletChangeScript());
            if (!IsDust(walletChange, discardRate))
                mtx.vout.push_back(walletChange);
        }
        mtx.vout.insert(mtx.vout.end(), requested.vLastOuts.begin(), requested.vLastOuts.end());

        // Size with stand-in signatures
        CMutableTransaction mtxSize(mtx);
        size_t nExtra = 0;
        for (size_t i = 0; i < mtxSize.vin.size(); i++) {
            SignatureData sigdata;
            nExtra += EstimateInputSize(pwallet, result.vPrevouts[i], sigdata);
            UpdateTransaction(mtxSize, i, sigdata);
        }
        const CAmount nFeeNeeded = GetMinimumFee(GetVirtualTransactionSize(CTransaction(mtxSize)) + nExtra, CCoinControl(), ::mempool, ::feeEstimator, nullptr);
        if (nFeeNeeded <= nFee)
            break;
        nFee = nFeeNeeded;
    }
    CAmount nIn = 0, nOut = 0;
    for (const CTxOut& out : result.vPrevouts)
        nIn += out.nValue;
    for (const CTxOut& out : mtx.vout)
        nOut += out.nValue;
    result.nFee = nIn - nOut;
    if (result.nFee > maxTxFee)
        throw JSONRPCError(RPC_WALLET_ERROR, strprintf("Fee of %s is above the maximum (-maxtxfee)", FormatMoney(result.nFee)));
    return result;
}

/** Sign everything this wallet can. Returns whether that was every input. */
static bool SignAssetAuthTx(CWallet* pwallet, AssetAuthTx& tx)
{
    bool fComplete = true;
    const CTransaction txConst(tx.mtx);
    for (unsigned int i = 0; i < tx.mtx.vin.size(); i++) {
        SignatureData sigdata;
        if (!ProduceSignature(MutableTransactionSignatureCreator(pwallet, &tx.mtx, i, tx.vPrevouts[i].nValue, SIGHASH_ALL), tx.vPrevouts[i].scriptPubKey, sigdata))
            fComplete = false;
        UpdateTransaction(tx.mtx, i, sigdata);
    }
    return fComplete;
}

static std::string CommitAssetAuthTx(CWallet* pwallet, AssetAuthTx& tx, CReserveKey& reservekey)
{
    CWalletTx wtxNew;
    wtxNew.fTimeReceivedIsTxTime = true;
    wtxNew.BindWallet(pwallet);
    wtxNew.fFromMe = true;
    wtxNew.SetTx(MakeTransactionRef(CTransaction(tx.mtx)));
    CValidationState state;
    if (!pwallet->CommitTransaction(wtxNew, reservekey, g_connman.get(), state)) // abandons it
        throw JSONRPCError(RPC_WALLET_ERROR, strprintf("Transaction was rejected: %s", FormatStateMessage(state)));
    return wtxNew.GetHash().GetHex();
}

/** The vault to spend from and its preimage: given, or known to the wallet */
static CAssetAuthID ParseVault(CWallet* pwallet, const UniValue& address, const UniValue& preimageHex, CAssetAuthPreimage& preimage)
{
    CTxDestination dest = DecodeDestination(address.get_str());
    const CAssetAuthID* vault = boost::get<CAssetAuthID>(&dest);
    if (!vault)
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Not a P2AH address: ") + address.get_str());

    std::string strError;
    if (!preimageHex.isNull() && !preimageHex.get_str().empty()) {
        const std::vector<unsigned char> vchPreimage = ParseHexV(preimageHex, "preimage");
        if (Hash160(vchPreimage) != *vault)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Provided preimage does not hash to the P2AH address");
        if (!AssetAuthPreimageStrictFromRaw(vchPreimage, preimage, strError))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Failed to decode P2AH preimage: %s", strError));
        // The wallet needs it to sign
        if (!pwallet->HaveAssetAuthPreimage(*vault) && !pwallet->AddAssetAuthPreimage(vchPreimage))
            throw JSONRPCError(RPC_WALLET_ERROR, "Failed to persist the P2AH preimage to the wallet");
    } else if (!GetVaultPreimage(pwallet, *vault, preimage)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Preimage not found in wallet. Provide the preimage parameter or use addassetauthaddress first");
    }
    return *vault;
}

/** {"address": amount}, {"address": {"transfer": {"NAME": amount}}} or {"data": "hex"} */
static AssetAuthRequest ParseAssetAuthOutputs(const UniValue& outputs)
{
    AssetAuthRequest requested;
    for (const std::string& strAddress : outputs.get_obj().getKeys()) {
        if (strAddress == "data") {
            // As in createrawtransaction. A vote ballot of the address is such an output (createvoteballot).
            const std::vector<unsigned char> data = ParseHexV(outputs[strAddress].getValStr(), "data");
            requested.vOuts.push_back(CTxOut(0, CScript() << OP_RETURN << data));
            continue;
        }
        const CScript scriptPubKey = GetScriptForDestination(ParseAssetAuthDestination(strAddress));
        const UniValue& value = outputs[strAddress];

        if (value.isNum() || value.isStr()) {
            const CTxOut out(AmountFromValue(value), scriptPubKey);
            if (IsDust(out, ::dustRelayFee))
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("The amount for %s is too small", strAddress));
            requested.vOuts.push_back(out);
        } else if (value.isObject()) {
            if (!value.exists("transfer"))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Output objects must contain a \"transfer\" key");
            const UniValue& transfers = value["transfer"].get_obj();
            for (const std::string& assetName : transfers.getKeys()) {
                const CAmount nAssetAmount = AmountFromValue(transfers[assetName]);
                if (nAssetAmount <= 0)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Asset amount must be positive");
                CScript assetScript = scriptPubKey;
                CAssetTransfer(assetName, nAssetAmount).ConstructTransaction(assetScript);
                requested.vOuts.push_back(CTxOut(0, assetScript));
                requested.mapAssetsOut[assetName] += nAssetAmount;
            }
        } else {
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Output values must be an amount or a transfer object");
        }
    }
    if (requested.vOuts.empty())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "No outputs specified");
    return requested;
}

bool CanWalletSpendAssetAuth(CWallet* pwallet, const CAssetAuthID& address)
{
    CAssetAuthPreimage preimage;
    if (!AreAssetsV2Deployed() || !GetVaultPreimage(pwallet, address, preimage))
        return false;
    AssetAuthResolver resolver(pwallet, CollectVaultUtxos(pwallet), std::map<std::string, COutPoint>());
    return resolver.Vault(address, preimage, 0);
}

/** An output of the address that a transaction can spend and give back: not one of the tokens that open addresses */
static bool IsAssetAuthCarrier(const P2AHUtxo& utxo, const CAssetAuthID& address)
{
    return utxo.vault == address && (utxo.assetName.empty() || !IsAssetAuthName(utxo.assetName));
}

bool HasAssetAuthCarrier(CWallet* pwallet, const CAssetAuthID& address)
{
    for (const P2AHUtxo& utxo : CollectVaultUtxos(pwallet)) {
        if (IsAssetAuthCarrier(utxo, address))
            return true;
    }
    return false;
}

bool CreateAssetAuthDataTx(CWallet* pwallet, const CAssetAuthID& address, const CScript& data, CMutableTransaction& mtx,
                           CAmount& nFee, CReserveKey& reservekey, std::string& strError)
{
    try {
        CAssetAuthPreimage preimage;
        if (!AreAssetsV2Deployed() || !GetVaultPreimage(pwallet, address, preimage)) {
            strError = "The wallet does not know the tokens of " + EncodeDestination(address);
            return false;
        }
        AssetAuthRequest requested;
        requested.vOuts.push_back(CTxOut(0, data));
        requested.changeDest = address;
        AssetAuthOptions options;
        options.fRootSame = true;

        // Coin of the address comes in for the fee. Without coin one asset output goes in and back.
        bool fCoin = false;
        const std::vector<P2AHUtxo> vUtxos = CollectVaultUtxos(pwallet);
        for (const P2AHUtxo& utxo : vUtxos)
            fCoin = fCoin || (IsAssetAuthCarrier(utxo, address) && utxo.assetName.empty());
        if (!fCoin) {
            bool fAsset = false;
            for (const P2AHUtxo& utxo : vUtxos) {
                if (!IsAssetAuthCarrier(utxo, address))
                    continue;
                CScript script = GetScriptForDestination(address);
                CAssetTransfer(utxo.assetName, utxo.assetAmount).ConstructTransaction(script);
                requested.vOuts.push_back(CTxOut(0, script));
                requested.mapAssetsOut[utxo.assetName] = utxo.assetAmount;
                fAsset = true;
                break;
            }
            if (!fAsset) {
                strError = EncodeDestination(address) + " has nothing to spend";
                return false;
            }
        }

        AssetAuthTx tx = BuildAssetAuthTx(pwallet, address, preimage, requested, options, reservekey);
        // The transaction is this address's only if one of its outputs is in it
        bool fSpends = false;
        for (const CTxOut& prevout : tx.vPrevouts) {
            uint160 hash;
            fSpends = fSpends || (AssetAuthHashFromScript(prevout.scriptPubKey, hash) && hash == address);
        }
        if (!fSpends) {
            strError = "The transaction would not spend from " + EncodeDestination(address);
            return false;
        }
        if (!SignAssetAuthTx(pwallet, tx)) {
            strError = "The wallet can't sign for all tokens of " + EncodeDestination(address);
            return false;
        }
        mtx = tx.mtx;
        nFee = tx.nFee;
        return true;
    } catch (const UniValue& objError) {
        strError = find_value(objError, "message").isStr() ? find_value(objError, "message").get_str() : "The transaction could not be made";
        return false;
    }
}

static void EnsureAssetAuthActive()
{
    if (!AreAssetsV2Deployed())
        throw JSONRPCError(RPC_INVALID_REQUEST,
            "P2AH (pay-to-asset-hash) is not active on this network; spends of P2AH outputs are not permitted yet");
}

UniValue spendassetauth(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() < 2 || request.params.size() > 5)
        throw std::runtime_error(
            "spendassetauth \"from_address\" outputs ( \"preimage\" \"change_address\" options )\n"
            + AssetAuthActivationWarning() +
            "\nSpends from a P2AH (pay-to-asset-hash) address with tokens of this wallet.\n"
            "\nThe wallet finds the tokens that authorize the spend. Tokens held by its keys move to new addresses. A token\n"
            "held at another P2AH address of the wallet (chained authorization) returns to that same address. When other\n"
            "people hold the tokens, use createassetauthtx.\n"

            "\nArguments:\n"
            "1. \"from_address\"     (string, required) The P2AH address to spend from\n"
            "2. \"outputs\"          (object, required) The outputs to create\n"
            "    {\n"
            "      \"address\": x.xxx,                      (numeric) RVN amount to send to the address\n"
            "      \"address\": {\"transfer\":{\"NAME\":qty}}   (object) asset amount to send to the address\n"
            "      ,...\n"
            "    }\n"
            "3. \"preimage\"         (string, optional) The hex preimage. Required if not stored in the wallet.\n"
            "                             A supplied preimage is stored in the wallet so future spends can use it\n"
            "4. \"change_address\"   (string, optional) Where the token-controlled address's own RVN and asset change goes. Defaults to the P2AH\n"
            "                             address itself\n"
            "5. options            (object, optional)\n"
            "     {\n"
            + strAssetAuthOptionsHelp +
            "       \"broadcast\": bool          (boolean, default true) Send the transaction, or return its hex\n"
            "     }\n"

            "\nResult:\n"
            "{\n"
            "  \"txid\": \"id\",                      (string) The transaction id\n"
            "  \"hex\": \"hex\",                      (string) Only with broadcast=false\n"
            "  \"owner_assets_moved\": [...],       (array) The tokens used to authorize the spend\n"
            "  \"owner_asset_destinations\": [...], (array) Where each of them was sent\n"
            "  \"fee\": x.xxx                       (numeric) The transaction fee\n"
            "}\n"

            "\nExamples:\n"
            + HelpExampleCli("spendassetauth", "\"p2ah_address\" \"{\\\"destination_address\\\": 5.0}\"")
            + HelpExampleCli("spendassetauth", "\"p2ah_address\" \"{\\\"destination_address\\\": {\\\"transfer\\\": {\\\"SOMEASSET\\\": 100}}}\"")
            + HelpExampleRpc("spendassetauth", "\"p2ah_address\", {\"destination_address\": 5.0}")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureAssetAuthActive();
    EnsureWalletIsUnlocked(pwallet);

    CAssetAuthPreimage preimage;
    const CAssetAuthID vault = ParseVault(pwallet, request.params[0], request.params[2], preimage);
    const AssetAuthOptions options = ParseAssetAuthOptions(request.params[4]);
    AssetAuthRequest requested = ParseAssetAuthOutputs(request.params[1]);
    requested.changeDest = vault;
    if (!request.params[3].isNull() && !request.params[3].get_str().empty())
        requested.changeDest = ParseAssetAuthDestination(request.params[3].get_str());

    CReserveKey reservekey(pwallet);
    AssetAuthTx tx = BuildAssetAuthTx(pwallet, vault, preimage, requested, options, reservekey);
    if (!SignAssetAuthTx(pwallet, tx))
        throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign transaction (missing keys or preimage?)");

    UniValue result(UniValue::VOBJ);
    if (options.fBroadcast) {
        result.push_back(Pair("txid", CommitAssetAuthTx(pwallet, tx, reservekey)));
    } else {
        reservekey.KeepKey();
        result.push_back(Pair("txid", CTransaction(tx.mtx).GetHash().GetHex()));
        result.push_back(Pair("hex", EncodeHexTx(CTransaction(tx.mtx))));
    }
    result.push_back(Pair("owner_assets_moved", tx.tokensMoved));
    result.push_back(Pair("owner_asset_destinations", tx.tokenDestinations));
    result.push_back(Pair("fee", ValueFromAmount(tx.nFee)));
    return result;
}

UniValue createassetauthtx(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
            "createassetauthtx \"from_address\" outputs ( options )\n"
            + AssetAuthActivationWarning() +
            "\nBuilds an unsigned transaction that spends from a P2AH address, for several token holders to sign.\n"
            "\nEach holder checks it (decoderawtransaction, verifyassetauth) and signs it with signrawtransaction, giving the\n"
            "prevtxs of the result and allow_assetauth=true. Signatures are collected one after another or joined with\n"
            "combinerawtransaction, and the result is sent with sendrawtransaction. Everybody signs the same transaction.\n"

            "\nArguments:\n"
            "1. \"from_address\"     (string, required) The P2AH address to spend from. The wallet must watch it\n"
            "2. \"outputs\"          (object, required) The outputs to create, as in spendassetauth\n"
            "3. options            (object, optional)\n"
            "     {\n"
            + strAssetAuthOptionsHelp +
            "       \"roots\": {\"NAME!\":{\"txid\":\"id\",\"vout\":n}}  (object) Outputs of other holders that hold the tokens. They\n"
            "                                  return to the same address unless token_outputs says otherwise\n"
            "       \"preimage\": \"hex\"          (string) The preimage, if the wallet does not know it\n"
            "       \"change_address\": \"address\" (string) Where the token-controlled address's own change goes. Defaults to the P2AH address\n"
            "     }\n"

            "\nResult:\n"
            "{\n"
            "  \"hex\": \"hex\",                (string) The unsigned transaction\n"
            "  \"prevtxs\": [...],            (array) The previous outputs, for signrawtransaction and verifyassetauth\n"
            "  \"preimages\": {\"address\":\"hex\"}  (object) The preimages of the P2AH inputs\n"
            "  \"required_tokens\": [...],    (array) The tokens whose holders must sign\n"
            "  \"fee\": x.xxx                 (numeric) The transaction fee\n"
            "}\n"

            "\nExamples:\n"
            + HelpExampleCli("createassetauthtx", "\"p2ah_address\" \"{\\\"destination_address\\\": 5.0}\" \"{\\\"roots\\\":{\\\"BETA!\\\":{\\\"txid\\\":\\\"id\\\",\\\"vout\\\":1}}}\"")
            + HelpExampleRpc("createassetauthtx", "\"p2ah_address\", {\"destination_address\": 5.0}")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureAssetAuthActive();

    UniValue optionsValue(UniValue::VOBJ);
    UniValue preimageHex, changeAddress;
    if (!request.params[2].isNull()) {
        for (const std::string& key : request.params[2].get_obj().getKeys()) {
            if (key == "preimage")
                preimageHex = request.params[2][key];
            else if (key == "change_address")
                changeAddress = request.params[2][key];
            else
                optionsValue.push_back(Pair(key, request.params[2][key]));
        }
    }
    CAssetAuthPreimage preimage;
    const CAssetAuthID vault = ParseVault(pwallet, request.params[0], preimageHex, preimage);
    const AssetAuthOptions options = ParseAssetAuthOptions(optionsValue);
    AssetAuthRequest requested = ParseAssetAuthOutputs(request.params[1]);
    requested.changeDest = changeAddress.isNull() ? CTxDestination(vault) : ParseAssetAuthDestination(changeAddress.get_str());

    CReserveKey reservekey(pwallet);
    const AssetAuthTx tx = BuildAssetAuthTx(pwallet, vault, preimage, requested, options, reservekey);
    reservekey.KeepKey();

    UniValue prevtxs(UniValue::VARR), preimages(UniValue::VOBJ);
    for (size_t i = 0; i < tx.mtx.vin.size(); i++) {
        const CScript& script = tx.vPrevouts[i].scriptPubKey;
        UniValue prev(UniValue::VOBJ);
        prev.push_back(Pair("txid", tx.mtx.vin[i].prevout.hash.GetHex()));
        prev.push_back(Pair("vout", (int)tx.mtx.vin[i].prevout.n));
        prev.push_back(Pair("scriptPubKey", HexStr(script.begin(), script.end())));
        prev.push_back(Pair("amount", ValueFromAmount(tx.vPrevouts[i].nValue)));
        uint160 hash;
        std::vector<unsigned char> vchPreimage;
        if (AssetAuthHashFromScript(script, hash) && pwallet->GetAssetAuthPreimage(hash, vchPreimage)) {
            prev.push_back(Pair("assetAuthPreimage", HexStr(vchPreimage)));
            const std::string strAddress = EncodeDestination(CAssetAuthID(hash));
            if (!preimages.exists(strAddress))
                preimages.push_back(Pair(strAddress, HexStr(vchPreimage)));
        }
        prevtxs.push_back(prev);
    }
    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("hex", EncodeHexTx(CTransaction(tx.mtx))));
    result.push_back(Pair("prevtxs", prevtxs));
    result.push_back(Pair("preimages", preimages));
    result.push_back(Pair("required_tokens", tx.tokensMoved));
    result.push_back(Pair("fee", ValueFromAmount(tx.nFee)));
    return result;
}

static std::string ArgString(const UniValue& args, const std::string& key)
{
    if (!args.exists(key))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Missing argument %s", key));
    return args[key].get_str();
}

static std::string ArgHash(const UniValue& args, const std::string& key)
{
    if (!args.exists(key) || args[key].get_str().empty())
        return "";
    std::string strError;
    const std::string strData = DecodeAssetData(args[key].get_str());
    if (strData.empty() || !CheckEncoded(strData, strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Invalid IPFS hash or txid %s", strError));
    return strData;
}

static void AddBurn(AssetAuthRequest& requested, AssetType type, int nCount = 1)
{
    const CAmount nAmount = type == AssetType::REISSUE ? GetReissueAssetBurnAmount() : GetBurnAmount(type) * nCount;
    requested.vOuts.push_back(CTxOut(nAmount, GetScriptForDestination(DecodeDestination(GetBurnAddress(type)))));
}

UniValue walletassetauthop(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    if (request.fHelp || request.params.size() < 3 || request.params.size() > 4)
        throw std::runtime_error(
            "walletassetauthop \"from_address\" \"operation\" args ( options )\n"
            + AssetAuthActivationWarning() +
            "\nUses an owner token or qualifier that is held at a P2AH address: the token leaves the address and returns to it\n"
            "in the same transaction. Burn amounts and fees come from the address, or from the wallet with fee_from=wallet\n"
            "(then both do).\n"

            "\nArguments:\n"
            "1. \"from_address\"   (string, required) The P2AH address that holds the token\n"
            "2. \"operation\"      (string, required) and 3. args (object, required):\n"
            "   issue          {\"asset_name\",\"qty\",\"to_address\",\"units\"=0,\"reissuable\"=true,\"ipfs_hash\",\n"
            "                   \"permanent_ipfs_hash\",\"options\"}  a sub-asset\n"
            "   issueunique    {\"root_name\",\"asset_tags\":[...],\"to_address\",\"ipfs_hashes\":[...],\n"
            "                   \"permanent_ipfs_hashes\":[...],\"options\"}\n"
            "   reissue        {\"asset_name\",\"qty\",\"to_address\",\"reissuable\"=true,\"new_units\"=-1,\"new_ipfs\"}\n"
            "                  (of an asset with a version 2 record: the version 2 form, reissuable unchanged if not given)\n"
            "   update         {\"asset_name\",\"operation\",\"to_address\",\"asset_quantity\"=0,\"units\",\"reissuable\"=0 or 1,\"ipfs_hash\",\n"
            "                   \"permanent_ipfs_hash\",\"verifier_string\",\"options\"}  as in createrawtransaction\n"
            "   tag, untag     {\"tag_name\",\"address\"}\n"
            "   freeze, unfreeze        {\"asset_name\",\"address\"}\n"
            "   freezeall, unfreezeall  {\"asset_name\"}\n"
            "   message        {\"channel\",\"ipfs_hash\",\"expire_time\"=0}\n"
            "4. options          (object, optional)\n"
            "     {\n"
            + strAssetAuthOptionsHelp +
            "     }\n"

            "\nResult:\n"
            "\"txid\"           (string) The transaction id\n"

            "\nExamples:\n"
            + HelpExampleCli("walletassetauthop", "\"p2ah_address\" \"reissue\" \"{\\\"asset_name\\\":\\\"ACME\\\",\\\"qty\\\":100,\\\"to_address\\\":\\\"address\\\"}\"")
            + HelpExampleRpc("walletassetauthop", "\"p2ah_address\", \"tag\", {\"tag_name\":\"#KYC\",\"address\":\"address\"}")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureAssetAuthActive();
    EnsureWalletIsUnlocked(pwallet);

    CAssetAuthPreimage preimage;
    const CAssetAuthID vault = ParseVault(pwallet, request.params[0], NullUniValue, preimage);
    const std::string op = request.params[1].get_str();
    const UniValue& args = request.params[2].get_obj();
    const AssetAuthOptions options = ParseAssetAuthOptions(request.params[3]);

    std::set<std::string> setAllowed;
    if (op == "issue") setAllowed = {"asset_name", "qty", "to_address", "units", "reissuable", "ipfs_hash", "permanent_ipfs_hash", "options"};
    else if (op == "issueunique") setAllowed = {"root_name", "asset_tags", "to_address", "ipfs_hashes", "permanent_ipfs_hashes", "options"};
    else if (op == "reissue") setAllowed = {"asset_name", "qty", "to_address", "reissuable", "new_units", "new_ipfs"};
    else if (op == "update") setAllowed = {"asset_name", "operation", "to_address", "asset_quantity", "units", "reissuable", "ipfs_hash", "permanent_ipfs_hash", "verifier_string", "options"};
    else if (op == "tag" || op == "untag") setAllowed = {"tag_name", "address"};
    else if (op == "freeze" || op == "unfreeze") setAllowed = {"asset_name", "address"};
    else if (op == "freezeall" || op == "unfreezeall") setAllowed = {"asset_name"};
    else if (op == "message") setAllowed = {"channel", "ipfs_hash", "expire_time"};
    else throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Unknown operation %s", op));
    for (const std::string& key : args.getKeys()) {
        if (!setAllowed.count(key))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Unknown argument %s", key));
    }

    AssetAuthRequest requested;
    requested.changeDest = vault;
    requested.fWalletMayPayOuts = true;
    std::string token;
    CAmount nTokenAmount = OWNER_ASSET_AMOUNT;
    std::string strMessage;
    int64_t nExpireTime = 0;
    std::string strError;

    // A reissue of an asset whose record is version 2 is an update
    UniValue update(UniValue::VOBJ);
    if (op == "update") {
        for (const std::string& key : args.getKeys())
            if (key != "to_address")
                update.push_back(Pair(key, args[key]));
    } else if (op == "reissue") {
        ArgString(args, "to_address");
        CNewAsset record;
        if (GetCurrentAssetCache() && GetCurrentAssetCache()->GetAssetMetaDataIfExists(ArgString(args, "asset_name"), record) && record.nRecordVersion == 2) {
            update.push_back(Pair("asset_name", args["asset_name"]));
            update.push_back(Pair("operation", "reissue"));
            update.push_back(Pair("asset_quantity", args["qty"]));
            if (args.exists("reissuable"))
                update.push_back(Pair("reissuable", args["reissuable"].get_bool() ? 1 : 0));
            if (args.exists("new_units"))
                update.push_back(Pair("units", args["new_units"]));
            if (args.exists("new_ipfs"))
                update.push_back(Pair("ipfs_hash", args["new_ipfs"]));
        }
    }

    if (!update.empty()) {
        const CTxDestination dest = ParseAssetAuthDestination(ArgString(args, "to_address"));
        if (!pwallet->CheckAssetAuthDeposit(GetScriptForDestination(dest), strError, options.fAllowUnissued, true))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
        // A verifier if there is one, the owner token (which goes back to the vault instead), the update
        std::vector<CTxOut> outs = RawAssetUpdateOutputs(update, EncodeDestination(dest));
        requested.vLastOuts = {outs.back()};
        if (outs.size() == 3)
            requested.vOuts.push_back(outs.front());
        CReissueAsset data;
        std::string strAddress;
        ReissueAssetFromScript(outs.back().scriptPubKey, data, strAddress, true);
        token = AssetUpdateOwnerToken(data.strName);
        requested.vOuts.push_back(CTxOut(AssetUpdateBurnAmount(data.nOperation), GetScriptForDestination(DecodeDestination(GetParams().ReissueAssetBurnAddress()))));
    } else if (op == "issue" || op == "reissue" || op == "issueunique") {
        const CScript toScript = GetScriptForDestination(ParseAssetAuthDestination(ArgString(args, "to_address")));
        if (!pwallet->CheckAssetAuthDeposit(toScript, strError, options.fAllowUnissued, true))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
        if (op == "issue") {
            const std::string name = ArgString(args, "asset_name");
            AssetType type = AssetType::INVALID;
            if (!IsAssetNameValid(name, type, strError) || type != AssetType::SUB)
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s is not a sub-asset name %s", name, strError));
            const std::string strHash = ArgHash(args, "ipfs_hash");
            CNewAsset asset(name, AmountFromValue(args["qty"]), args.exists("units") ? args["units"].get_int() : 0,
                            !args.exists("reissuable") || args["reissuable"].get_bool() ? 1 : 0, strHash.empty() ? 0 : 1, strHash);
            ApplyRawIssueOptions(asset, args["options"], args["permanent_ipfs_hash"], NullUniValue);
            token = GetParentName(name) + OWNER_TAG;
            AddBurn(requested, AssetType::SUB);
            CScript ownerScript = toScript, assetScript = toScript;
            asset.ConstructOwnerTransaction(ownerScript);
            asset.ConstructTransaction(assetScript);
            requested.vLastOuts = {CTxOut(0, ownerScript), CTxOut(0, assetScript)};
        } else if (op == "issueunique") {
            const std::string root = ArgString(args, "root_name");
            token = root + OWNER_TAG;
            const UniValue& tags = args["asset_tags"].get_array();
            for (unsigned int i = 0; i < tags.size(); i++) {
                const std::string name = GetUniqueAssetName(root, tags[i].get_str());
                AssetType type = AssetType::INVALID;
                if (!IsAssetNameValid(name, type, strError) || type != AssetType::UNIQUE)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s is not a unique asset name %s", name, strError));
                std::string strHash;
                if (args.exists("ipfs_hashes") && i < args["ipfs_hashes"].size()) {
                    UniValue one(UniValue::VOBJ);
                    one.push_back(Pair("ipfs_hash", args["ipfs_hashes"][i]));
                    strHash = ArgHash(one, "ipfs_hash");
                }
                CNewAsset asset(name, UNIQUE_ASSET_AMOUNT, UNIQUE_ASSET_UNITS, UNIQUE_ASSETS_REISSUABLE, strHash.empty() ? 0 : 1, strHash);
                const UniValue& permanent = args["permanent_ipfs_hashes"];
                ApplyRawIssueOptions(asset, args["options"], permanent.isArray() ? permanent[i] : NullUniValue, NullUniValue);
                CScript assetScript = toScript;
                asset.ConstructTransaction(assetScript);
                requested.vLastOuts.push_back(CTxOut(0, assetScript));
            }
            if (requested.vLastOuts.empty())
                throw JSONRPCError(RPC_INVALID_PARAMETER, "asset_tags is empty");
            AddBurn(requested, AssetType::UNIQUE, requested.vLastOuts.size());
        } else {
            const std::string name = ArgString(args, "asset_name");
            token = (IsAssetNameAnRestricted(name) ? name.substr(1) : name) + OWNER_TAG;
            CReissueAsset reissue(name, AmountFromValue(args["qty"]), args.exists("new_units") ? args["new_units"].get_int() : -1,
                                  !args.exists("reissuable") || args["reissuable"].get_bool() ? 1 : 0, ArgHash(args, "new_ipfs"));
            if (!ContextualCheckReissueAsset(GetCurrentAssetCache(), reissue, strError))
                throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
            AddBurn(requested, AssetType::REISSUE);
            CScript assetScript = toScript;
            reissue.ConstructTransaction(assetScript);
            requested.vLastOuts = {CTxOut(0, assetScript)};
        }
    } else if (op == "message") {
        token = ArgString(args, "channel");
        if (!IsAssetNameAnOwner(token) && !IsAssetNameAnMsgChannel(token))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "channel must be an owner token or a message channel");
        strMessage = ArgHash(args, "ipfs_hash");
        if (strMessage.empty())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Missing argument ipfs_hash");
        nExpireTime = args.exists("expire_time") ? args["expire_time"].get_int64() : 0;
    } else {
        // Tags and freezes
        const bool fTag = op == "tag" || op == "untag";
        const bool fSet = op == "tag" || op == "freeze" || op == "freezeall";
        const std::string name = ArgString(args, fTag ? "tag_name" : "asset_name");
        if (fTag ? !IsAssetNameAQualifier(name) : !IsAssetNameAnRestricted(name))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s is not a %s", name, fTag ? "qualifier" : "restricted asset"));
        token = fTag ? name : name.substr(1) + OWNER_TAG;
        CNullAssetTxData data(name, fSet ? 1 : 0);
        CScript script;
        if (op == "freezeall" || op == "unfreezeall") {
            if (!VerifyGlobalRestrictedChange(*passets, data, strError))
                throw JSONRPCError(RPC_INVALID_REQUEST, strError);
            data.ConstructGlobalRestrictionTransaction(script);
        } else {
            const std::string strAddress = ArgString(args, "address");
            const CTxDestination dest = ParseAssetAuthDestination(strAddress);
            if (!(fTag ? VerifyQualifierChange(*passets, data, strAddress, strError) : VerifyRestrictedAddressChange(*passets, data, strAddress, strError)))
                throw JSONRPCError(RPC_INVALID_REQUEST, strError);
            script = GetScriptForNullAssetDataDestination(dest, true);
            data.ConstructTransaction(script);
            if (boost::get<CAssetAuthID>(&dest))
                LogPrintf("%s: %s %s: this names the token-controlled address, not the people who hold its tokens; control of it can change without a new check\n", __func__, op, strAddress);
        }
        requested.vOuts.push_back(CTxOut(0, script));
        if (op == "tag")
            AddBurn(requested, AssetType::NULL_ADD_QUALIFIER);
    }

    // The token returns to the vault
    for (const P2AHUtxo& utxo : CollectVaultUtxos(pwallet)) {
        if (utxo.vault == vault && utxo.assetName == token) {
            nTokenAmount = utxo.assetAmount; // all of one output, for qualifiers
            break;
        }
    }
    if (strMessage.size() && IsAssetNameAnOwner(token) && std::find(preimage.vOwnerAssetNames.begin(), preimage.vOwnerAssetNames.end(), token) != preimage.vOwnerAssetNames.end())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "The token is a key of this address, so it can't be held there");
    CScript tokenScript = GetScriptForDestination(vault);
    CAssetTransfer(token, nTokenAmount, strMessage, nExpireTime).ConstructTransaction(tokenScript);
    requested.vOuts.push_back(CTxOut(0, tokenScript));
    requested.mapAssetsOut[token] = nTokenAmount;

    CReserveKey reservekey(pwallet);
    AssetAuthOptions buildOptions = options;
    buildOptions.fAllowSelfLock = true; // it goes back to where it was
    AssetAuthTx tx = BuildAssetAuthTx(pwallet, vault, preimage, requested, buildOptions, reservekey);
    if (!SignAssetAuthTx(pwallet, tx))
        throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign transaction (missing keys or preimage?)");
    return CommitAssetAuthTx(pwallet, tx, reservekey);
}

#endif // ENABLE_WALLET

static const CRPCCommand commands[] =
{ //  category      name                       actor (function)           argNames
  //  ------------- -------------------------  -------------------------  ----------
    { "assetauth",  "createassetauthaddress",  &createassetauthaddress,   {"nrequired", "owner_assets"} },
    { "assetauth",  "getassetauthaddress",     &getassetauthaddress,      {"asset_name"} },
    { "assetauth",  "getassetauthinfo",        &getassetauthinfo,         {"address_or_hex"} },
    { "assetauth",  "verifyassetauth",         &verifyassetauth,          {"hexstring", "prevtxs"} },
#ifdef ENABLE_WALLET
    { "assetauth",  "addassetauthaddress",     &addassetauthaddress,      {"nrequired", "owner_assets", "account"} },
    { "assetauth",  "listassetauthaddresses",  &listassetauthaddresses,   {} },
    { "assetauth",  "listassetauthutxos",      &listassetauthutxos,       {"address"} },
    { "assetauth",  "spendassetauth",          &spendassetauth,           {"from_address", "outputs", "preimage", "change_address", "options"} },
    { "assetauth",  "createassetauthtx",       &createassetauthtx,        {"from_address", "outputs", "options"} },
    { "assetauth",  "walletassetauthop",       &walletassetauthop,        {"from_address", "operation", "args", "options"} },
#endif
};

void RegisterAssetAuthRPCCommands(CRPCTable &t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
