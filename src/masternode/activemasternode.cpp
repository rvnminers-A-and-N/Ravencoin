// Copyright (c) 2014-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "masternode/activemasternode.h"

#include "evo/deterministicmns.h"
#include "util.h"

std::unique_ptr<CActiveMasternode> activeMasternode;

bool CActiveMasternode::Init(std::string& strError)
{
    std::string strKey = gArgs.GetArg("-masternodeblsprivkey", "");
    if (strKey.empty()) return true;
    if (!operatorKey.SetHex(strKey)) {
        strError = "Invalid -masternodeblsprivkey (a 64 character hex BLS secret key, see the bls RPC)";
        return false;
    }
    operatorPubKey = operatorKey.GetPublicKey();
    LogPrintf("Masternode: operator key %s\n", operatorPubKey.ToString());
    return true;
}

uint256 CActiveMasternode::FindProTxHash(const CDeterministicMNList& list) const
{
    if (!IsConfigured()) return uint256();
    const CDeterministicMN* mn = list.GetByOperatorKey(operatorPubKey);
    return mn ? mn->proTxHash : uint256();
}
