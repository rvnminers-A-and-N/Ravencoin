// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Names, phase 1 (no fork): resolvename, getnamerecord, encodenamerecord, decodenamerecord, and with a wallet
// listnames, registername, setnamerecord. docs/proposals/names.md has the rules.

#include <assets/assets.h>
#include <assets/names.h>
#include <base58.h>
#include <core_io.h>
#include <rpc/safemode.h>
#include <rpc/server.h>
#include <utilstrencodings.h>
#include <validation.h>

#ifdef ENABLE_WALLET
#include <wallet/coincontrol.h>
#include <wallet/rpcwallet.h>
#include <wallet/wallet.h>
#endif

#include <univalue.h>

// rpc/assets.cpp
std::string AssetActivationWarning();

static UniValue RecordToJSON(const names::NameRecord& record)
{
    UniValue obj(UniValue::VOBJ);
    if (record.fHasAddress) obj.push_back(Pair("address", record.address));
    if (!record.xaddr.empty()) {
        UniValue x(UniValue::VOBJ);
        for (const auto& p : record.xaddr) x.push_back(Pair(p.first, p.second));
        obj.push_back(Pair("xaddr", x));
    }
    if (!record.hash.empty()) {
        obj.push_back(Pair(record.fHashIsTxid ? "txid" : "ipfs_hash", record.hash));
    }
    if (!record.unknownTypes.empty()) {
        UniValue u(UniValue::VARR);
        for (int t : record.unknownTypes) u.push_back(t);
        obj.push_back(Pair("unknown_entry_types", u));
    }
    return obj;
}

static names::NameRecord RecordFromJSON(const UniValue& v)
{
    if (!v.isObject()) throw JSONRPCError(RPC_INVALID_PARAMETER, "record must be an object");
    names::NameRecord record;
    for (const std::string& key : v.getKeys()) {
        if (key != "address" && key != "xaddr" && key != "ipfs_hash" && key != "txid")
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Unknown record key: " + key);
    }
    const UniValue& addr = find_value(v, "address");
    if (!addr.isNull()) {
        if (!IsValidDestinationString(addr.get_str()))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address in record: " + addr.get_str());
        record.fHasAddress = true;
        record.address = addr.get_str();
    }
    const UniValue& x = find_value(v, "xaddr");
    if (!x.isNull()) {
        if (!x.isObject()) throw JSONRPCError(RPC_INVALID_PARAMETER, "xaddr must be an object {\"CHAIN\": \"address\"}");
        for (const std::string& chain : x.getKeys()) record.xaddr[chain] = x[chain].get_str();
    }
    const UniValue& ipfs = find_value(v, "ipfs_hash");
    const UniValue& txid = find_value(v, "txid");
    if (!ipfs.isNull() && !txid.isNull()) throw JSONRPCError(RPC_INVALID_PARAMETER, "Give ipfs_hash or txid, not both");
    if (!ipfs.isNull()) record.hash = ipfs.get_str();
    if (!txid.isNull()) {
        if (!IsHex(txid.get_str()) || txid.get_str().size() != 64) throw JSONRPCError(RPC_INVALID_PARAMETER, "txid must be 64 hex characters");
        record.hash = txid.get_str();
        record.fHashIsTxid = true;
    }
    return record;
}

static UniValue ResolutionToJSON(const names::NameResolution& res, bool fWallet)
{
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("name", res.name));
    obj.push_back(Pair("owner_token", res.ownerToken));
    obj.push_back(Pair("address", res.address));
    obj.push_back(Pair("source", res.source));
    obj.push_back(Pair("holder", res.holder));
    if (fWallet) obj.push_back(Pair("holder_is_mine", res.fMine));
    if (res.nOwnerHeight >= 0) {
        obj.push_back(Pair("owner_outpoint", res.ownerOutpoint.hash.GetHex() + ":" + std::to_string(res.ownerOutpoint.n)));
        obj.push_back(Pair("owner_height", res.nOwnerHeight));
        obj.push_back(Pair("confirmations", res.nConfirmations));
        obj.push_back(Pair("pending_move", res.fMempoolMove));
    }
    obj.push_back(Pair("record_status", names::RecordStatusString(res.recordStatus)));
    if (!res.recordDetail.empty()) obj.push_back(Pair("record_detail", res.recordDetail));
    if (res.recordStatus == names::RecordStatus::VALID)
        obj.push_back(Pair("record", RecordToJSON(res.record)));
    obj.push_back(Pair("reissuable", res.fReissuable));
    if (res.fHasIpfs) obj.push_back(Pair("ipfs_hash", res.ipfsHash));
    UniValue conf(UniValue::VARR);
    for (const auto& c : res.confusables) conf.push_back(c);
    obj.push_back(Pair("confusable_with", conf));
    if (res.fConfusablesTruncated) obj.push_back(Pair("confusables_truncated", true));
    UniValue warn(UniValue::VARR);
    for (const auto& w : res.warnings) warn.push_back(w);
    obj.push_back(Pair("warnings", warn));
    return obj;
}

static CWallet* OptionalWallet(const JSONRPCRequest& request)
{
#ifdef ENABLE_WALLET
    return GetWalletForJSONRPCRequest(request);
#else
    return nullptr;
#endif
}

static const std::string RESOLUTION_HELP =
    "{\n"
    "  \"name\": \"NAME\",            (string) the canonical name\n"
    "  \"owner_token\": \"NAME!\",     (string)\n"
    "  \"address\": \"address\",       (string) where the name points: the record's address if a record counts, else the holder\n"
    "  \"source\": \"owner|record\",   (string)\n"
    "  \"holder\": \"address\",        (string) the address holding the owner token\n"
    "  \"holder_is_mine\": b,         (boolean, with a wallet) the calling wallet holds the owner token\n"
    "  \"owner_outpoint\": \"txid:n\", (string, if known) the owner-token output\n"
    "  \"owner_height\": n,           (numeric, if known) block of that output\n"
    "  \"confirmations\": n,          (numeric, if known)\n"
    "  \"pending_move\": b,           (boolean, if known) an unconfirmed transaction spends the owner token\n"
    "  \"record_status\": \"...\",     (string) none, valid, ignored_not_set_by_holder, ignored_ambiguous, ignored_bad_format,\n"
    "                                 unverifiable, unknown_needs_addressindex\n"
    "  \"record_detail\": \"...\",     (string, optional) why\n"
    "  \"record\": {...},             (object, if valid) address, xaddr {CHAIN: address}, ipfs_hash or txid\n"
    "  \"reissuable\": b,             (boolean) of the name asset\n"
    "  \"ipfs_hash\": \"...\",         (string, optional) the asset's own hash field (not a record)\n"
    "  \"confusable_with\": [...],    (array) registered names that look alike (0/O, 1/I/L, 5/S, 2/Z, 8/B, 6/G, RN/M, VV/W)\n"
    "  \"warnings\": [...]            (array) text a wallet should show before sending\n"
    "}\n";

UniValue resolvename(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "resolvename \"name\"\n"
            "\nResolves a name (" + std::string("LABEL") + names::NameSuffix() + " or LABEL" + names::NameSuffix() + "/PART, any case) to an address.\n"
            "A name is an ordinary asset; it points to the address holding its owner token, or to the address in a record\n"
            "that the holder set by sending the owner token to the same address (setnamerecord). No fork is needed.\n"
            "Names the calling wallet holds resolve without indexes; other names need -assetindex, and their records -addressindex.\n"
            "\nArguments:\n"
            "1. \"name\"     (string, required) the name\n"
            "\nResult:\n" + RESOLUTION_HELP +
            "\nExamples:\n"
            + HelpExampleCli("resolvename", "\"alice" + names::NameSuffix() + "\"")
            + HelpExampleRpc("resolvename", "\"ALICE" + names::NameSuffix() + "\"")
        );

    CWallet* pwallet = OptionalWallet(request);
    names::NameResolution res;
    int nCode = 0;
    std::string strError;
    if (!names::ResolveName(request.params[0].get_str(), pwallet, res, nCode, strError))
        throw JSONRPCError(nCode, strError);
    return ResolutionToJSON(res, pwallet != nullptr);
}

UniValue getnamerecord(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getnamerecord \"name\"\n"
            "\nShows the record of a name: the entries carried by the transaction that made the current owner-token output,\n"
            "and whether they count (only if the holder sent the owner token to the same address in that transaction).\n"
            "The node never fetches IPFS: an ipfs_hash entry points to a longer record for wallets that want it.\n"
            "\nArguments:\n"
            "1. \"name\"     (string, required) the name\n"
            "\nResult:\n"
            "{\n"
            "  \"name\": \"NAME\",\n"
            "  \"record_status\": \"...\",  (string) as in resolvename\n"
            "  \"record_detail\": \"...\",  (string, optional)\n"
            "  \"record_txid\": \"txid\",   (string, if known) the transaction that carries it\n"
            "  \"record\": {               (object, if valid)\n"
            "    \"address\": \"...\",      (string, optional) an address of this chain\n"
            "    \"xaddr\": {\"CHAIN\": \"address\", ...},  (object, optional) addresses on other chains, e.g. BTC, SIS\n"
            "    \"ipfs_hash\" or \"txid\": \"...\"   (string, optional) a longer record\n"
            "  },\n"
            "  \"holder\": \"address\"      (string)\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("getnamerecord", "\"ALICE" + names::NameSuffix() + "\"")
            + HelpExampleRpc("getnamerecord", "\"ALICE" + names::NameSuffix() + "\"")
        );

    CWallet* pwallet = OptionalWallet(request);
    names::NameResolution res;
    int nCode = 0;
    std::string strError;
    if (!names::ResolveName(request.params[0].get_str(), pwallet, res, nCode, strError))
        throw JSONRPCError(nCode, strError);
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("name", res.name));
    obj.push_back(Pair("record_status", names::RecordStatusString(res.recordStatus)));
    if (!res.recordDetail.empty()) obj.push_back(Pair("record_detail", res.recordDetail));
    if (res.nOwnerHeight >= 0) obj.push_back(Pair("record_txid", res.ownerOutpoint.hash.GetHex()));
    if (res.recordStatus == names::RecordStatus::VALID) obj.push_back(Pair("record", RecordToJSON(res.record)));
    obj.push_back(Pair("holder", res.holder));
    return obj;
}

UniValue encodenamerecord(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "encodenamerecord {record}\n"
            "\nReturns the output script (OP_RETURN) of a name record, for transactions built by hand or as PSBT.\n"
            "The record counts only in a transaction that sends the name's owner token to the address it came from.\n"
            "\nArguments:\n"
            "1. record   (object, required) {\"address\": \"...\", \"xaddr\": {\"BTC\": \"...\"}, \"ipfs_hash\": \"Qm...\" or \"txid\": \"...\"}; all keys optional\n"
            "\nResult:\n"
            "{ \"script\": \"hex\", \"bytes\": n }\n"
            "\nExamples:\n"
            + HelpExampleCli("encodenamerecord", "'{\"xaddr\": {\"BTC\": \"bc1qexample\"}}'")
        );
    names::NameRecord record = RecordFromJSON(request.params[0]);
    CScript script;
    std::string strError;
    if (!names::RecordScript(record, script, strError)) throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
    std::vector<unsigned char> data;
    names::IsRecordScript(script, data);
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("script", HexStr(script.begin(), script.end())));
    obj.push_back(Pair("bytes", (int)data.size()));
    return obj;
}

UniValue decodenamerecord(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "decodenamerecord \"hex\"\n"
            "\nDecodes a name record from an output script (OP_RETURN ...) or from the record bytes.\n"
            "\nArguments:\n"
            "1. \"hex\"   (string, required)\n"
            "\nResult:\n"
            "{ \"address\": ..., \"xaddr\": {...}, \"ipfs_hash\" or \"txid\": ... }\n"
            "\nExamples:\n"
            + HelpExampleCli("decodenamerecord", "\"6a..\"")
        );
    std::string hex = request.params[0].get_str();
    if (!IsHex(hex)) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "Not hex");
    std::vector<unsigned char> bytes = ParseHex(hex);
    std::vector<unsigned char> data;
    CScript script(bytes.begin(), bytes.end());
    if (!names::IsRecordScript(script, data)) data = bytes;
    names::NameRecord record;
    std::string strError;
    if (!names::DecodeRecord(data, record, strError)) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "Not a name record: " + strError);
    return RecordToJSON(record);
}

#ifdef ENABLE_WALLET

UniValue listnames(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) return NullUniValue;

    if (request.fHelp || request.params.size() > 0)
        throw std::runtime_error(
            "listnames\n"
            "\nLists the names whose owner token this wallet holds (confirmed), with where each points.\n"
            "\nResult:\n"
            "[ { resolvename's object }, ... ]\n"
            "\nExamples:\n"
            + HelpExampleCli("listnames", "")
            + HelpExampleRpc("listnames", "")
        );

    std::set<std::string> owned;
    {
        LOCK2(cs_main, pwallet->cs_wallet);
        std::map<std::string, std::vector<COutput> > mapAssetCoins;
        pwallet->AvailableAssets(mapAssetCoins, false, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 1);
        for (const auto& p : mapAssetCoins)
            if (!p.second.empty() && names::IsNameOwnerToken(p.first)) owned.insert(p.first.substr(0, p.first.size() - 1));
    }
    UniValue result(UniValue::VARR);
    for (const auto& name : owned) {
        names::NameResolution res;
        int nCode = 0;
        std::string strError;
        if (names::ResolveName(name, pwallet, res, nCode, strError)) {
            result.push_back(ResolutionToJSON(res, true));
        } else {
            UniValue obj(UniValue::VOBJ);
            obj.push_back(Pair("name", name));
            obj.push_back(Pair("error", strError));
            result.push_back(obj);
        }
    }
    return result;
}

UniValue registername(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) return NullUniValue;

    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 1 || request.params.size() > 3)
        throw std::runtime_error(
            "registername \"name\" ( \"to_address\" \"change_address\" )\n"
            + AssetActivationWarning() +
            "\nRegisters a name: issues the asset NAME (1 unit, 0 decimals, not reissuable) and its owner token NAME!.\n"
            "LABEL" + names::NameSuffix() + " costs the burn of a root asset, LABEL" + names::NameSuffix() + "/PART the burn of a sub-asset\n"
            "(and needs the owner token of the parent). The owner token decides where the name points; keep it safe.\n"
            "\nArguments:\n"
            "1. \"name\"            (string, required) LABEL" + names::NameSuffix() + " or LABEL" + names::NameSuffix() + "/PART\n"
            "2. \"to_address\"      (string, optional) where the name and its owner token go; default a new address\n"
            "3. \"change_address\"  (string, optional) coin change; for a sub-name also where the parent's owner token goes\n"
            "                       (default: the address that holds it now). Registering a sub-name moves the parent's owner\n"
            "                       token, which clears the parent's record: set it again with setnamerecord.\n"
            "\nResult:\n"
            "\"txid\"                (string)\n"
            "\nExamples:\n"
            + HelpExampleCli("registername", "\"ALICE" + names::NameSuffix() + "\"")
            + HelpExampleRpc("registername", "\"ALICE" + names::NameSuffix() + "/PAY\"")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);

    std::string canonical, strError;
    if (!names::ParseName(request.params[0].get_str(), canonical, strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
    if (passets && passets->CheckIfAssetExists(canonical))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Name already registered: " + canonical);

    std::string address;
    if (request.params.size() > 1 && !request.params[1].get_str().empty()) {
        address = request.params[1].get_str();
        if (!IsValidDestinationString(address))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address: " + address);
    } else {
        if (!pwallet->IsLocked()) pwallet->TopUpKeyPool();
        CPubKey newKey;
        if (!pwallet->GetKeyFromPool(newKey))
            throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
        pwallet->SetAddressBook(newKey.GetID(), "", "receive");
        address = EncodeDestination(newKey.GetID());
    }
    CCoinControl ctrl;
    if (request.params.size() > 2 && !request.params[2].get_str().empty()) {
        CTxDestination change = DecodeDestination(request.params[2].get_str());
        if (!IsValidDestination(change))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid change address: " + request.params[2].get_str());
        ctrl.destChange = change;
    } else if (canonical.find('/') != std::string::npos) {
        // A sub-name spends the parent's owner token, which comes back as change: keep it at the address that holds it, so
        // the parent keeps pointing there (its record is cleared by the move all the same; set it again afterwards)
        const std::string parentToken = names::OwnerTokenOf(canonical.substr(0, canonical.find('/')));
        std::map<std::string, std::vector<COutput> > mapAssetCoins;
        pwallet->AvailableAssets(mapAssetCoins, true, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 0);
        auto it = mapAssetCoins.find(parentToken);
        CTxDestination holder;
        if (it != mapAssetCoins.end() && !it->second.empty() &&
            ExtractDestination(it->second.front().tx->tx->vout[it->second.front().i].scriptPubKey, holder, true) && IsValidDestination(holder))
            ctrl.destChange = holder;
    }

    CNewAsset asset(canonical, COIN, 0, 0, 0, "");
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;
    if (!CreateAssetTransaction(pwallet, ctrl, asset, address, error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);
    return txid;
}

UniValue setnamerecord(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) return NullUniValue;

    if (request.fHelp || !AreAssetsDeployed() || request.params.size() != 2)
        throw std::runtime_error(
            "setnamerecord \"name\" {record}\n"
            + AssetActivationWarning() +
            "\nSets the record of a name this wallet holds: sends the owner token to the address that holds it, with the\n"
            "record in an OP_RETURN output of the same transaction. Only a fee is paid (no burn, no reissue). An empty object\n"
            "clears the record. The record stops counting as soon as the owner token moves to another address (a sale).\n"
            "\nArguments:\n"
            "1. \"name\"    (string, required)\n"
            "2. record    (object, required) {\"address\": \"...\", \"xaddr\": {\"CHAIN\": \"address\"}, \"ipfs_hash\": \"Qm...\" or \"txid\": \"...\"}\n"
            "             at most 80 bytes in all (encodenamerecord shows the size); longer records go to IPFS\n"
            "\nResult:\n"
            "\"txid\"     (string)\n"
            "\nExamples:\n"
            + HelpExampleCli("setnamerecord", "\"ALICE" + names::NameSuffix() + "\" '{\"xaddr\": {\"BTC\": \"bc1qexample\"}}'")
            + HelpExampleRpc("setnamerecord", "\"ALICE" + names::NameSuffix() + "\", {}")
        );

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);

    std::string canonical, strError;
    if (!names::ParseName(request.params[0].get_str(), canonical, strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
    names::NameRecord record = RecordFromJSON(request.params[1]);
    CScript recordScript;
    if (!names::RecordScript(record, recordScript, strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);

    const std::string ownerToken = names::OwnerTokenOf(canonical);
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins, true, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 0);
    auto it = mapAssetCoins.find(ownerToken);
    if (it == mapAssetCoins.end() || it->second.empty())
        throw JSONRPCError(RPC_WALLET_ERROR, "This wallet doesn't hold " + ownerToken);
    const COutput& o = it->second.front();
    CTxDestination holder;
    if (!ExtractDestination(o.tx->tx->vout[o.i].scriptPubKey, holder, true) || !IsValidDestination(holder))
        throw JSONRPCError(RPC_WALLET_ERROR, "Can't read the address holding " + ownerToken);

    CScript ownerScript = GetScriptForDestination(holder);
    CAssetTransfer transfer(ownerToken, OWNER_ASSET_AMOUNT);
    transfer.ConstructTransaction(ownerScript);
    std::vector<CRecipient> vecSend;
    vecSend.push_back({ownerScript, 0, false});
    vecSend.push_back({recordScript, 0, false});

    CCoinControl ctrl;
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nFee;
    int nChangePos = -1;
    std::string strFail;
    if (!pwallet->CreateTransactionWithTransferAsset(vecSend, transaction, reservekey, nFee, nChangePos, strFail, ctrl))
        throw JSONRPCError(RPC_WALLET_ERROR, strFail);
    std::pair<int, std::string> error;
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);
    return txid;
}

#endif

static const CRPCCommand commands[] =
{ //  category    name                  actor (function)       argNames
  //  ----------- --------------------  ---------------------  ----------
    { "names",    "resolvename",        &resolvename,          {"name"} },
    { "names",    "getnamerecord",      &getnamerecord,        {"name"} },
    { "names",    "encodenamerecord",   &encodenamerecord,     {"record"} },
    { "names",    "decodenamerecord",   &decodenamerecord,     {"hex"} },
#ifdef ENABLE_WALLET
    { "names",    "listnames",          &listnames,            {} },
    { "names",    "registername",       &registername,         {"name", "to_address", "change_address"} },
    { "names",    "setnamerecord",      &setnamerecord,        {"name", "record"} },
#endif
};

void RegisterNameRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
