// Copyright (c) 2019-2020 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/assets.h"
#include "assets/assetdb.h"
#include "assets/messages.h"
#include <map>
#include "tinyformat.h"

#include <boost/algorithm/string.hpp>

#include "amount.h"
#include "base58.h"
#include "chain.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "httpserver.h"
#include "validation.h"
#include "net.h"
#include "policy/feerate.h"
#include "policy/fees.h"
#include "policy/policy.h"
#include "policy/rbf.h"
#include "rpc/mining.h"
#include "rpc/safemode.h"
#include "rpc/server.h"
#include "script/sign.h"
#include "timedata.h"
#include "util.h"
#include "utilmoneystr.h"
#include "wallet/coincontrol.h"
#include "wallet/feebumper.h"
#include "wallet/wallet.h"
#include "wallet/walletdb.h"
#include "assets/snapshotrequestdb.h"
#include "assets/assetsnapshotdb.h"

#ifdef ENABLE_WALLET

////  Collect information about transactions that are pending commit
//struct PendingTransaction
//{
//    std::string id;
//    std::shared_ptr<CWalletTx> ptr;
//    std::shared_ptr<CReserveKey> reserveKey;
//    std::shared_ptr<UniValue> result;
//    CAmount fee;
//    CAmount totalAmt;
//    std::vector<OwnerAndAmount> payments;
//
//    PendingTransaction(
//        const std::string & p_txnID,
//        std::shared_ptr<CWalletTx> p_txnPtr,
//        std::shared_ptr<CReserveKey> p_reserveKey,
//        std::shared_ptr<UniValue> p_result,
//        CAmount p_txnFee,
//        CAmount p_txnAmount,
//        std::vector<OwnerAndAmount> & p_payments
//    )
//    {
//        id = p_txnID;
//        ptr = p_txnPtr;
//        reserveKey = p_reserveKey;
//        result = p_result;
//        fee = p_txnFee;
//        totalAmt = p_txnAmount;
//        payments = std::move(p_payments);
//    }
//};

UniValue requestsnapshot(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() < 2)
        throw std::runtime_error(
                "requestsnapshot \"asset_name\" block_height\n"
                "\nSchedules a snapshot of the specified asset at the specified block height.\n"

                "\nArguments:\n"
                "1. \"asset_name\"              (string, required) The asset name for which the snapshot will be taken\n"
                "2. \"block_height\"            (number, required) The block height at which the snapshot will be taken\n"

                "\nResult:\n"
                "{\n"
                "  request_status: \"Added\",\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("requestsnapshot", "\"TRONCO\" 12345")
                + HelpExampleRpc("requestsnapshot", "\"PHATSTACKS\" 34987")
        );

    if (!fAssetIndex) {
        throw JSONRPCError(RPC_MISC_ERROR, "This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur");
    }

    //  Extract parameters
    std::string asset_name = request.params[0].get_str();
    int block_height = request.params[1].get_int();

    std::pair<int, std::string> error;
    if (!RequestSnapshot(asset_name, block_height, error))
        throw JSONRPCError(error.first, error.second);

    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("request_status", "Added"));
    return obj;
}

UniValue getsnapshotrequest(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() < 2)
        throw std::runtime_error(
                "getsnapshotrequest \"asset_name\" block_height\n"
                "\nRetrieves the specified snapshot request details.\n"

                "\nArguments:\n"
                "1. \"asset_name\"              (string, required) The asset name for which the snapshot will be taken\n"
                "2. \"block_height\"            (number, required) The block height at which the snapshot will be taken\n"

                "\nResult:\n"
                "{\n"
                "  asset_name: (string),\n"
                "  block_height: (number),\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("getsnapshotrequest", "\"TRONCO\" 12345")
                + HelpExampleRpc("getsnapshotrequest", "\"PHATSTACKS\" 34987")
        );

    if (!fAssetIndex) {
        throw JSONRPCError(RPC_MISC_ERROR, "This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur");
    }

    //  Extract parameters
    std::string asset_name = request.params[0].get_str();
    int block_height = request.params[1].get_int();

    if (!pSnapshotRequestDb)
        throw JSONRPCError(RPC_DATABASE_ERROR, std::string("Snapshot Request database is not setup. Please restart wallet to try again"));

    //  Retrieve the specified snapshot request
    CSnapshotRequestDBEntry snapshotRequest;

    if (pSnapshotRequestDb->RetrieveSnapshotRequest(asset_name, block_height, snapshotRequest)) {
        UniValue obj(UniValue::VOBJ);

        obj.push_back(Pair("asset_name", snapshotRequest.assetName));
        obj.push_back(Pair("block_height", snapshotRequest.heightForSnapshot));

        return obj;
    }
    else {
       LogPrint(BCLog::REWARDS, "Failed to retrieve specified snapshot request for asset '%s' at height %d!\n",
            asset_name.c_str(), block_height);
    }

    throw JSONRPCError(RPC_MISC_ERROR, std::string("Failed to retrieve specified snapshot request"));
}

UniValue listsnapshotrequests(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() > 2)
        throw std::runtime_error(
                "listsnapshotrequests [\"asset_name\" [block_height]]\n"
                "\nList snapshot request details.\n"

                "\nArguments:\n"
                "1. \"asset_name\"    (string, optional, default=\"\") List only requests for a specific asset (\"\" for all)\n"
                "2. block_height      (number, optional, default=0) List only requests for a particular block height (0 for all)\n"

                "\nResult:\n"
                "[\n"
                "  {\n"
                "    asset_name: (string),\n"
                "    block_height: (number)\n"
                "  }\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listsnapshotrequests", "")
                + HelpExampleRpc("listsnapshotrequests", "\"TRONCO\" 345333")
        );

    if (!fAssetIndex)
        throw JSONRPCError(RPC_MISC_ERROR, "This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur");

    //  Extract parameters
    std::string asset_name = "";
    int block_height = 0;
    if (request.params.size() > 0)
        asset_name = request.params[0].get_str();
    if (request.params.size() > 1)
        block_height = request.params[1].get_int();

    if (!pSnapshotRequestDb)
        throw JSONRPCError(RPC_DATABASE_ERROR, std::string("Snapshot Request database is not setup. Please restart wallet to try again"));

    UniValue result(UniValue::VARR);
    std::set<CSnapshotRequestDBEntry> entries;
    if (pSnapshotRequestDb->RetrieveSnapshotRequestsForHeight(asset_name, block_height, entries)) {
        for (auto const &entry : entries) {
            UniValue item(UniValue::VOBJ);
            item.push_back(Pair("asset_name", entry.assetName));
            item.push_back(Pair("block_height", entry.heightForSnapshot));
            result.push_back(item);
        }
        return result;
    }
    else {
        LogPrint(BCLog::REWARDS, "Failed to cancel specified snapshot request for asset '%s' at height %d!\n",
                 asset_name.c_str(), block_height);
    }

    return NullUniValue;
}

UniValue cancelsnapshotrequest(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() < 2)
        throw std::runtime_error(
                "cancelsnapshotrequest \"asset_name\" block_height\n"
                "\nCancels the specified snapshot request.\n"

                "\nArguments:\n"
                "1. \"asset_name\"              (string, required) The asset name for which the snapshot will be taken\n"
                "2. \"block_height\"            (number, required) The block height at which the snapshot will be taken\n"

                "\nResult:\n"
                "{\n"
                "  request_status: (string),\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("cancelsnapshotrequest", "\"TRONCO\" 12345")
                + HelpExampleRpc("cancelsnapshotrequest", "\"PHATSTACKS\" 34987")
        );

    if (!fAssetIndex) {
        throw JSONRPCError(RPC_MISC_ERROR, "This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur");
    }

    //  Extract parameters
    std::string asset_name = request.params[0].get_str();
    int block_height = request.params[1].get_int();

    std::pair<int, std::string> error;
    if (!CancelSnapshotRequest(asset_name, block_height, error))
        throw JSONRPCError(error.first, error.second);

    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("request_status", "Removed"));
    return obj;
}

UniValue distributereward(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() < 4 || request.params.size() > 7)
        throw std::runtime_error(
                "distributereward \"asset_name\" snapshot_height \"distribution_asset_name\" gross_distribution_amount ( \"exception_addresses\" ) ( \"change_address\" ) ( dry_run )\n"
                "\nSplits the specified amount of the distribution asset to all owners of asset_name that are not in the optional exclusion_addresses\n"

                "\nArguments:\n"
                "1. \"asset_name\"                 (string, required) The reward will be distributed all owners of this asset\n"
                "2. \"snapshot_height\"            (number, required) The block height of the ownership snapshot\n"
                "3. \"distribution_asset_name\"    (string, required) The name of the asset that will be distributed, or RVN\n"
                "4. \"gross_distribution_amount\"  (number, required) The amount of the distribution asset that will be split amongst all owners\n"
                "5. \"exception_addresses\"        (string, optional) Ownership addresses that should be excluded\n"
                "6. \"change_address\"             (string, optional) If the rewards can't be fully distributed. The change will be sent to this address\n"
                "7. \"dry_run\"                    (boolean, optional, default=false) Only show what would be paid, nothing is sent or stored\n"

                "\nResult (with dry_run):\n"
                "{\n"
                "  \"payments\": [                (array) Exactly what would be paid\n"
                "    { \"address\": \"address\", \"holds\": n, \"amount\": n }, ...\n"
                "  ],\n"
                "  \"holders\": n,                (number) Addresses in the snapshot\n"
                "  \"excluded\": n,               (number) Excluded and burn addresses\n"
                "  \"unknown_exceptions\": [...], (array) Exception addresses that hold nothing\n"
                "  \"total\": n,                  (number) Sum of the payments\n"
                "  \"remainder\": n,              (number) What would not be paid, because the shares are rounded down\n"
                "  \"transactions\": n            (number) The number of transactions\n"
                "}\n"
                "\nResult:\n"
                "{\n"
                "  error_txn_gen_failed: (string),\n"
                "  error_nsf: (string),\n"
                "  error_rejects: (string),\n"
                "  error_db_update: (string),\n"
                "  batch_results: [\n"
                "    {\n"
                "      transaction_id: (string),\n"
                "      error_txn_rejected: (string),\n"
                "      total_amount: (number),\n"
                "      fee: (number),\n"
                "      expected_count: (number),\n"
                "      actual_count: (number),\n"
                "    }\n"
                "  ]\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("distributereward", "\"TRONCO\" 12345 \"RVN\" 1000")
                + HelpExampleCli("distributereward", "\"PHATSTACKS\" 12345 \"DIVIDENDS\" 1000 \"mwN7xC3yomYdvJuVXkVC7ymY9wNBjWNduD,n4Rf18edydDaRBh7t6gHUbuByLbWEoWUTg\"")
                + HelpExampleRpc("distributereward", "\"TRONCO\" 34987 \"DIVIDENDS\" 100000")
                + HelpExampleRpc("distributereward", "\"PHATSTACKS\" 34987 \"RVN\" 100000 \"mwN7xC3yomYdvJuVXkVC7ymY9wNBjWNduD,n4Rf18edydDaRBh7t6gHUbuByLbWEoWUTg\"")
        );

    if (!fAssetIndex) {
        throw JSONRPCError(RPC_MISC_ERROR, "This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur");
    }

    //  Figure out which wallet to use
    CWallet * const walletPtr = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(walletPtr, request.fHelp)) {
        UniValue ret(UniValue::VSTR);
        ret.push_back("Rewards system requires a wallet.");
        return ret;
    }

    ObserveSafeMode();
    LOCK2(cs_main, walletPtr->cs_wallet);

    const bool dry_run = !request.params[6].isNull() && request.params[6].get_bool();
    if (!dry_run)
        EnsureWalletIsUnlocked(walletPtr);

    //  Extract parameters
    std::string asset_name(request.params[0].get_str());
    int snapshot_height = request.params[1].get_int();
    std::string distribution_asset_name(request.params[2].get_str());
    CAmount distribution_amount = AmountFromValue(request.params[3], (distribution_asset_name == "RVN"));
    std::string exception_addresses;
    if (!request.params[4].isNull())
        exception_addresses = request.params[4].get_str();

    std::string change_address = "";
    if (!request.params[5].isNull())
        change_address = request.params[5].get_str();

    CRewardSnapshot distribRewardSnapshotData(asset_name, distribution_asset_name, exception_addresses, distribution_amount, snapshot_height);
    std::pair<int, std::string> error;
    if (dry_run) {
        CRewardPreview preview;
        if (!CheckRewardDistribution(walletPtr, distribRewardSnapshotData, change_address, error) ||
            !PreviewRewardDistribution(distribRewardSnapshotData, preview, error))
            throw JSONRPCError(error.first, error.second);

        UniValue payments(UniValue::VARR);
        for (size_t i = 0; i < preview.vPayments.size(); i++) {
            UniValue payment(UniValue::VOBJ);
            payment.push_back(Pair("address", preview.vPayments[i].address));
            payment.push_back(Pair("holds", ValueFromAmount(preview.vHoldings[i])));
            payment.push_back(Pair("amount", ValueFromAmount(preview.vPayments[i].amount)));
            payments.push_back(payment);
        }
        UniValue unknown(UniValue::VARR);
        for (const std::string& address : preview.vUnknown)
            unknown.push_back(address);
        UniValue result(UniValue::VOBJ);
        result.push_back(Pair("payments", payments));
        result.push_back(Pair("holders", (uint64_t)preview.nHolders));
        result.push_back(Pair("excluded", (uint64_t)preview.nExcluded));
        result.push_back(Pair("unknown_exceptions", unknown));
        result.push_back(Pair("total", ValueFromAmount(preview.nTotal)));
        result.push_back(Pair("remainder", ValueFromAmount(preview.nRemainder)));
        result.push_back(Pair("transactions", preview.nTransactions));
        return result;
    }

    if (!StartRewardDistribution(walletPtr, distribRewardSnapshotData, change_address, error))
        throw JSONRPCError(error.first, error.second);

    return "Created reward distribution";
}

UniValue getdistributestatus(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() < 4)
        throw std::runtime_error(
                "getdistributestatus \"asset_name\" snapshot_height \"distribution_asset_name\" gross_distribution_amount ( \"exception_addresses\" )\n"
                "\nGive information about the status of the distribution\n"

                "\nArguments:\n"
                "1. \"asset_name\"                 (string, required) The reward will be distributed all owners of this asset\n"
                "2. \"snapshot_height\"            (number, required) The block height of the ownership snapshot\n"
                "3. \"distribution_asset_name\"    (string, required) The name of the asset that will be distributed, or RVN\n"
                "4. \"gross_distribution_amount\"  (number, required) The amount of the distribution asset that will be split amongst all owners\n"
                "5. \"exception_addresses\"        (string, optional) Ownership addresses that should be excluded\n"

                "\nResult:\n"
                "{\n"
                "  \"asset_name\": \"name\",                (string) the asset whose holders are paid\n"
                "  \"snapshot_height\": n,                 (numeric) the snapshot height\n"
                "  \"distribution_asset_name\": \"name\",   (string) what is paid\n"
                "  \"gross_distribution_amount\": n,       (numeric) the amount that is divided\n"
                "  \"status\": n,                          (numeric) 0 error, 1 under way, 2 complete, 3 low funds, 4 not enough for the fee,\n"
                "                                         5 not enough of the asset, 6 stuck transaction, 7 network error,\n"
                "                                         8 transaction not created, 9 transaction not committed\n"
                "  \"transactions\": [\"txid\", ...]         (array) what was sent\n"
                "  \"Asset Name\", \"Height\", \"Distribution Name\", \"Distribution Amount\", \"Status\", \"Transactions\":\n"
                "                                         the same values under the names of earlier versions (Height as a string);\n"
                "                                         deprecated, to be removed in the next release\n"
                "}\n"
                "An unknown distribution is an error (code -32600, \"Distribution not found\").\n"

                "\nExamples:\n"
                + HelpExampleCli("getdistributestatus", "\"TRONCO\" 12345 \"RVN\" 1000")
                + HelpExampleCli("getdistributestatus", "\"PHATSTACKS\" 12345 \"DIVIDENDS\" 1000 \"mwN7xC3yomYdvJuVXkVC7ymY9wNBjWNduD,n4Rf18edydDaRBh7t6gHUbuByLbWEoWUTg\"")
                + HelpExampleRpc("getdistributestatus", "\"TRONCO\", 34987, \"DIVIDENDS\", 100000")
                + HelpExampleRpc("getdistributestatus", "\"PHATSTACKS\", 34987, \"RVN\", 100000, \"mwN7xC3yomYdvJuVXkVC7ymY9wNBjWNduD,n4Rf18edydDaRBh7t6gHUbuByLbWEoWUTg\"")
        );

    if (!fAssetIndex) {
        throw JSONRPCError(RPC_MISC_ERROR, "This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur");
    }

    ObserveSafeMode();

    //  Extract parameters
    std::string asset_name(request.params[0].get_str());
    int snapshot_height = request.params[1].get_int();
    std::string distribution_asset_name(request.params[2].get_str());
    CAmount distribution_amount = AmountFromValue(request.params[3], (distribution_asset_name == "RVN"));
    std::string exception_addresses;
    if (request.params.size() > 4) {
        exception_addresses = request.params[4].get_str();

        //LogPrint(BCLog::REWARDS, "Excluding \"%s\"\n", exception_addresses.c_str());
    }

    if (!pDistributeSnapshotDb)
        throw JSONRPCError(RPC_INVALID_REQUEST, std::string("Snapshot request database is not setup.  Please restart wallet to try again"));

    CRewardSnapshot distribRewardSnapshotData(asset_name, distribution_asset_name, exception_addresses, distribution_amount, snapshot_height);
    auto hash = distribRewardSnapshotData.GetHash();

    CRewardSnapshot temp;
    if (!pDistributeSnapshotDb->RetrieveDistributeSnapshotRequest(hash, temp))
        throw JSONRPCError(RPC_INVALID_REQUEST, std::string("Distribution not found"));

    UniValue responseObj(UniValue::VOBJ);

    UniValue txids(UniValue::VARR);
    uint256 txid;
    for (int i = 0; pDistributeSnapshotDb->GetDistributeTransaction(hash, i, txid); i++)
        txids.push_back(txid.GetHex());

    responseObj.push_back(std::make_pair("asset_name", temp.strOwnershipAsset));
    responseObj.push_back(std::make_pair("snapshot_height", (int)temp.nHeight));
    responseObj.push_back(std::make_pair("distribution_asset_name", temp.strDistributionAsset));
    responseObj.push_back(std::make_pair("gross_distribution_amount", ValueFromAmount(temp.nDistributionAmount)));
    responseObj.push_back(std::make_pair("status", (int)temp.nStatus));
    responseObj.push_back(std::make_pair("transactions", txids));

    // The names of earlier versions, deprecated: to be removed in the next release
    responseObj.push_back(std::make_pair("Asset Name", temp.strOwnershipAsset));
    responseObj.push_back(std::make_pair("Height", std::to_string(temp.nHeight)));
    responseObj.push_back(std::make_pair("Distribution Name", temp.strDistributionAsset));
    responseObj.push_back(std::make_pair("Distribution Amount", ValueFromAmount(temp.nDistributionAmount)));
    responseObj.push_back(std::make_pair("Status", (int)temp.nStatus));
    responseObj.push_back(std::make_pair("Transactions", txids));

    return responseObj;
}

UniValue listdistributions(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() > 0)
        throw std::runtime_error(
                "listdistributions\n"
                "\nLists the reward distributions that were asked for, with what was sent.\n"

                "\nResult:\n"
                "[\n"
                "  {\n"
                "    \"asset_name\": \"name\",              (string) The asset whose holders are paid\n"
                "    \"snapshot_height\": n,               (number) The height of the snapshot\n"
                "    \"distribution_asset_name\": \"name\", (string) What is paid\n"
                "    \"gross_distribution_amount\": n,     (number) The amount that is divided\n"
                "    \"exception_addresses\": \"list\",     (string) The addresses that get nothing\n"
                "    \"change_address\": \"address\",       (string) Where the change goes\n"
                "    \"wallet\": \"name\",                  (string) The wallet that pays\n"
                "    \"status\": n,                        (number) 1 under way, 2 complete, others: see getdistributestatus\n"
                "    \"active\": true|false,               (boolean) Whether it goes on with the next block\n"
                "    \"transactions\": [                   (array) What was sent\n"
                "      { \"txid\": \"txid\", \"confirmations\": n }, ...\n"
                "    ]\n"
                "  }, ...\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listdistributions", "")
                + HelpExampleRpc("listdistributions", "")
        );

    ObserveSafeMode();

    std::vector<CRewardInfo> vDistributions;
    std::pair<int, std::string> error;
    if (!ListRewardDistributions(vDistributions, error))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    for (const CRewardInfo& info : vDistributions) {
        UniValue transactions(UniValue::VARR);
        for (const auto& item : info.vTransactions) {
            UniValue transaction(UniValue::VOBJ);
            transaction.push_back(Pair("txid", item.first.GetHex()));
            transaction.push_back(Pair("confirmations", item.second));
            transactions.push_back(transaction);
        }
        UniValue obj(UniValue::VOBJ);
        obj.push_back(Pair("asset_name", info.snapshot.strOwnershipAsset));
        obj.push_back(Pair("snapshot_height", (int)info.snapshot.nHeight));
        obj.push_back(Pair("distribution_asset_name", info.snapshot.strDistributionAsset));
        obj.push_back(Pair("gross_distribution_amount", ValueFromAmount(info.snapshot.nDistributionAmount)));
        obj.push_back(Pair("exception_addresses", info.snapshot.strExceptionAddresses));
        obj.push_back(Pair("change_address", info.payer.strChangeAddress));
        obj.push_back(Pair("wallet", info.payer.strWallet));
        obj.push_back(Pair("status", info.snapshot.nStatus));
        obj.push_back(Pair("active", info.fActive));
        obj.push_back(Pair("transactions", transactions));
        result.push_back(obj);
    }
    return result;
}

UniValue canceldistribution(const JSONRPCRequest& request) {
    if (request.fHelp || request.params.size() < 4 || request.params.size() > 5)
        throw std::runtime_error(
                "canceldistribution \"asset_name\" snapshot_height \"distribution_asset_name\" gross_distribution_amount ( \"exception_addresses\" )\n"
                "\nStops a reward distribution that is not complete, so that it is not tried again with every block.\n"
                "Payments that were sent can't be taken back. They stay known: calling distributereward with the same\n"
                "arguments later only sends what was not sent.\n"

                "\nArguments:\n"
                "1. \"asset_name\"                 (string, required) The reward would be distributed all owners of this asset\n"
                "2. \"snapshot_height\"            (number, required) The block height of the ownership snapshot\n"
                "3. \"distribution_asset_name\"    (string, required) The name of the asset that would be distributed, or RVN\n"
                "4. \"gross_distribution_amount\"  (number, required) The amount of the distribution asset that would be split amongst all owners\n"
                "5. \"exception_addresses\"        (string, optional) Ownership addresses that are excluded\n"

                "\nResult:\n"
                "{\n"
                "  \"cancelled\": true,             (boolean) The distribution was stopped\n"
                "  \"transactions\": [\"txid\",...]  (array) The payments that were sent before\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("canceldistribution", "\"TRONCO\" 12345 \"RVN\" 1000")
                + HelpExampleRpc("canceldistribution", "\"TRONCO\", 34987, \"DIVIDENDS\", 100000")
        );

    ObserveSafeMode();
    LOCK(cs_main);

    const std::string distribution_asset_name = request.params[2].get_str();
    const CRewardSnapshot snapshot(request.params[0].get_str(), distribution_asset_name,
                                   request.params[4].isNull() ? "" : request.params[4].get_str(),
                                   AmountFromValue(request.params[3], distribution_asset_name == "RVN"),
                                   request.params[1].get_int());
    const uint256 hash = snapshot.GetHash();

    if (!pDistributeSnapshotDb)
        throw JSONRPCError(RPC_INVALID_REQUEST, std::string("Snapshot request database is not setup.  Please restart wallet to try again"));

    CRewardSnapshot stored;
    if (!pDistributeSnapshotDb->RetrieveDistributeSnapshotRequest(hash, stored))
        throw JSONRPCError(RPC_INVALID_REQUEST, std::string("Distribution not found"));
    if (stored.nStatus == CRewardSnapshot::COMPLETE)
        throw JSONRPCError(RPC_INVALID_REQUEST, std::string("The distribution is complete"));
    if (!CancelDistributeRewardSnapshot(hash))
        throw JSONRPCError(RPC_DATABASE_ERROR, std::string("Failed to remove the distribution"));

    UniValue txids(UniValue::VARR);
    uint256 txid;
    for (int i = 0; pDistributeSnapshotDb->GetDistributeTransaction(hash, i, txid); i++)
        txids.push_back(txid.GetHex());

    UniValue result(UniValue::VOBJ);
    result.push_back(std::make_pair("cancelled", true));
    result.push_back(std::make_pair("transactions", txids));
    return result;
}
#endif



static const CRPCCommand commands[] =
    {           //  category    name                          actor (function)             argNames
                //  ----------- ------------------------      -----------------------      ----------
#ifdef ENABLE_WALLET
            {   "rewards",      "requestsnapshot",            &requestsnapshot,            {"asset_name", "block_height"}},
            {   "rewards",      "getsnapshotrequest",         &getsnapshotrequest,         {"asset_name", "block_height"}},
            {   "rewards",      "listsnapshotrequests",         &listsnapshotrequests,         {"asset_name", "block_height"}},
            {   "rewards",      "cancelsnapshotrequest",      &cancelsnapshotrequest,      {"asset_name", "block_height"}},
            {   "rewards",      "distributereward",           &distributereward,           {"asset_name", "snapshot_height", "distribution_asset_name", "gross_distribution_amount", "exception_addresses", "change_address", "dry_run"}},
            {   "rewards",      "getdistributestatus",        &getdistributestatus,            {"asset_name", "snapshot_height|block_height", "distribution_asset_name", "gross_distribution_amount", "exception_addresses"}},
            {   "rewards",      "listdistributions",          &listdistributions,          {}},
            {   "rewards",      "canceldistribution",         &canceldistribution,         {"asset_name", "snapshot_height", "distribution_asset_name", "gross_distribution_amount", "exception_addresses"}}
    #endif
    };

void RegisterRewardsRPCCommands(CRPCTable &t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}


