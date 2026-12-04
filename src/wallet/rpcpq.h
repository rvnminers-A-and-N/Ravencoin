// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_WALLET_RPCPQ_H
#define RAVEN_WALLET_RPCPQ_H

#include <string>

class CRPCTable;
class CWallet;

//! A fresh post-quantum address (native bech32m, or P2SH-wrapped for assets); throws if pq_v2 is not active
std::string GetNewPQAddress(CWallet* pwallet, bool fWrapped, const std::string& strAccount);

void RegisterPQWalletRPCCommands(CRPCTable &t);

#endif // RAVEN_WALLET_RPCPQ_H
