// Copyright (c) 2010 Satoshi Nakamoto
// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "rpc/client.h"
#include "rpc/protocol.h"
#include "util.h"

#include <set>
#include <stdint.h>

#include <univalue.h>

class CRPCConvertParam
{
public:
    std::string methodName; //!< method whose params want conversion
    int paramIdx;           //!< 0-based idx of param to convert
    std::string paramName;  //!< parameter name
};

/**
 * Specify a (method, idx, name) here if the argument is a non-string RPC
 * argument and needs to be converted from JSON.
 *
 * @note Parameter indexes start from 0.
 */
static const CRPCConvertParam vRPCConvertParams[] =
{
    { "createoffer", 0, "give" },
    { "createoffer", 1, "want" },
    { "createoffer", 2, "options" },
    { "takeoffer", 1, "options" },
    { "listoffers", 0, "include_closed" },
    { "canceloffer", 1, "options" },
    { "createhtlc", 0, "options" },
    { "claimhtlc", 3, "options" },
    { "refundhtlc", 2, "options" },
    { "issue", 1, "qty" },
    { "issue", 4, "units" },
    { "issue", 5, "reissuable" },
    { "issue", 6, "has_ipfs" },
    { "issue", 9, "options" },
    { "issuerestrictedasset", 1, "qty" },
    { "issuerestrictedasset", 5, "units" },
    { "issuerestrictedasset", 6, "reissuable" },
    { "issuerestrictedasset", 7, "has_ipfs" },
    { "issuerestrictedasset", 10, "options" },
    { "issuequalifierasset", 1,  "qty"},
    { "issuequalifierasset", 4, "has_ipfs" },
    { "reissuerestrictedasset", 1, "qty" },
    { "reissuerestrictedasset", 3, "change_verifier" },
    { "reissuerestrictedasset", 6, "new_unit" },
    { "reissuerestrictedasset", 7, "reissuable" },
    { "reissuerestrictedasset", 10, "options" },
    { "issueunique", 1, "asset_tags"},
    { "issueunique", 2, "ipfs_hashes"},
    { "issueunique", 5, "permanent_ipfs_hashes"},
    { "issueunique", 6, "options"},
    { "transfer", 1, "qty"},
    { "transfer", 4, "expire_time"},
    { "transfermany", 1, "amounts"},
    { "transfermany", 3, "expire_time"},
    { "transferfromaddress", 2, "qty"},
    { "transferfromaddress", 5, "expire_time"},
    { "transferfromaddresses", 1, "from_addresses"},
    { "transferfromaddresses", 2, "qty"},
    { "transferfromaddresses", 5, "expire_time"},
    { "transferqualifier", 1, "qty"},
    { "transferqualifier", 5, "expire_time"},
    { "reissue", 1, "qty"},
    { "reissue", 4, "reissuable"},
    { "reissue", 8, "options"},
    { "updatemetadata", 4, "options"},
    { "remint", 1, "qty"},
    { "remint", 4, "remintable"},
    { "updatetoll", 1, "options"},
    { "estimatetransfertoll", 1, "qty"},
    { "getcalculatedtoll", 1, "amount"},
    { "getcalculatedtoll", 2, "change_amount"},
    { "getcalculatedtoll", 3, "overwrite_toll_fee"},
    { "getassetstatedigest", 0, "verbose"},
    { "reissue", 5, "new_unit"},
    { "listmyassets", 1, "verbose" },
    { "listmyassets", 2, "count" },
    { "listmyassets", 3, "start"},
    { "listmyassets", 4, "confs"},
    { "listassets", 1, "verbose" },
    { "listassets", 2, "count" },
    { "listassets", 3, "start" },
    { "setmocktime", 0, "timestamp" },
    { "generate", 0, "nblocks" },
    { "generate", 1, "maxtries" },
    { "setgenerate", 0, "generate" },
    { "setgenerate", 1, "genproclimit" },
    { "generatetoaddress", 0, "nblocks" },
    { "generatetoaddress", 2, "maxtries" },
    { "getnetworkhashps", 0, "nblocks" },
    { "getnetworkhashps", 1, "height" },
    { "sendtoaddress", 1, "amount" },
    { "sendtoaddress", 4, "subtractfeefromamount" },
//    { "sendtoaddress", 5 , "replaceable" },
    { "sendtoaddress", 5 , "conf_target" },
    { "sendfromaddress", 2, "amount" },
    { "sendfromaddress", 5, "subtractfeefromamount" },
    { "sendfromaddress", 6 , "conf_target" },
    { "settxfee", 0, "amount" },
    { "getreceivedbyaddress", 1, "minconf" },
    { "getreceivedbyaccount", 1, "minconf" },
    { "listreceivedbyaddress", 0, "minconf" },
    { "listreceivedbyaddress", 1, "include_empty" },
    { "listreceivedbyaddress", 2, "include_watchonly" },
    { "listreceivedbyaccount", 0, "minconf" },
    { "listreceivedbyaccount", 1, "include_empty" },
    { "listreceivedbyaccount", 2, "include_watchonly" },
    { "getbalance", 1, "minconf" },
    { "getbalance", 2, "include_watchonly" },
    { "getblockhash", 0, "height" },
    { "waitforblockheight", 0, "height" },
    { "waitforblockheight", 1, "timeout" },
    { "waitforblock", 1, "timeout" },
    { "waitfornewblock", 0, "timeout" },
    { "move", 2, "amount" },
    { "move", 3, "minconf" },
    { "sendfrom", 2, "amount" },
    { "sendfrom", 3, "minconf" },
    { "listtransactions", 1, "count" },
    { "listtransactions", 2, "skip" },
    { "listtransactions", 3, "include_watchonly" },
    { "listaccounts", 0, "minconf" },
    { "listaccounts", 1, "include_watchonly" },
    { "walletpassphrase", 1, "timeout" },
    { "getblocktemplate", 0, "template_request" },
    { "listsinceblock", 1, "target_confirmations" },
    { "listsinceblock", 2, "include_watchonly" },
    { "listsinceblock", 3, "include_removed" },
    { "sendmany", 1, "amounts" },
    { "sendmany", 2, "minconf" },
    { "sendmany", 4, "subtractfeefrom" },
//    { "sendmany", 5 , "replaceable" },
    { "sendmany", 5 , "conf_target" },
    { "addmultisigaddress", 0, "nrequired" },
    { "addmultisigaddress", 1, "keys" },
    { "createmultisig", 0, "nrequired" },
    { "createmultisig", 1, "keys" },
    { "createassetauthaddress", 0, "nrequired" },
    { "createassetauthaddress", 1, "owner_assets" },
    { "addassetauthaddress", 0, "nrequired" },
    { "addassetauthaddress", 1, "owner_assets" },
    { "spendassetauth", 1, "outputs" },
    { "spendassetauth", 4, "options" },
    { "createassetauthtx", 1, "outputs" },
    { "createassetauthtx", 2, "options" },
    { "walletassetauthop", 2, "args" },
    { "walletassetauthop", 3, "options" },
    { "verifyassetauth", 1, "prevtxs" },
    { "listunspent", 0, "minconf" },
    { "mineableregistrationscript", 1, "total" },
    { "mineableregistrationscript", 2, "per_block" },
    { "mineableregistrationscript", 3, "interval" },
    { "mineableregistrationscript", 4, "units" },
    { "mineableregistrationscript", 5, "fund_amount" },
    { "issuevault", 1, "qty" },
    { "issuevault", 2, "fund" },
    { "issuevault", 3, "options" },
    { "topupvault", 1, "amount" },
    { "topupvault", 2, "options" },
    { "votevault", 2, "options" },
    { "fundvaultreserve", 1, "amount" },
    { "withdrawvaultreserve", 1, "amount" },
    { "meltvault", 1, "qty" },
    { "meltvault", 3, "options" },
    { "unmeltvault", 1, "qty" },
    { "unmeltvault", 3, "options" },
    { "remintvault", 1, "qty" },
    { "remintvault", 3, "options" },
    { "getvaultschedule", 1, "periods" },
    { "proposevaultaction", 1, "action" },
    { "proposevaultaction", 2, "options" },
    { "executevaultaction", 1, "action" },
    { "executevaultaction", 2, "options" },
    { "vaultactionhash", 1, "action" },
    { "issuemineable", 1, "qty" },
    { "issuemineable", 2, "per_block" },
    { "issuemineable", 3, "nth_block" },
    { "issuemineable", 4, "units" },
    { "issuemineable", 5, "fund_amt" },
    { "issuemineable", 7, "has_ipfs" },
    { "issuemineabletestrun", 1, "qty" },
    { "issuemineabletestrun", 2, "per_block" },
    { "issuemineabletestrun", 3, "nth_block" },
    { "issuemineabletestrun", 4, "units" },
    { "issuemineabletestrun", 5, "fund_amt" },
    { "listunspent", 1, "maxconf" },
    { "listunspent", 2, "addresses" },
    { "listunspent", 3, "include_unsafe" },
    { "listunspent", 4, "query_options" },
    { "getblock", 1, "verbosity" },
    { "getblock", 1, "verbose" },
    { "getblockheader", 1, "verbose" },
    { "getchaintxstats", 0, "nblocks" },
    { "gettransaction", 1, "include_watchonly" },
    { "getrawtransaction", 1, "verbose" },
    { "createrawtransaction", 0, "inputs" },
    { "createrawtransaction", 1, "outputs" },
    { "createrawtransaction", 2, "locktime" },
//    { "createrawtransaction", 3, "replaceable" },
    { "createpsbt", 0, "inputs" },
    { "createpsbt", 1, "outputs" },
    { "createpsbt", 2, "locktime" },
    { "converttopsbt", 1, "permitsigdata" },
    { "combinepsbt", 0, "txs" },
    { "joinpsbts", 0, "txs" },
    { "finalizepsbt", 1, "extract" },
    { "utxoupdatepsbt", 1, "keys" },
    { "utxoupdatepsbt", 2, "scripts" },
    { "walletcreatefundedpsbt", 0, "inputs" },
    { "walletcreatefundedpsbt", 1, "outputs" },
    { "walletcreatefundedpsbt", 2, "locktime" },
    { "walletcreatefundedpsbt", 3, "options" },
    { "walletcreatefundedpsbt", 4, "bip32derivs" },
    { "walletprocesspsbt", 1, "sign" },
    { "walletprocesspsbt", 3, "bip32derivs" },
    { "walletprocesspsbt", 4, "finalize" },
    { "walletprocesspsbt", 5, "allow_assetauth" },
    { "signrawtransaction", 1, "prevtxs" },
    { "signrawtransaction", 2, "privkeys" },
    { "signrawtransaction", 4, "allow_assetauth" },
    { "sendrawtransaction", 1, "allowhighfees" },
    { "testmempoolaccept", 0, "rawtxs" },
    { "testmempoolaccept", 1, "allowhighfees" },
    { "combinerawtransaction", 0, "txs" },
    { "fundrawtransaction", 1, "options" },
    { "gettxout", 1, "n" },
    { "gettxout", 2, "include_mempool" },
    { "gettxoutproof", 0, "txids" },
    { "lockunspent", 0, "unlock" },
    { "lockunspent", 1, "transactions" },
    { "importprivkey", 2, "rescan" },
    { "importaddress", 2, "rescan" },
    { "importaddress", 3, "p2sh" },
    { "importpubkey", 2, "rescan" },
    { "importmulti", 0, "requests" },
    { "importmulti", 1, "options" },
    { "verifychain", 0, "checklevel" },
    { "verifychain", 1, "nblocks" },
    { "pruneblockchain", 0, "height" },
    { "keypoolrefill", 0, "newsize" },
    { "getrawmempool", 0, "verbose" },
    { "estimatefee", 0, "nblocks" },
    { "estimatesmartfee", 0, "conf_target" },
    { "estimaterawfee", 0, "conf_target" },
    { "estimaterawfee", 1, "threshold" },
    { "prioritisetransaction", 1, "dummy" },
    { "prioritisetransaction", 2, "fee_delta" },
    { "setban", 2, "bantime" },
    { "setban", 3, "absolute" },
    { "setnetworkactive", 0, "state" },
    { "getmempoolancestors", 1, "verbose" },
    { "getmempooldescendants", 1, "verbose" },
    { "getblockhashes", 0 , "high"},
    { "getblockhashes", 1, "low"},
    { "getblockhashes", 2, "options" },
    { "getspentinfo", 0, "txid_index"},
    { "getaddresstxids", 0, "addresses"},
    { "getaddresstxids", 1, "includeAssets"},
    { "getaddressbalance", 0, "addresses"},
    { "getaddressbalance", 1, "includeAssets"},
    { "getaddressdeltas", 0, "addresses"},
    { "getaddressutxos", 0, "addresses"},
    { "getaddressmempool", 0, "addresses"},
    { "getaddressmempool", 1, "includeAssets"},
    { "bumpfee", 1, "options" },
    { "logging", 0, "include" },
    { "logging", 1, "exclude" },
    { "disconnectnode", 1, "nodeid" },
    // Echo with conversion (For testing only)
    { "echojson", 0, "arg0" },
    { "echojson", 1, "arg1" },
    { "echojson", 2, "arg2" },
    { "echojson", 3, "arg3" },
    { "echojson", 4, "arg4" },
    { "echojson", 5, "arg5" },
    { "echojson", 6, "arg6" },
    { "echojson", 7, "arg7" },
    { "echojson", 8, "arg8" },
    { "echojson", 9, "arg9" },
    { "rescanblockchain", 0, "start_height"},
    { "rescanblockchain", 1, "stop_height"},
    { "listaddressesbyasset", 1, "totalonly"},
    { "listaddressesbyasset", 2, "count"},
    { "listaddressesbyasset", 3, "start"},
    { "listassetbalancesbyaddress", 1, "totalonly"},
    { "listassetbalancesbyaddress", 2, "count"},
    { "listassetbalancesbyaddress", 3, "start"},
    { "sendmessage", 2, "expire_time"},
    { "setmessagestatus", 1, "vout"},
    { "scanmessages", 1, "start_height"},
    { "requestsnapshot", 1, "block_height"},
    { "getsnapshotrequest", 1, "block_height"},
    { "listsnapshotrequests", 1, "block_height"},
    { "cancelsnapshotrequest", 1, "block_height"},
    { "distributereward", 1, "snapshot_height"},
    { "distributereward", 3, "gross_distribution_amount"},
    { "distributereward", 6, "dry_run"},
    { "canceldistribution", 1, "snapshot_height"},
    { "canceldistribution", 3, "gross_distribution_amount"},
    { "getdistributestatus", 1, "snapshot_height"},
    { "getdistributestatus", 3, "gross_distribution_amount"},
    { "getsnapshot", 1, "block_height"},
    { "purgesnapshot", 1, "block_height"},
    { "stop", 0, "wait"},
    { "getkawpowhash", 3, "height"},
};

class CRPCConvertTable
{
private:
    std::set<std::pair<std::string, int>> members;
    std::set<std::pair<std::string, std::string>> membersByName;

public:
    CRPCConvertTable();

    bool convert(const std::string& method, int idx) {
        return (members.count(std::make_pair(method, idx)) > 0);
    }
    bool convert(const std::string& method, const std::string& name) {
        return (membersByName.count(std::make_pair(method, name)) > 0);
    }
};

CRPCConvertTable::CRPCConvertTable()
{
    const unsigned int n_elem =
        (sizeof(vRPCConvertParams) / sizeof(vRPCConvertParams[0]));

    for (unsigned int i = 0; i < n_elem; i++) {
        members.insert(std::make_pair(vRPCConvertParams[i].methodName,
                                      vRPCConvertParams[i].paramIdx));
        membersByName.insert(std::make_pair(vRPCConvertParams[i].methodName,
                                            vRPCConvertParams[i].paramName));
    }
}

static CRPCConvertTable rpcCvtTable;

/** Non-RFC4627 JSON parser, accepts internal values (such as numbers, true, false, null)
 * as well as objects and arrays.
 */
UniValue ParseNonRFCJSONValue(const std::string& strVal)
{
    UniValue jVal;
    if (!jVal.read(std::string("[")+strVal+std::string("]")) ||
        !jVal.isArray() || jVal.size()!=1)
        throw std::runtime_error(std::string("Error parsing JSON:")+strVal);
    return jVal[0];
}

UniValue RPCConvertValues(const std::string &strMethod, const std::vector<std::string> &strParams)
{
    UniValue params(UniValue::VARR);

    for (unsigned int idx = 0; idx < strParams.size(); idx++) {
        const std::string& strVal = strParams[idx];

        if (!rpcCvtTable.convert(strMethod, idx)) {
            // insert string value directly
            params.push_back(strVal);
        } else {
            // parse string as JSON, insert bool/number/object/etc. value
            params.push_back(ParseNonRFCJSONValue(strVal));
        }
    }

    return params;
}

UniValue RPCConvertNamedValues(const std::string &strMethod, const std::vector<std::string> &strParams)
{
    UniValue params(UniValue::VOBJ);

    for (const std::string &s: strParams) {
        size_t pos = s.find("=");
        if (pos == std::string::npos) {
            throw(std::runtime_error("No '=' in named argument '"+s+"', this needs to be present for every argument (even if it is empty)"));
        }

        std::string name = s.substr(0, pos);
        std::string value = s.substr(pos+1);

        if (!rpcCvtTable.convert(strMethod, name)) {
            // insert string value directly
            params.pushKV(name, value);
        } else {
            // parse string as JSON, insert bool/number/object/etc. value
            params.pushKV(name, ParseNonRFCJSONValue(value));
        }
    }

    return params;
}
