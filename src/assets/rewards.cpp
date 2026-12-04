// Copyright (c) 2017-2020 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <utilstrencodings.h>
#include <hash.h>
#include <validation.h>
#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <chainparams.h>
#include <univalue/include/univalue.h>
#include <core_io.h>
#include <net.h>
#include <base58.h>
#include <consensus/validation.h>
#include <wallet/coincontrol.h>
#include <utilmoneystr.h>
#include "assets/rewards.h"
#include "assetsnapshotdb.h"
#include "rpc/protocol.h"
#include "ui_interface.h"
#include "wallet/wallet.h"

std::map<uint256, CRewardSnapshot> mapRewardSnapshots;

uint256 CRewardSnapshot::GetHash() const
{
    return SerializeHash(*this, SER_GETHASH);
}

static void SetRewardStatus(const uint256& hash, int nStatus)
{
    auto it = mapRewardSnapshots.find(hash);
    if (it == mapRewardSnapshots.end() || it->second.nStatus == nStatus)
        return;
    it->second.nStatus = nStatus;
    pDistributeSnapshotDb->OverrideDistributeSnapshot(hash, it->second);
    uiInterface.NotifyRewardsChanged();
}

bool AddDistributeRewardSnapshot(CRewardSnapshot& p_rewardSnapshot, const CRewardPayer& p_payer)
{
    auto hash = p_rewardSnapshot.GetHash();
    CRewardSnapshot stored;
    if (mapRewardSnapshots.count(hash))
        return false;
    if (pDistributeSnapshotDb->RetrieveDistributeSnapshotRequest(hash, stored) && stored.nStatus == CRewardSnapshot::COMPLETE)
        return false;

    if (!pDistributeSnapshotDb->WriteDistributePayer(hash, p_payer) || !pDistributeSnapshotDb->AddDistributeSnapshot(hash, p_rewardSnapshot))
        return false;
    mapRewardSnapshots[hash] = p_rewardSnapshot;
    uiInterface.NotifyRewardsChanged();

    return true;
}

bool CancelDistributeRewardSnapshot(const uint256& hash)
{
    CRewardSnapshot stored;
    if (!pDistributeSnapshotDb->RetrieveDistributeSnapshotRequest(hash, stored) || stored.nStatus == CRewardSnapshot::COMPLETE)
        return false;
    mapRewardSnapshots.erase(hash);
    const bool fRemoved = pDistributeSnapshotDb->RemoveDistributeSnapshotRequest(hash);
    uiInterface.NotifyRewardsChanged();
    return fRemoved;
}

void LoadDistributeRewardSnapshots()
{
    std::map<uint256, CRewardSnapshot> stored;
    pDistributeSnapshotDb->LoadAllDistributeSnapshot(stored);
    mapRewardSnapshots.clear();
    for (const auto& item : stored) {
        // Distributions that older versions left behind have no payer. Nobody expects them to go on after
        // all this time, so they only do when they are asked for again.
        CRewardPayer payer;
        if (item.second.nStatus != CRewardSnapshot::COMPLETE && pDistributeSnapshotDb->ReadDistributePayer(item.first, payer))
            mapRewardSnapshots.insert(item);
    }
}

//! The addresses that get nothing
static std::set<std::string> GetExceptionAddresses(const CRewardSnapshot& snapshot)
{
    std::vector<std::string> vAddresses;
    boost::split(vAddresses, snapshot.strExceptionAddresses, boost::is_any_of(ADDRESS_COMMA_DELIMITER));
    std::set<std::string> setAddresses;
    for (std::string& address : vAddresses) {
        // "a, b" excluded " b", which nobody holds, and paid b
        boost::trim(address);
        setAddresses.insert(address);
    }
    return setAddresses;
}

bool GenerateDistributionList(const CRewardSnapshot& p_rewardSnapshot, std::vector<OwnerAndAmount>& vecDistributionList)
{
    vecDistributionList.clear();

    if (passets == nullptr) {
        LogPrint(BCLog::REWARDS, "%s: Invalid assets cache!\n", __func__);
        return false;
    }
    if (pSnapshotRequestDb == nullptr) {
        LogPrint(BCLog::REWARDS, "%s: Invalid Snapshot Request cache!\n", __func__);
        return false;
    }
    if (pAssetSnapshotDb == nullptr) {
        LogPrint(BCLog::REWARDS, "%s: Invalid asset snapshot cache!\n", __func__);
        return false;
    }

    //  Get details on the specified source asset
    CNewAsset distributionAsset;
    UNUSED_VAR bool srcIsIndivisible = false;
    CAmount srcUnitDivisor = COIN;  //  Default to divisor for RVN
    const int8_t COIN_DIGITS_PAST_DECIMAL = 8;

    //  This value is in indivisible units of the source asset
    CAmount modifiedPaymentInAssetUnits = p_rewardSnapshot.nDistributionAmount;

    if (p_rewardSnapshot.strDistributionAsset != "RVN") {
        if (!passets->GetAssetMetaDataIfExists(p_rewardSnapshot.strDistributionAsset, distributionAsset)) {
            LogPrint(BCLog::REWARDS, "%s: Failed to retrieve asset details for '%s'\n", __func__, p_rewardSnapshot.strDistributionAsset.c_str());
            return false;
        }

        //  If the token is indivisible, signal this to later code with a zero divisor
        if (distributionAsset.units == 0) {
            srcIsIndivisible = true;
        }

        srcUnitDivisor = static_cast<CAmount>(pow(10, distributionAsset.units));

        CAmount srcDivisor = pow(10, COIN_DIGITS_PAST_DECIMAL - distributionAsset.units);
        modifiedPaymentInAssetUnits /= srcDivisor;

        LogPrint(BCLog::REWARDS, "%s: Distribution asset '%s' has units %d and divisor %d\n", __func__,
                 p_rewardSnapshot.strDistributionAsset.c_str(), distributionAsset.units, srcUnitDivisor);
    }
    else {
        LogPrint(BCLog::REWARDS, "%s: Distribution is RVN with divisor %d\n", __func__, srcUnitDivisor);
    }

    LogPrint(BCLog::REWARDS, "%s: Scaled payment amount in %s is %d\n", __func__,
             p_rewardSnapshot.strDistributionAsset.c_str(), modifiedPaymentInAssetUnits);

    //  Get details on the ownership asset
    CNewAsset ownershipAsset;
    CAmount tgtUnitDivisor = 0;
    if (!passets->GetAssetMetaDataIfExists(p_rewardSnapshot.strOwnershipAsset, ownershipAsset)) {
        LogPrint(BCLog::REWARDS, "%s: Failed to retrieve asset details for '%s'\n", __func__, p_rewardSnapshot.strOwnershipAsset.c_str());
        return false;
    }

    //  Save the ownership asset's divisor
    tgtUnitDivisor = static_cast<CAmount>(pow(10, COIN_DIGITS_PAST_DECIMAL - ownershipAsset.units));

    LogPrint(BCLog::REWARDS, "%s: Ownership asset '%s' has units %d and divisor %d\n", __func__,
             p_rewardSnapshot.strOwnershipAsset.c_str(), ownershipAsset.units, tgtUnitDivisor);

    //  Remove exception addresses & amounts from the list
    const std::set<std::string> exceptionAddressSet = GetExceptionAddresses(p_rewardSnapshot);

    std::set<OwnerAndAmount> nonExceptionOwnerships;
    CAmount totalAmtOwned = 0;

    CAssetSnapshotDBEntry snapshotEntry;
    if (!pAssetSnapshotDb->RetrieveOwnershipSnapshot(p_rewardSnapshot.strOwnershipAsset, p_rewardSnapshot.nHeight, snapshotEntry)) {
        LogPrint(BCLog::REWARDS, "%s: Failed to retrieve ownership snapshot list!\n", __func__);
        return false;
    }

    for (auto const & currPair : snapshotEntry.ownersAndAmounts) {
        //  Ignore exception and burn addresses
        if (
                exceptionAddressSet.find(currPair.first) == exceptionAddressSet.end()
                && !GetParams().IsBurnAddress(currPair.first)
                ) {
            //  Address is valid so add it to the payment list
            nonExceptionOwnerships.insert(OwnerAndAmount(currPair.first, currPair.second));
            totalAmtOwned += currPair.second;
        }
    }

    //  Make sure we have some addresses to pay to
    if (nonExceptionOwnerships.size() == 0) {
        LogPrint(BCLog::REWARDS, "%s: Ownership of '%s' includes only exception/burn addresses.\n", __func__,
                 p_rewardSnapshot.strOwnershipAsset.c_str());
        return false;
    }

    LogPrint(BCLog::REWARDS, "%s: Total amount owned %d\n", __func__,
             totalAmtOwned);

    LogPrint(BCLog::REWARDS, "%s: Total payout amount %d\n", __func__,
             modifiedPaymentInAssetUnits);

    CAmount totalSentAsRewards = 0;
    //  Loop through asset owners
    for (auto & ownership : nonExceptionOwnerships) {
        // Get percentage of total ownership
        long double percent = (long double)ownership.amount / (long double)totalAmtOwned;
        // Caculate the reward with potentional unit inaccurancies e.g with units 4, 90054100 satoshis = 0.90054100
        CAmount rewardAmt = percent * modifiedPaymentInAssetUnits * static_cast<CAmount>(pow(10, COIN_DIGITS_PAST_DECIMAL - distributionAsset.units));
        // Remove all none accurate units e.g with units 4 90054100 => 9005
        rewardAmt /= static_cast<CAmount>(pow(10, COIN_DIGITS_PAST_DECIMAL - distributionAsset.units));
        // Replace all none accurate units back with zeros e.g with units 4 9005 => 90050000 satoshis = 0.90050000
        rewardAmt *= static_cast<CAmount>(pow(10, COIN_DIGITS_PAST_DECIMAL - distributionAsset.units));

        totalSentAsRewards += rewardAmt;

        LogPrint(BCLog::REWARDS, "%s: Found ownership address for '%s': '%s' owns %d => reward %d\n", __func__,
                 p_rewardSnapshot.strOwnershipAsset.c_str(), ownership.address.c_str(),
                 ownership.amount, rewardAmt);

        //  Save it into our list if the reward payment is above zero
        if (rewardAmt > 0)
            vecDistributionList.push_back(OwnerAndAmount(ownership.address, rewardAmt));
    }

    CAmount change = p_rewardSnapshot.nDistributionAmount - totalSentAsRewards;
    if (change > 0) {
        LogPrint(BCLog::REWARDS, "%s: Found change amount of %u\n", __func__, change);
    }

    return true;
}

int GetRewardHeight(int nSnapshotHeight)
{
    return nSnapshotHeight + gArgs.GetArg("-minrewardheight", MINIMUM_REWARDS_PAYOUT_HEIGHT);
}

static bool CheckSnapshotDatabases(std::pair<int, std::string>& error)
{
    if (!fAssetIndex)
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("The asset index is off. Restart with -assetindex, this will require a reindex"));
    else if (!passets)
        error = std::make_pair(RPC_DATABASE_ERROR, std::string("Asset cache not setup. Please restart wallet to try again"));
    else if (!passetsdb)
        error = std::make_pair(RPC_DATABASE_ERROR, std::string("Assets database is not setup. Please restart wallet to try again"));
    else if (!pAssetSnapshotDb)
        error = std::make_pair(RPC_DATABASE_ERROR, std::string("Asset Snapshot database is not setup. Please restart wallet to try again"));
    else if (!pSnapshotRequestDb)
        error = std::make_pair(RPC_DATABASE_ERROR, std::string("Snapshot Request database is not setup. Please restart wallet to try again"));
    else if (!pDistributeSnapshotDb)
        error = std::make_pair(RPC_DATABASE_ERROR, std::string("Distribution database is not setup. Please restart wallet to try again"));
    else
        return true;
    return false;
}

//! Whether snapshots can be taken of an asset with this name, and rewards paid with it
static bool IsSnapshotAsset(const std::string& name, const std::string& argument, std::pair<int, std::string>& error)
{
    AssetType type;
    if (!IsAssetNameValid(name, type)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, strprintf("Invalid %s: Please use a valid asset name", argument));
        return false;
    }
    if (type == AssetType::UNIQUE || type == AssetType::OWNER || type == AssetType::MSGCHANNEL) {
        error = std::make_pair(RPC_INVALID_PARAMETER, strprintf("Invalid %s: OWNER, UNIQUE, MSGCHANNEL assets are not allowed for this call", argument));
        return false;
    }
    return true;
}

bool RequestSnapshot(const std::string& name, int nHeight, std::pair<int, std::string>& error)
{
    LOCK(cs_main);
    if (!IsSnapshotAsset(name, "asset_name", error) || !CheckSnapshotDatabases(error))
        return false;

    CNewAsset asset;
    if (!GetCurrentAssetCache()->GetAssetMetaDataIfExists(name, asset)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, std::string("Invalid asset_name: asset does not exist."));
        return false;
    }
    if (nHeight <= chainActive.Height()) {
        error = std::make_pair(RPC_INVALID_PARAMETER, std::string("Invalid block_height: block height should be greater than current active chain height"));
        return false;
    }
    if (!pSnapshotRequestDb->ScheduleSnapshot(name, nHeight)) {
        error = std::make_pair(RPC_MISC_ERROR, std::string("Failed to add requested snapshot to database"));
        return false;
    }
    uiInterface.NotifyRewardsChanged();
    return true;
}

bool CancelSnapshotRequest(const std::string& name, int nHeight, std::pair<int, std::string>& error)
{
    LOCK(cs_main);
    if (!CheckSnapshotDatabases(error))
        return false;
    // Erasing a key that isn't there succeeds, so without this a request that never existed was "Removed"
    if (!pSnapshotRequestDb->ContainsSnapshotRequest(name, nHeight)) {
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("Snapshot request not found"));
        return false;
    }
    if (!pSnapshotRequestDb->RemoveSnapshotRequest(name, nHeight)) {
        error = std::make_pair(RPC_MISC_ERROR, std::string("Failed to remove specified snapshot request"));
        return false;
    }
    uiInterface.NotifyRewardsChanged();
    return true;
}

bool ListSnapshots(std::vector<CSnapshotInfo>& vSnapshots, std::pair<int, std::string>& error)
{
    LOCK(cs_main);
    vSnapshots.clear();
    if (!CheckSnapshotDatabases(error))
        return false;

    std::set<CSnapshotRequestDBEntry> setRequests;
    if (!pSnapshotRequestDb->RetrieveSnapshotRequestsForHeight("", 0, setRequests)) {
        error = std::make_pair(RPC_DATABASE_ERROR, std::string("Failed to read the snapshot requests"));
        return false;
    }
    for (const CSnapshotRequestDBEntry& request : setRequests) {
        CSnapshotInfo info;
        info.strName = request.assetName;
        info.nHeight = request.heightForSnapshot;
        // A block that was disconnected may have left a snapshot behind; it is taken again
        if (request.heightForSnapshot > chainActive.Height())
            info.state = CSnapshotInfo::PENDING;
        else
            info.state = pAssetSnapshotDb->ContainsOwnershipSnapshot(request.assetName, request.heightForSnapshot) ? CSnapshotInfo::TAKEN : CSnapshotInfo::MISSED;
        vSnapshots.push_back(info);
    }
    return true;
}

bool GetSnapshotHolders(const std::string& name, int nHeight, std::vector<OwnerAndAmount>& vHolders, std::pair<int, std::string>& error)
{
    vHolders.clear();
    if (!CheckSnapshotDatabases(error))
        return false;

    CAssetSnapshotDBEntry entry;
    if (!pAssetSnapshotDb->RetrieveOwnershipSnapshot(name, nHeight, entry)) {
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("There is no snapshot of this asset at this height"));
        return false;
    }
    for (const auto& item : entry.ownersAndAmounts)
        vHolders.emplace_back(item.first, item.second);
    return true;
}

bool ListRewardDistributions(std::vector<CRewardInfo>& vDistributions, std::pair<int, std::string>& error)
{
    LOCK(cs_main);
    vDistributions.clear();
    if (!CheckSnapshotDatabases(error))
        return false;

    std::map<uint256, CRewardSnapshot> mapStored;
    pDistributeSnapshotDb->LoadAllDistributeSnapshot(mapStored);
    for (const auto& item : mapStored) {
        CRewardInfo info;
        info.hash = item.first;
        info.snapshot = item.second;
        info.fActive = mapRewardSnapshots.count(item.first) > 0;
        pDistributeSnapshotDb->ReadDistributePayer(item.first, info.payer);
        uint256 txid;
        for (int i = 0; pDistributeSnapshotDb->GetDistributeTransaction(item.first, i, txid); i++) {
            int nDepth = 0;
#ifdef ENABLE_WALLET
            for (CWallet* pwallet : vpwallets) {
                LOCK(pwallet->cs_wallet);
                const CWalletTx* wtx = pwallet->GetWalletTx(txid);
                if (wtx)
                    nDepth = wtx->GetDepthInMainChain();
            }
#endif
            info.vTransactions.push_back(std::make_pair(txid, nDepth));
        }
        vDistributions.push_back(info);
    }
    return true;
}

bool PreviewRewardDistribution(const CRewardSnapshot& snapshot, CRewardPreview& preview, std::pair<int, std::string>& error)
{
    LOCK(cs_main);
    preview = CRewardPreview();

    std::vector<OwnerAndAmount> vHolders;
    if (!GetSnapshotHolders(snapshot.strOwnershipAsset, snapshot.nHeight, vHolders, error))
        return false;
    if (!GenerateDistributionList(snapshot, preview.vPayments)) {
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("There is nobody to pay: all holders are excluded, or the asset doesn't exist"));
        return false;
    }

    std::map<std::string, CAmount> mapHoldings;
    const std::set<std::string> setExceptions = GetExceptionAddresses(snapshot);
    for (const OwnerAndAmount& holder : vHolders) {
        mapHoldings[holder.address] = holder.amount;
        if (setExceptions.count(holder.address) || GetParams().IsBurnAddress(holder.address))
            preview.nExcluded++;
    }
    for (const std::string& address : setExceptions) {
        if (!address.empty() && !mapHoldings.count(address))
            preview.vUnknown.push_back(address);
    }
    preview.nHolders = vHolders.size();
    for (const OwnerAndAmount& payment : preview.vPayments) {
        preview.vHoldings.push_back(mapHoldings[payment.address]);
        preview.nTotal += payment.amount;
    }
    preview.nRemainder = snapshot.nDistributionAmount - preview.nTotal;
    preview.nTransactions = ((int)preview.vPayments.size() + MAX_PAYMENTS_PER_TRANSACTION - 1) / MAX_PAYMENTS_PER_TRANSACTION;
    return true;
}

#ifdef ENABLE_WALLET

//! Marks the wallet transaction that pays one batch of a distribution
static const std::string REWARD_MAP_KEY = "reward_batch";

static std::string RewardMapValue(const uint256& hash, int nBatch)
{
    return strprintf("%s:%d", hash.GetHex(), nBatch);
}

static bool FindRewardTransaction(CWallet* p_wallet, const uint256& hash, int nBatch, uint256& txid)
{
    LOCK(p_wallet->cs_wallet);
    const std::string value = RewardMapValue(hash, nBatch);
    for (const auto& item : p_wallet->mapWallet) {
        auto it = item.second.mapValue.find(REWARD_MAP_KEY);
        if (it != item.second.mapValue.end() && it->second == value) {
            txid = item.first;
            return true;
        }
    }
    return false;
}

void DistributeRewardSnapshot(CWallet * p_wallet, const CRewardSnapshot& p_rewardSnapshot)
{
    if (IsInitialBlockDownload()) {
        LogPrint(BCLog::REWARDS, "Skipping distribution: Syncing Chain!\n");
        return;
    }

    //  Retrieve the asset snapshot entry for the target asset at the specified height
    CAssetSnapshotDBEntry snapshotEntry;

    if (!pAssetSnapshotDb->RetrieveOwnershipSnapshot(p_rewardSnapshot.strOwnershipAsset, p_rewardSnapshot.nHeight, snapshotEntry)) {
        LogPrint(BCLog::REWARDS, "Failed to retrieve ownership snapshot!\n");
        return;
    }

    //  Generate payment transactions and store in the payments DB
    std::vector<OwnerAndAmount> paymentDetails;
    if (!GenerateDistributionList(p_rewardSnapshot, paymentDetails)) {
        LogPrint(BCLog::REWARDS, "Failed to generate payment details!\n");
        return;
    }

    const uint256 hash = p_rewardSnapshot.GetHash();
    CRewardPayer payer;
    if (!pDistributeSnapshotDb->ReadDistributePayer(hash, payer)) {
        LogPrint(BCLog::REWARDS, "Failed to read who pays the distribution!\n");
        return;
    }

    const int nNumberOfTransactions = ((int)paymentDetails.size() + MAX_PAYMENTS_PER_TRANSACTION - 1) / MAX_PAYMENTS_PER_TRANSACTION;
    bool fAllConfirmed = true;
    for (int i = 0; i < nNumberOfTransactions; i++) {
        uint256 txid;
        if (!pDistributeSnapshotDb->GetDistributeTransaction(hash, i, txid) && FindRewardTransaction(p_wallet, hash, i, txid)) {
            // The node stopped after the transaction was sent and before it was recorded
            LogPrint(BCLog::REWARDS, "Found the transaction in the wallet: %s\n", txid.GetHex());
            pDistributeSnapshotDb->AddDistributeTransaction(hash, i, txid);
        }
        if (!txid.IsNull()) {
            auto walletTx = p_wallet->GetWalletTx(txid);
            if (walletTx) {
                int depth = walletTx->GetDepthInMainChain();
                if (depth < 0) {
                    LogPrint(BCLog::REWARDS, "Failed distribution: Tx conflict with another tx: %s: number of block back %d!\n", txid.GetHex(), depth);
                    SetRewardStatus(hash, CRewardSnapshot::STUCK_TX);
                    return;
                } else if (depth == 0) {
                    LogPrint(BCLog::REWARDS, "Tx is in the mempool! %s\n", txid.GetHex());
                    return;
                } else if (depth > 0) {
                    LogPrint(BCLog::REWARDS, "Tx is in a block %s!\n", txid.GetHex());
                    continue;
                }
            } else {
                LogPrint(BCLog::REWARDS, "Failed to get wallet Tx: %s\n", txid.GetHex());
            }
        } else {
            LogPrint(BCLog::REWARDS, "Didn't find transaction in database creating new transaction: %s %s %d %d\n", p_rewardSnapshot.strOwnershipAsset, p_rewardSnapshot.strDistributionAsset, p_rewardSnapshot.nDistributionAmount, i);
            // What was sent can be followed with a locked wallet, but nothing more can be sent
            if (p_wallet->IsLocked()) {
                LogPrint(BCLog::REWARDS, "Skipping distribution: Wallet is locked!\n");
                return;
            }
            // Create a new transaction and database it
            int start = i * MAX_PAYMENTS_PER_TRANSACTION;
            uint256 retTxid;
            if (!BuildTransaction(p_wallet, p_rewardSnapshot, paymentDetails, start, payer.strChangeAddress, retTxid)) {
                LogPrint(BCLog::REWARDS, "Failed to build Tx: distribute: %s, amount: %d\n", p_rewardSnapshot.strDistributionAsset, p_rewardSnapshot.nDistributionAmount);
                return;
            }
            pDistributeSnapshotDb->AddDistributeTransaction(hash, i, retTxid);
            SetRewardStatus(hash, CRewardSnapshot::PROCESSING);
            fAllConfirmed = false;
        }
    }
    if (!fAllConfirmed)
        return;

    SetRewardStatus(hash, CRewardSnapshot::COMPLETE);
    mapRewardSnapshots.erase(hash);
}

//! What a wallet has of an asset and can spend
static CAmount GetWalletAssetBalance(CWallet* pwallet, const std::string& name)
{
    std::map<std::string, std::vector<COutput> > mapOutputs;
    pwallet->AvailableAssets(mapOutputs, true, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 0);

    CAmount nBalance = 0;
    for (const COutput& out : mapOutputs[name]) {
        CAssetOutputEntry data;
        if (GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
            nBalance += data.nAmount;
    }
    return nBalance;
}

//! Creates the transaction that pays the payments from start on, as many as fit. On failure it sets the status of the distribution.
static bool CreateRewardTransaction(
        CWallet* const p_walletPtr, const CRewardSnapshot& p_rewardSnapshot,
        const std::vector<OwnerAndAmount>& p_pendingPayments, const int& start, const std::string& change_address,
        CWalletTx& wtx, CReserveKey& reservekey, CAmount& nFeeRequired, int& nFailStatus, std::string& strError)
{
    const int stop = std::min((int)p_pendingPayments.size(), start + MAX_PAYMENTS_PER_TRANSACTION);
    CAmount totalPaymentAmt = 0;
    for (int i = start; i < stop; i++)
        totalPaymentAmt += p_pendingPayments[i].amount;

    //  Transfer the specified amount of the asset from the source to the target
    CCoinControl ctrl;
    ctrl.destChange = DecodeDestination(change_address);
    ctrl.assetDestChange = DecodeDestination(change_address);

    //  Handle payouts using RVN differently from those using an asset
    if (p_rewardSnapshot.strDistributionAsset == "RVN") {
        std::vector<CRecipient> vDestinations;
        for (int i = start; i < stop; i++) {
            // Parse Raven address (already validated during ownership snapshot creation)
            vDestinations.push_back({GetScriptForDestination(DecodeDestination(p_pendingPayments[i].address)), p_pendingPayments[i].amount, false});
        }

        //  Verify funds
        const CAmount curBalance = p_walletPtr->GetBalance();
        if (totalPaymentAmt > curBalance) {
            nFailStatus = CRewardSnapshot::LOW_FUNDS;
            strError = strprintf("Insufficient funds: total payment %s > available balance %s", FormatMoney(totalPaymentAmt), FormatMoney(curBalance));
            return false;
        }

        int nChangePosRet = -1;
        if (!p_walletPtr->CreateTransaction(vDestinations, wtx, reservekey, nFeeRequired, nChangePosRet, strError, ctrl)) {
            if (totalPaymentAmt + nFeeRequired > curBalance) {
                nFailStatus = CRewardSnapshot::NOT_ENOUGH_FEE;
                strError = strprintf("Error: This transaction requires a transaction fee of at least %s",
                                     FormatMoney(nFeeRequired));
            } else {
                nFailStatus = CRewardSnapshot::FAILED_CREATE_TRANSACTION;
            }
            return false;
        }
        return true;
    }

    std::vector< std::pair<CAssetTransfer, std::string> > vDestinations;
    for (int i = start; i < stop; i++) {
        vDestinations.emplace_back(std::make_pair(
                CAssetTransfer(p_rewardSnapshot.strDistributionAsset, p_pendingPayments[i].amount, DecodeAssetData(""), 0), p_pendingPayments[i].address));
    }

    const CAmount totalAssetBalance = GetWalletAssetBalance(p_walletPtr, p_rewardSnapshot.strDistributionAsset);
    if (totalPaymentAmt > totalAssetBalance) {
        nFailStatus = CRewardSnapshot::LOW_REWARDS;
        strError = strprintf("Insufficient asset funds: total payment %s > available balance %s", FormatMoney(totalPaymentAmt), FormatMoney(totalAssetBalance));
        return false;
    }

    // Create the Transaction (this also verifies dest address)
    std::pair<int, std::string> error;
    if (!CreateTransferAssetTransaction(p_walletPtr, ctrl, vDestinations, "", error, wtx, reservekey, nFeeRequired)) {
        nFailStatus = CRewardSnapshot::FAILED_CREATE_TRANSACTION;
        strError = error.second;
        return false;
    }
    return true;
}

bool BuildTransaction(
        CWallet * const p_walletPtr, const CRewardSnapshot& p_rewardSnapshot,
        const std::vector<OwnerAndAmount> & p_pendingPayments,const int& start,
        std::string& change_address, uint256& retTxid)
{
    const uint256 rewardSnapshotHash = p_rewardSnapshot.GetHash();

    LogPrint(BCLog::REWARDS, "Generating transactions for payments...\n");

    if (p_rewardSnapshot.strDistributionAsset == "RVN" && p_walletPtr->GetBroadcastTransactions() && !g_connman) {
        SetRewardStatus(rewardSnapshotHash, CRewardSnapshot::NETWORK_ERROR);
        LogPrint(BCLog::REWARDS, "Error: Peer-to-peer functionality missing or disabled\n");
        return false;
    }

    CWalletTx wtx;
    CReserveKey reservekey(p_walletPtr);
    CAmount nFeeRequired = 0;
    int nFailStatus = CRewardSnapshot::REWARD_ERROR;
    std::string strError;
    if (!CreateRewardTransaction(p_walletPtr, p_rewardSnapshot, p_pendingPayments, start, change_address, wtx, reservekey, nFeeRequired, nFailStatus, strError)) {
        SetRewardStatus(rewardSnapshotHash, nFailStatus);
        LogPrint(BCLog::REWARDS, "%s\n", strError);
        return false;
    }

    // Written to the wallet together with the transaction, see FindRewardTransaction()
    wtx.mapValue[REWARD_MAP_KEY] = RewardMapValue(rewardSnapshotHash, start / MAX_PAYMENTS_PER_TRANSACTION);
    CValidationState state;
    if (!p_walletPtr->CommitTransaction(wtx, reservekey, g_connman.get(), state)) {
        SetRewardStatus(rewardSnapshotHash, CRewardSnapshot::FAILED_COMMIT_TRANSACTION);
        LogPrint(BCLog::REWARDS, "%s\n", state.GetRejectReason());
        return false;
    }

    retTxid = wtx.GetHash();
    LogPrint(BCLog::REWARDS, "Transaction generation succeeded : %s\n", retTxid.GetHex());

    return true;
}

bool CheckRewardDistribution(CWallet* pwallet, const CRewardSnapshot& snapshot, const std::string& strChangeAddress, std::pair<int, std::string>& error)
{
    LOCK2(cs_main, pwallet->cs_wallet);

    if (!strChangeAddress.empty() && !IsValidDestinationString(strChangeAddress)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, std::string("Invalid change address: Use a valid RVN address"));
        return false;
    }

    if (!IsSnapshotAsset(snapshot.strOwnershipAsset, "asset_name", error))
        return false;

    if ((int)snapshot.nHeight > chainActive.Height()) {
        error = std::make_pair(RPC_INVALID_PARAMETER, std::string("Invalid snapshot_height: block height should be less than or equal to the current active chain height"));
        return false;
    }

    if (snapshot.strDistributionAsset != "RVN") {
        if (!IsSnapshotAsset(snapshot.strDistributionAsset, "distribution_asset_name", error))
            return false;
        if (GetWalletAssetBalance(pwallet, snapshot.strDistributionAsset + OWNER_TAG) <= 0) {
            error = std::make_pair(RPC_INVALID_REQUEST, std::string("Wallet doesn't have the ownership token(!) for the distribution asset"));
            return false;
        }
    }

    if (chainActive.Height() < GetRewardHeight(snapshot.nHeight)) {
        error = std::make_pair(RPC_INVALID_REQUEST, strprintf(
                "For security of the rewards payout, it is recommended to wait until chain is %d blocks ahead of the snapshot height. You can change this with the -minrewardheight option.", GetRewardHeight(0)));
        return false;
    }

    if (!CheckSnapshotDatabases(error))
        return false;

    CNewAsset asset;
    if (!passets->GetAssetMetaDataIfExists(snapshot.strOwnershipAsset, asset)) {
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("The asset hasn't been created: ") + snapshot.strOwnershipAsset);
        return false;
    }

    if (!pSnapshotRequestDb->ContainsSnapshotRequest(snapshot.strOwnershipAsset, snapshot.nHeight)) {
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("Snapshot request not found"));
        return false;
    }
    return true;
}

bool EstimateRewardFee(CWallet* pwallet, const CRewardSnapshot& snapshot, const std::string& strChangeAddress, CAmount& nFee, std::pair<int, std::string>& error)
{
    LOCK2(cs_main, pwallet->cs_wallet);

    CRewardPreview preview;
    if (!PreviewRewardDistribution(snapshot, preview, error))
        return false;

    // All payments have to be covered, not only those of the first transaction
    const bool fCoins = snapshot.strDistributionAsset == "RVN";
    const CAmount nAvailable = fCoins ? pwallet->GetBalance() : GetWalletAssetBalance(pwallet, snapshot.strDistributionAsset);
    if (preview.nTotal > nAvailable) {
        error = std::make_pair(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds: the payments are %s, the available balance is %s", FormatMoney(preview.nTotal), FormatMoney(nAvailable)));
        return false;
    }

    CWalletTx wtx;
    CReserveKey reservekey(pwallet);
    CAmount nFirstFee = 0;
    int nFailStatus;
    std::string strError;
    if (!CreateRewardTransaction(pwallet, snapshot, preview.vPayments, 0, strChangeAddress, wtx, reservekey, nFirstFee, nFailStatus, strError)) {
        error = std::make_pair(RPC_WALLET_ERROR, strError);
        return false;
    }

    const size_t nFirst = std::min<size_t>(preview.vPayments.size(), MAX_PAYMENTS_PER_TRANSACTION);
    nFee = nFirst == preview.vPayments.size() ? nFirstFee : nFirstFee / (CAmount)nFirst * (CAmount)preview.vPayments.size();
    if (fCoins && preview.nTotal + nFee > nAvailable) {
        error = std::make_pair(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds: the payments are %s, the fee is about %s, the available balance is %s", FormatMoney(preview.nTotal), FormatMoney(nFee), FormatMoney(nAvailable)));
        return false;
    }
    return true;
}

bool StartRewardDistribution(CWallet* pwallet, CRewardSnapshot& snapshot, const std::string& strChangeAddress, std::pair<int, std::string>& error)
{
    LOCK2(cs_main, pwallet->cs_wallet);

    if (!CheckRewardDistribution(pwallet, snapshot, strChangeAddress, error))
        return false;

    if (!AddDistributeRewardSnapshot(snapshot, CRewardPayer(pwallet->GetName(), strChangeAddress))) {
        error = std::make_pair(RPC_INVALID_REQUEST, std::string("Distribution of reward has already be created. You must remove the distribution before creating another one"));
        return false;
    }

    // Trigger the distribution
    DistributeRewardSnapshot(pwallet, snapshot);
    return true;
}

void CheckRewardDistributions()
{
    // A distribution leaves the map when it is complete
    const std::map<uint256, CRewardSnapshot> snapshots = mapRewardSnapshots;
    for (const auto& item : snapshots) {
        CRewardPayer payer;
        if (!pDistributeSnapshotDb->ReadDistributePayer(item.first, payer))
            continue;
        for (CWallet* wallet : vpwallets) {
            if (wallet->GetName() == payer.strWallet)
                DistributeRewardSnapshot(wallet, item.second);
        }
    }
}

#endif //ENABLE_WALLET
