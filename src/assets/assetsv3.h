// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVENCOIN_ASSETS_V3_H
#define RAVENCOIN_ASSETS_V3_H

#include "amount.h"

#include <string>

class CAssetsCache;
class CCoinsViewCache;
class CNewAsset;
class CReissueAsset;
class CScript;
class CTransaction;
class CTxOut;
class CValidationState;

/**
 * assets_v3 (docs/proposals/assets-v3.md): consumable assets (CS), expiring uniques (EX), "not before" transfer
 * outputs (NB), percentage tolls (PT, in tolls.cpp) and CIDv1 transfer messages (CID). Rule numbers are the text's.
 *
 * Nothing here reads a deployment: callers pass the state of the block's parent (the tip for the mempool).
 */

//! Flag bits of Q and R data added by assets_v3 (bit 5 of Q and R, bit 6 of Q only)
static const unsigned char ASSET_V3_CONSUMABLE = 0x20;
static const unsigned char ASSET_V3_HAS_EXPIRY = 0x40;

//! Toll flags bits 2 and 3 (PT-1) and the bound of the percentage
static const unsigned char TOLL_PERCENTAGE = 4;
static const unsigned char TOLL_BPS_MUTABLE = 8;
static const uint16_t MAX_TOLL_BPS = 1000;

//! EX-3: an expiring unique costs the full unique burn at this duration (one year of one-minute blocks) and longer
static const int64_t EXPIRY_FULL_PRICE_BLOCKS = 525600;

//! EX-3: the burn of one unique issued with this duration (0: no expiry, the full unique burn)
CAmount UniqueIssueBurnAmount(int64_t nExpiryBlocks);

//! CS-4: the P2PKH script of the chain's consume address, raw bytes ("" if the network has none)
std::string GetConsumeHolder();

/** AV-4: was the coin created in a block with assets_v3 active? Only then does its lock count (mempool coins: yes) */
inline bool IsAssetsV3Coin(int64_t nCoinHeight, int nAssetsV3Height)
{
    return nAssetsV3Height >= 0 && nCoinHeight >= nAssetsV3Height;
}

//! A transfer output to the consume holder (whatever the asset): its name and amount
bool AssetConsumeFromOutput(const CTxOut& out, std::string& name, CAmount& amount);

//! The lock of a transfer script (0: none). Says nothing about whether it counts (AV-4)
int32_t GetTransferNotBefore(const CScript& script);

//! Do issue or update data use a field of assets_v3 (flag bits 5 and 6, toll flags bits 2 and 3)?
bool IssueUsesAssetsV3(const CNewAsset& asset);
bool UpdateUsesAssetsV3(const CReissueAsset& update);

/**
 * L3-1: does the output need assets_v3 to mean what it says? strBlockReject is the reason a block with assets_v2 (and
 * not assets_v3) refuses it, or "" if such a block takes it with its old meaning (AV-3).
 */
bool OutputNeedsAssetsV3(const CTxOut& out, std::string& strBlockReject);
bool TransactionNeedsAssetsV3(const CTransaction& tx);

/**
 * The form part of assets_v3 for a transaction, without the chain: before activation the new forms are refused (blocks:
 * the assets_v2 reasons where assets_v2 is active; mempool: assets-v3-not-active, non-standard); once active, coinbase
 * claims carry no lock (NB-2).
 */
bool ContextualCheckAssetV3Form(const CTransaction& tx, CValidationState& state, bool fAssetsV2, bool fAssetsV3, bool fMempool);

/**
 * The rules of assets_v3 that need the chain (assets_v3 active): CS-4, EX-4 to EX-6, NB-3, NB-4. cache: the asset state
 * before the transaction; nSpendHeight: the height of the block the transaction is in (the next block for the mempool).
 */
bool CheckTxAssetsV3(const CTransaction& tx, const CCoinsViewCache& inputs, CAssetsCache* cache, int nAssetsV2Height,
                     int nAssetsV3Height, int nSpendHeight, std::string& strReject);

#endif // RAVENCOIN_ASSETS_V3_H
