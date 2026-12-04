// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_RPC_ASSETAUTH_H
#define RAVEN_RPC_ASSETAUTH_H

#include "amount.h"
#include "script/standard.h"

#include <string>

class CReserveKey;
class CWallet;
struct CMutableTransaction;

/**
 * Spending from token-controlled (P2AH) addresses for other parts of the wallet, with the builder of spendassetauth.
 * All need cs_main and the wallet's lock. Only with a wallet (ENABLE_WALLET).
 */

/** Whether the wallet knows the preimage of the address and can move enough of its tokens by itself */
bool CanWalletSpendAssetAuth(CWallet* pwallet, const CAssetAuthID& address);
/** Whether the address has an unspent output that can carry a transaction: coin, or an asset that is none of the tokens */
bool HasAssetAuthCarrier(CWallet* pwallet, const CAssetAuthID& address);
/**
 * A signed transaction with the given output (data, no value) that spends at least one output of the address and
 * gives it back to it. The address pays the fee if it has the coin, else the wallet does. Tokens return to where
 * they were.
 */
bool CreateAssetAuthDataTx(CWallet* pwallet, const CAssetAuthID& address, const CScript& data, CMutableTransaction& mtx,
                           CAmount& nFee, CReserveKey& reservekey, std::string& strError);

#endif // RAVEN_RPC_ASSETAUTH_H
