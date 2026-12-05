// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/assetsv3.h"

#include "assets/assets.h"
#include "assets/assetsv2.h"
#include "assets/tolls.h"
#include "base58.h"
#include "chainparams.h"
#include "coins.h"
#include "consensus/validation.h"
#include "primitives/transaction.h"
#include "script/standard.h"
#include "wallet/wallet.h" // CAssetOutputEntry

#include <algorithm>
#include <set>

namespace {

std::string ScriptOfAddress(const std::string& address)
{
    if (address.empty())
        return "";
    const CTxDestination dest = DecodeDestination(address);
    if (!IsValidDestination(dest))
        return "";
    const CScript script = GetScriptForDestination(dest);
    return std::string(script.begin(), script.end());
}

bool IsConsumableName(const std::string& name)
{
    AssetType type;
    return IsAssetNameValid(name, type) &&
           (type == AssetType::ROOT || type == AssetType::SUB || type == AssetType::UNIQUE || type == AssetType::RESTRICTED);
}

} // namespace

CAmount UniqueIssueBurnAmount(int64_t nExpiryBlocks)
{
    const CAmount nFull = GetIssueUniqueAssetBurnAmount();
    if (nExpiryBlocks <= 0)
        return nFull;
    // nFull is a few coins and the duration below 2^31: the product fits in 64 bits
    const CAmount nScaled = nFull * nExpiryBlocks / EXPIRY_FULL_PRICE_BLOCKS;
    return std::max(nFull / EXPIRY_FLOOR_DIVISOR, std::min(nFull, nScaled));
}

std::string GetConsumeHolder()
{
    return ScriptOfAddress(GetParams().ConsumeAddress());
}

std::string GetGlobalBurnHolder()
{
    return ScriptOfAddress(GetParams().GlobalBurnAddress());
}

int GetUniqueGraceBlocks()
{
    return GetParams().UniqueGraceBlocks();
}

bool AssetConsumeFromOutput(const CTxOut& out, std::string& name, CAmount& amount)
{
    CAssetOutputEntry data;
    if (!GetAssetData(out.scriptPubKey, data, true) || data.type != TX_TRANSFER_ASSET)
        return false;
    const std::string base = GetAssetBaseScript(out.scriptPubKey);
    const std::string holder = GetConsumeHolder();
    if (holder.empty() || base != holder) {
        // CS-13: the explicit form, to the global burn holder
        CAssetTransfer transfer;
        std::string strAddress;
        if (base != GetGlobalBurnHolder() || !TransferAssetFromScript(out.scriptPubKey, transfer, strAddress, true) || !transfer.fConsume)
            return false;
    }
    name = data.assetName;
    amount = data.nAmount;
    return true;
}

bool AssetRenewFromOutput(const CTxOut& out, std::string& name, int32_t& nBlocks)
{
    CAssetTransfer transfer;
    std::string strAddress;
    if (!TransferAssetFromScript(out.scriptPubKey, transfer, strAddress, true) || transfer.nRenewBlocks <= 0)
        return false;
    name = transfer.strName;
    nBlocks = transfer.nRenewBlocks;
    return true;
}

int32_t GetTransferNotBefore(const CScript& script)
{
    CAssetTransfer transfer;
    std::string strAddress;
    if (!TransferAssetFromScript(script, transfer, strAddress, true))
        return 0;
    return transfer.nNotBefore;
}

bool IssueUsesAssetsV3(const CNewAsset& asset)
{
    return asset.nConsumable != 0 || asset.nExpiryBlocks != 0 || asset.nTollBps != 0 || asset.nTollBpsMutable != 0 || asset.nTollMin != 0;
}

bool UpdateUsesAssetsV3(const CReissueAsset& update)
{
    return update.nConsumable != 0 || update.nTollBps != 0 || update.nTollBpsMutable != 0 || update.nTollMin != 0;
}

bool OutputNeedsAssetsV3(const CTxOut& out, std::string& strBlockReject)
{
    strBlockReject.clear();
    const CScript& script = out.scriptPubKey;
    int nBaseType, nLetter;
    if (script.IsStrictAssetEnvelope(nBaseType, nLetter)) {
        std::string strReject;
        if (script[nLetter] == RVN_ISSUE_V2) {
            CNewAsset asset;
            const bool fDecoded = IssueV2FromScript(script, asset, strReject);
            if ((fDecoded && IssueUsesAssetsV3(asset)) || strReject == "bad-asset-v3-expiry" || strReject == "bad-asset-toll-bps" ||
                strReject == "bad-asset-toll-min") {
                strBlockReject = "bad-asset-v2-payload";
                return true;
            }
            return false;
        }
        if (script[nLetter] == RVN_UPDATE_V2) {
            CReissueAsset update;
            const bool fDecoded = UpdateV2FromScript(script, update, strReject);
            if ((fDecoded && UpdateUsesAssetsV3(update)) || strReject == "bad-asset-v3-expiry" || strReject == "bad-asset-toll-bps" ||
                strReject == "bad-asset-toll-min") {
                strBlockReject = "bad-asset-v2-payload";
                return true;
            }
            return false;
        }
    }

    CAssetOutputEntry data;
    if (!GetAssetData(script, data, true) || data.type != TX_TRANSFER_ASSET)
        return false;
    CAssetTransfer transfer;
    std::string strAddress;
    if (!TransferAssetFromScript(script, transfer, strAddress, true))
        return false;
    if (transfer.message.size() == ASSET_HASH_CIDV1_SIZE || transfer.nNotBefore > 0 || transfer.nRenewBlocks > 0 || transfer.fConsume) {
        // CID-2, NB-7 (and RN-7, CS-14 for the renewal and consumption suffixes): the strict envelope refuses them on P2SH and P2AH as assets_v2 does; on P2PKH they mean nothing
        int nBase;
        size_t nBaseSize;
        if (script.GetAssetBase(nBase, nBaseSize) && nBase != TX_PUBKEYHASH)
            strBlockReject = "bad-asset-v2-envelope";
        return true;
    }
    // CS-11: an ordinary transfer to an address nobody can spend from, before activation
    return GetAssetBaseScript(script) == GetConsumeHolder();
}

bool TransactionNeedsAssetsV3(const CTransaction& tx)
{
    std::string strIgnored;
    for (const CTxOut& out : tx.vout)
        if (OutputNeedsAssetsV3(out, strIgnored))
            return true;
    return false;
}

bool ContextualCheckAssetV3Form(const CTransaction& tx, CValidationState& state, bool fAssetsV2, bool fAssetsV3, bool fMempool)
{
    for (const CTxOut& out : tx.vout) {
        if (!fAssetsV3) {
            std::string strBlockReject;
            if (!OutputNeedsAssetsV3(out, strBlockReject))
                continue;
            if (fMempool)
                return state.DoS(0, false, REJECT_NONSTANDARD, "assets-v3-not-active");
            if (fAssetsV2 && !strBlockReject.empty())
                return state.DoS(100, false, REJECT_INVALID, strBlockReject);
        } else if (tx.IsCoinBase() && GetTransferNotBefore(out.scriptPubKey) > 0) {
            return state.DoS(100, false, REJECT_INVALID, "bad-cb-mineable-output"); // NB-2
        }
    }
    return true;
}

bool CheckTxAssetsV3(const CTransaction& tx, const CCoinsViewCache& inputs, CAssetsCache* cache, int nAssetsV2Height,
                     int nAssetsV3Height, int nSpendHeight, std::string& strReject)
{
    strReject.clear();
    if (tx.IsCoinBase())
        return true;
    const auto Reject = [&strReject](const char* reason) {
        strReject = reason;
        return false;
    };
    const auto Record = [cache](const std::string& name, CNewAsset& asset) {
        return cache && cache->GetAssetMetaDataIfExists(name, asset);
    };
    const auto IsUnique = [](const std::string& name) {
        AssetType type;
        return IsAssetNameValid(name, type) && type == AssetType::UNIQUE;
    };
    const int nGrace = GetUniqueGraceBlocks();

    // Inputs: NB-4 locks, the uniques that are expired for this block, and coins of an earlier generation (RI-3)
    std::set<std::string> setExpired, setOldGeneration, setCurrent;
    for (const CTxIn& txin : tx.vin) {
        const Coin& coin = inputs.AccessCoin(txin.prevout);
        if (coin.IsSpent())
            continue; // CheckTxAssets refuses missing inputs
        const bool fCoinAssetsV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
        CAssetOutputEntry data;
        if (!coin.IsAsset(fCoinAssetsV2) || !GetAssetData(coin.out.scriptPubKey, data, fCoinAssetsV2))
            continue;
        if (data.type == TX_TRANSFER_ASSET && IsAssetsV3Coin(coin.nHeight, nAssetsV3Height) &&
            GetTransferNotBefore(coin.out.scriptPubKey) > nSpendHeight)
            return Reject("bad-txns-asset-locked");
        CNewAsset asset;
        if (!IsUnique(data.assetName) || !Record(data.assetName, asset))
            continue;
        if (asset.nGenerationHeight > 0 && (int64_t)coin.nHeight < asset.nGenerationHeight) {
            // RI-3: the coin is of the unique the name had before it was issued again: expired for good
            setOldGeneration.insert(data.assetName);
            setExpired.insert(data.assetName);
        } else {
            setCurrent.insert(data.assetName);
            if (asset.IsExpiredAt(nSpendHeight))
                setExpired.insert(data.assetName);
        }
    }
    // RI-3: coins of both generations of one name never move together
    for (const std::string& name : setOldGeneration)
        if (setCurrent.count(name))
            return Reject("bad-txns-asset-expired");

    const std::string strConsume = GetConsumeHolder();
    const std::string strGlobalBurn = GetGlobalBurnHolder();
    std::set<std::string> setUpdated, setConsumed, setRenewed;
    bool fIssues = false;
    CAmount nRenewBurn = 0;
    for (const CTxOut& out : tx.vout) {
        CAssetOutputEntry data;
        if (!GetAssetData(out.scriptPubKey, data, true))
            continue;
        if (data.type == TX_REISSUE_ASSET) {
            // EX-6: no update of an expired unique
            CNewAsset asset;
            if (Record(data.assetName, asset) && asset.IsExpiredAt(nSpendHeight))
                return Reject("bad-txns-asset-expired");
            setUpdated.insert(data.assetName);
            continue;
        }
        if (data.type == TX_NEW_ASSET) {
            fIssues = true;
            // RI-1: an existing name is issued again only once its unique has expired and the grace period is over
            CNewAsset asset;
            if (IsUnique(data.assetName) && Record(data.assetName, asset) && !asset.IsPastGraceAt(nSpendHeight, nGrace))
                return Reject("bad-asset-v3-name-in-grace");
            continue;
        }
        if (data.type != TX_TRANSFER_ASSET)
            continue;
        const std::string base = GetAssetBaseScript(out.scriptPubKey);
        CAssetTransfer transfer;
        std::string strAddress;
        if (!TransferAssetFromScript(out.scriptPubKey, transfer, strAddress, true))
            continue; // CheckTxAssets refuses it

        // NB-3: a lock is above the height of the block that creates it
        if (transfer.nNotBefore > 0 && transfer.nNotBefore <= nSpendHeight)
            return Reject("bad-asset-v3-lock-height");

        // CS-4 and CS-13: only consumable assets are consumed, at the consume address or explicitly at the global burn address
        bool fConsumption = false;
        if (transfer.fConsume) {
            if (base != strGlobalBurn || !transfer.message.empty() || transfer.nExpireTime != 0)
                return Reject("bad-asset-v3-consume");
            fConsumption = true;
        } else if (!strConsume.empty() && base == strConsume) {
            fConsumption = true;
        }
        if (fConsumption) {
            CNewAsset asset;
            if (!IsConsumableName(data.assetName) || !Record(data.assetName, asset) || !asset.nConsumable)
                return Reject("bad-asset-v3-not-consumable");
            setConsumed.insert(data.assetName);
        }

        // RN-1 to RN-4: a renewal of a current expiring unique, before its grace period ends, once per name
        const bool fRenewal = transfer.nRenewBlocks > 0;
        if (fRenewal) {
            CNewAsset asset;
            if (!IsUnique(data.assetName) || !Record(data.assetName, asset) || asset.nExpiryHeight <= 0 ||
                setOldGeneration.count(data.assetName) || !setCurrent.count(data.assetName) || setRenewed.count(data.assetName) ||
                asset.IsPastGraceAt(nSpendHeight, nGrace) ||
                (int64_t)std::max(asset.nExpiryHeight, nSpendHeight) + transfer.nRenewBlocks > 0x7fffffff)
                return Reject("bad-asset-v3-renew");
            setRenewed.insert(data.assetName);
            nRenewBurn += UniqueIssueBurnAmount(transfer.nRenewBlocks);
        }

        // RI-3: a coin of an earlier generation only goes to the global burn address, plainly
        if (setOldGeneration.count(data.assetName) && (base != strGlobalBurn || fConsumption || fRenewal))
            return Reject("bad-txns-asset-expired");

        // EX-4: an expired unique goes to the global burn address, is consumed, or is renewed (RN-4)
        if (setExpired.count(data.assetName) && !fConsumption && !fRenewal && base != strGlobalBurn)
            return Reject("bad-txns-asset-expired");
    }

    // CS-4 against the state before the transaction: an update in the same transaction could change it
    for (const std::string& name : setConsumed)
        if (setUpdated.count(name))
            return Reject("bad-asset-v3-not-consumable");

    // RN-3: renewals pay their burn in one output to the unique burn address, in a transaction that issues nothing
    if (nRenewBurn > 0) {
        if (fIssues)
            return Reject("bad-asset-v3-renew");
        bool fPaid = false;
        for (const CTxOut& out : tx.vout)
            if (CheckIssueBurnTxAmount(out, AssetType::UNIQUE, nRenewBurn)) {
                fPaid = true;
                break;
            }
        if (!fPaid)
            return Reject("bad-asset-v3-renew-burn");
    }

    // EX-5: an expired unique opens no vault
    if (!setExpired.empty()) {
        std::vector<CAssetAuthInputInfo> vInfo;
        std::string strIgnored;
        CheckTxAssetAuthInputs(tx, inputs, nAssetsV2Height, strIgnored, &vInfo);
        for (const CAssetAuthInputInfo& info : vInfo)
            for (const std::string& name : info.preimage.vOwnerAssetNames)
                if (setExpired.count(name))
                    return Reject("bad-txns-asset-expired-key");
    }
    return true;
}
