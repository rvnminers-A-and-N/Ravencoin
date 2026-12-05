// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// RPCs of ChainLocks and of this node as a masternode.

#include "chain.h"
#include "chainparams.h"
#include "evo/deterministicmns.h"
#include "llmq/chainlocks.h"
#include "masternode/activemasternode.h"
#include "rpc/server.h"
#include "utilstrencodings.h"
#include "validation.h"

#include <univalue.h>

namespace {
UniValue getbestchainlock(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0) {
        throw std::runtime_error(
            "getbestchainlock\n"
            "\nThe best ChainLock this node knows.\n"
            "\nResult:\n"
            "{\n"
            "  \"height\": n,          (numeric) height of the locked block, -1 if there is no lock\n"
            "  \"blockhash\": \"hash\",  (string) the locked block\n"
            "  \"basehash\": \"hash\",   (string) the base block that chose the signing set\n"
            "  \"signers\": n,         (numeric) how many members signed\n"
            "  \"setsize\": n,         (numeric) the size of the signing set\n"
            "  \"known_block\": b,     (boolean) is the block known here\n"
            "  \"enforced\": b         (boolean) does this node refuse other blocks at this height\n"
            "}\n"
            + HelpExampleCli("getbestchainlock", "") + HelpExampleRpc("getbestchainlock", ""));
    }
    UniValue obj(UniValue::VOBJ);
    if (chainLocksHandler) chainLocksHandler->GetStatus(obj);
    return obj;
}

UniValue masternode_status()
{
    UniValue obj(UniValue::VOBJ);
    if (!activeMasternode || !activeMasternode->IsConfigured()) {
        obj.push_back(Pair("state", "NOT_CONFIGURED"));
        obj.push_back(Pair("status", "This node has no -masternodeblsprivkey"));
        return obj;
    }
    LOCK(cs_main);
    obj.push_back(Pair("pubKeyOperator", activeMasternode->GetOperatorPublicKey().ToString()));
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    const CDeterministicMN* mn = list.GetByOperatorKey(activeMasternode->GetOperatorPublicKey());
    if (!mn) {
        obj.push_back(Pair("state", "WAITING_FOR_PROTX"));
        obj.push_back(Pair("status", "No masternode in the list has this operator key"));
        return obj;
    }
    obj.push_back(Pair("proTxHash", mn->proTxHash.ToString()));
    obj.push_back(Pair("service", mn->state.addr.ToString()));
    if (mn->state.nRevokedHeight >= 0) {
        obj.push_back(Pair("state", "REVOKED"));
        obj.push_back(Pair("status", "The operator key was revoked"));
    } else if (mn->state.nDroppedHeight >= 0) {
        obj.push_back(Pair("state", "DROPPED"));
        obj.push_back(Pair("status", "Out of the signing sets until a ProUpServTx (protx update_service)"));
    } else {
        obj.push_back(Pair("state", "READY"));
        obj.push_back(Pair("status", "Ready"));
    }
    UniValue o;
    mn->ToJson(o);
    obj.push_back(Pair("dmnState", o["state"]));
    return obj;
}

UniValue masternode_signingset(const JSONRPCRequest& request)
{
    int nHeight;
    {
        LOCK(cs_main);
        nHeight = chainActive.Height();
    }
    if (request.params.size() > 1) nHeight = request.params[1].isNum() ? request.params[1].get_int() : atoi(request.params[1].get_str());
    int nBase = ChainLockBaseHeight(nHeight);
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("height", nHeight));
    obj.push_back(Pair("period", ChainLockPeriod(nHeight)));
    obj.push_back(Pair("baseheight", nBase));
    LOCK(cs_main);
    if (nBase < 0 || nBase > chainActive.Height()) throw JSONRPCError(RPC_INVALID_PARAMETER, "the base block of that height is not in the active chain");
    const CBlockIndex* pbase = chainActive[nBase];
    obj.push_back(Pair("basehash", pbase->GetBlockHash().ToString()));
    std::vector<CDeterministicMN> set;
    if (!deterministicMNManager->GetSigningSet(pbase->GetBlockHash(), set)) throw JSONRPCError(RPC_INTERNAL_ERROR, "no masternode list for the base block");
    UniValue members(UniValue::VARR);
    for (const auto& mn : set) {
        UniValue m(UniValue::VOBJ);
        m.push_back(Pair("proTxHash", mn.proTxHash.ToString()));
        m.push_back(Pair("pubKeyOperator", mn.state.pubKeyOperator.ToString()));
        members.push_back(m);
    }
    obj.push_back(Pair("members", members));
    obj.push_back(Pair("threshold", (int)(set.size() * 3 / 5 + 1)));
    obj.push_back(Pair("minsigners", GetParams().GetConsensus().nChainLockMinSigners));
    return obj;
}

UniValue masternode(const JSONRPCRequest& request)
{
    std::string command = request.params.size() > 0 ? request.params[0].get_str() : "";
    if (!request.fHelp && command == "status" && request.params.size() == 1) return masternode_status();
    if (!request.fHelp && command == "signingset" && request.params.size() <= 2) return masternode_signingset(request);
    throw std::runtime_error(
        "masternode \"command\" ...\n"
        "\nThis node as a native masternode, and ChainLock signing sets.\n"
        "\nCommands:\n"
        "  status                 this node's masternode state (needs -masternodeblsprivkey)\n"
        "  signingset ( height )  the ChainLock signing set of the period holding height (default: the tip)\n");
}
} // namespace

static const CRPCCommand commands[] =
{ //  category              name                      actor (function)         argNames
  //  --------------------- ------------------------  -----------------------  ----------
    { "evo",                "getbestchainlock",       &getbestchainlock,       {} },
    { "evo",                "masternode",             &masternode,             {"command","arg1"} },
};

void RegisterChainLocksRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++) t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
