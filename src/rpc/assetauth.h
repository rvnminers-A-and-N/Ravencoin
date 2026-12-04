// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_RPC_ASSETAUTH_H
#define RAVEN_RPC_ASSETAUTH_H

#include "amount.h"
#include "primitives/transaction.h"

#include <map>
#include <string>
#include <vector>

#include <univalue.h>

class CWallet;

/** What another RPC (vault assets) spends from a token-controlled address */
struct AssetAuthSpendRequest {
    std::vector<CTxOut> vOuts;                     //!< outputs; their coin comes from the address (or the wallet with fee_from wallet)
    std::map<std::string, CAmount> mapAssetsOut;   //!< assets that the outputs take from the address
    std::map<std::string, CAmount> mapAssetsTaken; //!< assets taken from the address that no output receives (melted)
    CAmount nCoinIn = 0;                           //!< coin the transaction gets besides its inputs (released escrow)
    bool fNeedAddressInput = false;                //!< spend at least one output of the address (a ballot)
};

struct AssetAuthSpendResult {
    CMutableTransaction mtx;                       //!< unsigned
    std::vector<CTxOut> vPrevouts;                 //!< by input
    UniValue requiredTokens{UniValue::VARR};       //!< the tokens whose holders sign
    CAmount nFee = 0;
};

/**
 * Builds the unsigned transaction: the tokens that authorize the spend, the address's assets and coins, the outputs,
 * the fee and change, as createassetauthtx does. options are those of createassetauthtx (fee_from, roots, root_change,
 * token_outputs, preimage). Throws JSONRPCError. Needs cs_main and the wallet's lock.
 */
AssetAuthSpendResult BuildAssetAuthSpend(CWallet* pwallet, const std::string& strAddress, const AssetAuthSpendRequest& spend, const UniValue& options);

#endif // RAVEN_RPC_ASSETAUTH_H
