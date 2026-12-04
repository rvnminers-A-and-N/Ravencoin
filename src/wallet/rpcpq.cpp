// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// pq_v2 wallet RPCs (docs/proposals/pq-outputs.md section 8). The same names,
// arguments and results on Ravencoin and Evrmore.

#include "wallet/rpcpq.h"

#include "assets/assets.h"
#include "base58.h"
#include "chainparams.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "net.h"
#include "rpc/server.h"
#include "script/pq.h"
#include "utilmoneystr.h"
#include "validation.h"
#include "wallet/coincontrol.h"
#include "wallet/pqderivation.h"
#include "wallet/rpcwallet.h"
#include "wallet/wallet.h"

#include <univalue.h>


static void EnsurePQActive()
{
    if (!IsPQV2Active(chainActive.Tip(), GetParams().GetConsensus()))
        throw JSONRPCError(RPC_MISC_ERROR, "Post-quantum outputs (pq_v2) are not active on this chain yet; until then an output to one could be spent by anyone");
}

std::string GetNewPQAddress(CWallet* pwallet, bool fWrapped, const std::string& strAccount)
{
    AssertLockHeld(pwallet->cs_wallet);
    EnsurePQActive();
    uint256 program;
    std::string error;
    if (!pwallet->GetNewPQProgram(program, error))
        throw JSONRPCError(RPC_WALLET_ERROR, error);
    CTxDestination dest;
    if (fWrapped)
        dest = CScriptID(CWallet::PQRedeemScript(program));
    else
        dest = WitnessV2PQDestination(program);
    pwallet->SetAddressBook(dest, strAccount, "receive");
    return EncodeDestination(dest);
}

/** The program of a PQ address, native (bech32m) or P2SH-wrapped; false if the address is neither */
static bool ProgramFromDestination(CWallet* pwallet, const CTxDestination& dest, uint256& program, bool& fWrapped)
{
    if (const WitnessV2PQDestination* pq = boost::get<WitnessV2PQDestination>(&dest)) {
        program = pq->witnessProgram;
        fWrapped = false;
        return true;
    }
    if (const CScriptID* sid = boost::get<CScriptID>(&dest)) {
        CScript redeem;
        int version;
        std::vector<unsigned char> prog;
        if (pwallet->GetCScript(*sid, redeem) && redeem.IsWitnessProgram(version, prog) &&
            version == pq::WITNESS_VERSION && prog.size() == pq::PROGRAM_SIZE) {
            memcpy(program.begin(), prog.data(), 32);
            fWrapped = true;
            return true;
        }
    }
    return false;
}

UniValue getpqaddressinfo(const JSONRPCRequest& request)
{
    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getpqaddressinfo \"address\"\n"
            "\nDescribes a post-quantum (pq_v2) address: a native witness version 2 address, or its P2SH-wrapped\n"
            "form (used for assets). Only hashes are shown; the keys are derived from the HD seed when signing.\n"
            "\nArguments:\n"
            "1. \"address\"          (string, required) The address\n"
            "\nResult:\n"
            "{\n"
            "  \"address\" : \"address\",       (string) the address given\n"
            "  \"program\" : \"hex\",           (string) the 32-byte witness program, the root of the leaf tree\n"
            "  \"native_address\" : \"addr\",   (string) the native (bech32m) address of the program\n"
            "  \"p2sh_address\" : \"addr\",     (string) the P2SH-wrapped address of the program\n"
            "  \"wrapped\" : true|false,      (boolean) whether the address given is the P2SH-wrapped form\n"
            "  \"ismine\" : true|false,       (boolean) whether this wallet holds the keys\n"
            "  \"index\" : n,                 (numeric, if mine) derivation index\n"
            "  \"leaves\" : [                 (array, if mine) the two leaves\n"
            "    { \"scheme\" : \"mldsa44\", \"leaf\" : \"hex\", \"keypath\" : \"m/25'/..\" },\n"
            "    { \"scheme\" : \"slhdsa_sha2_128s\", \"leaf\" : \"hex\", \"keypath\" : \"m/25'/..\" }\n"
            "  ],\n"
            "  \"used\" : true|false          (boolean, if mine) handed out or seen on chain\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("getpqaddressinfo", "\"address\"")
            + HelpExampleRpc("getpqaddressinfo", "\"address\"")
        );

    LOCK2(cs_main, pwallet->cs_wallet);
    const std::string strAddress = request.params[0].get_str();
    CTxDestination dest = DecodeDestination(strAddress);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address");
    uint256 program;
    bool fWrapped = false;
    if (!ProgramFromDestination(pwallet, dest, program, fWrapped))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Not a post-quantum address (or a P2SH address whose script this wallet does not know)");

    UniValue ret(UniValue::VOBJ);
    ret.push_back(Pair("address", strAddress));
    ret.push_back(Pair("program", HexStr(program.begin(), program.end())));
    ret.push_back(Pair("native_address", EncodeDestination(WitnessV2PQDestination(program))));
    ret.push_back(Pair("p2sh_address", EncodeDestination(CScriptID(CWallet::PQRedeemScript(program)))));
    ret.push_back(Pair("wrapped", fWrapped));
    auto it = pwallet->mapPQKeys.find(program);
    ret.push_back(Pair("ismine", it != pwallet->mapPQKeys.end()));
    if (it != pwallet->mapPQKeys.end()) {
        const CPQKeyMetadata& meta = it->second;
        const uint32_t coinType = GetParams().ExtCoinType();
        ret.push_back(Pair("index", (int64_t)meta.nIndex));
        UniValue leaves(UniValue::VARR);
        UniValue ml(UniValue::VOBJ);
        ml.push_back(Pair("scheme", pq::SchemeName(pq::SCHEME_MLDSA44)));
        ml.push_back(Pair("leaf", HexStr(meta.leafMLDSA.begin(), meta.leafMLDSA.end())));
        ml.push_back(Pair("keypath", pqderivation::GetKeypath(coinType, meta.nIndex)));
        leaves.push_back(ml);
        UniValue slh(UniValue::VOBJ);
        slh.push_back(Pair("scheme", pq::SchemeName(pq::SCHEME_SLHDSA_SHA2_128S)));
        slh.push_back(Pair("leaf", HexStr(meta.leafSLHDSA.begin(), meta.leafSLHDSA.end())));
        slh.push_back(Pair("keypath", pqderivation::GetSlhKeypath(coinType, meta.nIndex)));
        leaves.push_back(slh);
        ret.push_back(Pair("leaves", leaves));
        ret.push_back(Pair("used", meta.fUsed));
    }
    return ret;
}

UniValue recoverpqkeys(const JSONRPCRequest& request)
{
    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    if (request.fHelp || request.params.size() > 1)
        throw std::runtime_error(
            "recoverpqkeys ( count )\n"
            "\nDerives post-quantum keys from the HD seed beyond the ones the wallet has, so that a wallet restored\n"
            "from its seed or mnemonic finds its post-quantum outputs. Run rescanblockchain afterwards.\n"
            "The wallet keeps " + std::to_string(PQ_LOOKAHEAD) + " unused keys ahead on its own; this is for gaps larger than that.\n"
            "\nArguments:\n"
            "1. count            (numeric, optional, default=" + std::to_string(PQ_LOOKAHEAD) + ") how many keys to add, at most 1000\n"
            "\nResult:\n"
            "{\n"
            "  \"derived\" : n,       (numeric) keys added now\n"
            "  \"total\" : n          (numeric) post-quantum keys the wallet has\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("recoverpqkeys", "100")
            + HelpExampleRpc("recoverpqkeys", "100")
        );

    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    int64_t nCount = request.params[0].isNull() ? PQ_LOOKAHEAD : request.params[0].get_int64();
    if (nCount < 1 || nCount > 1000)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "count must be from 1 to 1000");
    std::string error;
    int nAdded = pwallet->DerivePQKeys(pwallet->PQKeysDerived() + (uint32_t)nCount, error);
    if (nAdded < 0)
        throw JSONRPCError(RPC_WALLET_ERROR, error);
    UniValue ret(UniValue::VOBJ);
    ret.push_back(Pair("derived", nAdded));
    ret.push_back(Pair("total", (int64_t)pwallet->PQKeysDerived()));
    return ret;
}

UniValue migrateexposed(const JSONRPCRequest& request)
{
    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    if (request.fHelp || request.params.size() > 1)
        throw std::runtime_error(
            "migrateexposed ( dryrun )\n"
            "\nMoves what sits on exposed addresses (see listexposedaddresses) to new post-quantum addresses\n"
            "(docs/proposals/pq-outputs.md section 6). Assets go first, ownership tokens before the rest, each\n"
            "asset to a new P2SH-wrapped post-quantum address; then all exposed coin goes to one new native\n"
            "post-quantum address, the fee taken from it. An asset the chain cannot yet hold on a P2SH address\n"
            "is reported as skipped. Needs pq_v2 to be active and the wallet to be unlocked.\n"
            "\nArguments:\n"
            "1. dryrun          (boolean, optional, default=true) only show what would move\n"
            "\nResult:\n"
            "{\n"
            "  \"dryrun\" : true|false,\n"
            "  \"assets\" : [ { \"asset\" : \"name\", \"amount\" : x.xxx, \"to\" : \"address\", \"txid\" : \"hex\" (or \"error\") }, ... ],\n"
            "  \"coin\" : { \"amount\" : x.xxx, \"utxos\" : n, \"to\" : \"address\", \"txid\" : \"hex\" (or \"error\") }\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("migrateexposed", "")
            + HelpExampleCli("migrateexposed", "false")
            + HelpExampleRpc("migrateexposed", "false")
        );

    LOCK2(cs_main, pwallet->cs_wallet);
    const bool fDryRun = request.params[0].isNull() ? true : request.params[0].get_bool();
    EnsurePQActive();
    if (!fDryRun) {
        EnsureWalletIsUnlocked(pwallet);
        if (pwallet->GetBroadcastTransactions() && !g_connman)
            throw JSONRPCError(RPC_CLIENT_P2P_DISABLED, "Error: Peer-to-peer functionality missing or disabled");
    }

    const std::set<CTxDestination> setExposed = pwallet->GetExposedDestinations();
    std::vector<COutput> vCoins;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableCoinsAll(vCoins, mapAssetCoins, true, true, true, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 0, 9999999);

    // Assets on exposed addresses, ownership tokens first
    std::vector<std::pair<std::string, std::vector<COutput> > > vAssets;
    for (int pass = 0; pass < 2; pass++) {
        for (const auto& item : mapAssetCoins) {
            if (IsAssetNameAnOwner(item.first) != (pass == 0))
                continue;
            std::vector<COutput> vOut;
            for (const COutput& out : item.second) {
                CTxDestination dest;
                if (out.fSpendable && ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest) && setExposed.count(dest))
                    vOut.push_back(out);
            }
            if (!vOut.empty())
                vAssets.emplace_back(item.first, vOut);
        }
    }

    UniValue assets(UniValue::VARR);
    for (const auto& item : vAssets) {
        CAmount nAmount = 0;
        CCoinControl ctrl;
        for (const COutput& out : item.second) {
            CAssetOutputEntry data;
            if (GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data))
                nAmount += data.nAmount;
            ctrl.SelectAsset(COutPoint(out.tx->GetHash(), out.i));
        }
        ctrl.strAssetSelected = item.first;
        UniValue entry(UniValue::VOBJ);
        entry.push_back(Pair("asset", item.first));
        entry.push_back(Pair("amount", ValueFromAmount(nAmount)));
        if (fDryRun) {
            assets.push_back(entry);
            continue;
        }
        std::string to = GetNewPQAddress(pwallet, true, "");
        entry.push_back(Pair("to", to));
        std::vector<std::pair<CAssetTransfer, std::string> > vTransfers;
        vTransfers.emplace_back(CAssetTransfer(item.first, nAmount), to);
        CReserveKey reservekey(pwallet);
        CWalletTx transaction;
        CAmount nRequiredFee;
        std::pair<int, std::string> error;
        std::string txid;
        if (CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee) &&
            SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
            entry.push_back(Pair("txid", txid));
        else
            entry.push_back(Pair("error", error.second));
        assets.push_back(entry);
    }

    // Coin on exposed addresses, all to one new native PQ address. Coins the asset moves above spent for
    // fees are no longer available and drop out here.
    CAmount nCoin = 0;
    int nUtxos = 0;
    CCoinControl ctrl;
    ctrl.fAllowOtherInputs = false;
    std::vector<COutput> vNow;
    pwallet->AvailableCoins(vNow, true, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 0, 9999999);
    for (const COutput& out : vNow) {
        CTxDestination dest;
        if (out.fSpendable && ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest) && setExposed.count(dest)) {
            nCoin += out.tx->tx->vout[out.i].nValue;
            nUtxos++;
            ctrl.Select(COutPoint(out.tx->GetHash(), out.i));
        }
    }
    UniValue coin(UniValue::VOBJ);
    coin.push_back(Pair("amount", ValueFromAmount(nCoin)));
    coin.push_back(Pair("utxos", nUtxos));
    if (!fDryRun && nUtxos > 0) {
        std::string to = GetNewPQAddress(pwallet, false, "");
        coin.push_back(Pair("to", to));
        CWalletTx wtx;
        CReserveKey reservekey(pwallet);
        CAmount nFee;
        int nChangePos = -1;
        std::string strError;
        std::vector<CRecipient> vecSend = {{GetScriptForDestination(DecodeDestination(to)), nCoin, true}};
        CValidationState state;
        if (pwallet->CreateTransaction(vecSend, wtx, reservekey, nFee, nChangePos, strError, ctrl) &&
            pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
            coin.push_back(Pair("txid", wtx.GetHash().GetHex()));
        else
            coin.push_back(Pair("error", strError.empty() ? state.GetRejectReason() : strError));
    }

    UniValue ret(UniValue::VOBJ);
    ret.push_back(Pair("dryrun", fDryRun));
    ret.push_back(Pair("assets", assets));
    ret.push_back(Pair("coin", coin));
    return ret;
}

static const CRPCCommand commands[] =
{ //  category              name                        actor (function)           argNames
    //  --------------------- ------------------------    -----------------------    ----------
    { "wallet",             "getpqaddressinfo",         &getpqaddressinfo,         {"address"} },
    { "wallet",             "recoverpqkeys",            &recoverpqkeys,            {"count"} },
    { "wallet",             "migrateexposed",           &migrateexposed,           {"dryrun"} },
};

void RegisterPQWalletRPCCommands(CRPCTable &t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
