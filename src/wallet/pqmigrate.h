// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_WALLET_PQMIGRATE_H
#define RAVEN_WALLET_PQMIGRATE_H

// pq_v2 wallet functions shared by the RPCs (wallet/rpcpq.cpp) and the GUI, without RPC types
// (docs/proposals/pq-outputs.md sections 6 and 7).

#include "amount.h"
#include "script/standard.h"
#include "wallet/wallet.h"

#include <string>
#include <vector>

class CConnman;

//! Whether pq_v2 applies to the next block
bool IsPQActiveForWallet();
//! Whether this chain has the pq_v2 deployment at all (regtest and devnet; never on main net or testnet)
bool IsPQDeploymentDefined();

//! A fresh post-quantum destination of the wallet (native, or P2SH-wrapped for assets), with an address book entry
bool NewPQDestination(CWallet* pwallet, bool fWrapped, const std::string& strLabel, CTxDestination& destOut, std::string& error);

/** Sizes the docs quote, from script/pq.h, for explanations */
struct PQSizes {
    unsigned int nOutputBytes;     //!< a native output (value, length, OP_2 <32>)
    unsigned int nSpendWitness;    //!< witness bytes to spend a native output with ML-DSA-44
    unsigned int nSpendVBytes;     //!< virtual bytes of that input
    unsigned int nSpendWitnessSlh; //!< witness bytes with the SLH-DSA backup leaf
};
PQSizes GetPQSizes();

/** Moving everything on exposed addresses to new post-quantum addresses (section 6) */
struct CPQMigration {
    struct Asset {
        std::string strName;
        CAmount nAmount = 0;
        std::string strTo;
        std::string strTxid;
        std::string strError;
    };
    std::vector<Asset> vAssets;    //!< ownership tokens first, each to its own new P2SH-wrapped PQ address
    CExposedMove coin;             //!< all coin to one new native PQ address, the fee taken from it
};
//! fDryRun: lists what would move and the exact size and fee of the coin transaction, sends nothing
bool MigrateExposedToPQ(CWallet* pwallet, bool fDryRun, CPQMigration& result, CConnman* connman, std::string& error);

#endif // RAVEN_WALLET_PQMIGRATE_H
