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
#include "wallet/pqmigrate.h"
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
    CTxDestination dest;
    std::string error;
    if (!NewPQDestination(pwallet, fWrapped, strAccount, dest, error))
        throw JSONRPCError(RPC_WALLET_ERROR, error);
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
            "  \"coin\" : { \"amount\" : x.xxx, \"utxos\" : n, \"fee\" : x.xxx, \"size\" : n, \"vsize\" : n,\n"
            "             \"to\" : \"address\", \"txid\" : \"hex\" (or \"error\") }   fee and sizes are exact, also in a dry run\n"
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

    CPQMigration migration;
    std::string error;
    if (!MigrateExposedToPQ(pwallet, fDryRun, migration, g_connman.get(), error) && migration.coin.nUtxos == 0 && migration.vAssets.empty())
        throw JSONRPCError(RPC_WALLET_ERROR, error);

    UniValue assets(UniValue::VARR);
    for (const CPQMigration::Asset& a : migration.vAssets) {
        UniValue entry(UniValue::VOBJ);
        entry.push_back(Pair("asset", a.strName));
        entry.push_back(Pair("amount", ValueFromAmount(a.nAmount)));
        if (!a.strTo.empty())
            entry.push_back(Pair("to", a.strTo));
        if (!a.strTxid.empty())
            entry.push_back(Pair("txid", a.strTxid));
        else if (!fDryRun)
            entry.push_back(Pair("error", a.strError));
        assets.push_back(entry);
    }
    UniValue coin(UniValue::VOBJ);
    coin.push_back(Pair("amount", ValueFromAmount(migration.coin.nAmount)));
    coin.push_back(Pair("utxos", migration.coin.nUtxos));
    if (migration.coin.nUtxos > 0) {
        coin.push_back(Pair("fee", ValueFromAmount(migration.coin.nFee)));
        coin.push_back(Pair("size", (int)migration.coin.nBytes));
        coin.push_back(Pair("vsize", (int)migration.coin.nVirtualBytes));
    }
    if (!fDryRun && migration.coin.nUtxos > 0) {
        if (!migration.coin.txid.IsNull()) {
            coin.push_back(Pair("to", migration.coin.strTo));
            coin.push_back(Pair("txid", migration.coin.txid.GetHex()));
        } else {
            coin.push_back(Pair("error", error.empty() ? migration.coin.strError : error));
        }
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
