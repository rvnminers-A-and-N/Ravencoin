// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

//#include <amount.h>
//#include <base58.h>
#include "assets/assets.h"
#include "assets/mineable.h"
#include "assets/assetdb.h"
#include "assets/assetsv2.h"
#include "assets/tolls.h"
#include "assets/assetsv3.h"

#include <tuple>
#include <map>
#include "tinyformat.h"
//#include <rpc/server.h>
//#include <script/standard.h>
//#include <utilstrencodings.h>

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
#include "txdb.h"
#include "util.h"
#include "utilmoneystr.h"
#include "wallet/coincontrol.h"
#include "wallet/feebumper.h"
#include "wallet/wallet.h"
#include "wallet/walletdb.h"

void CheckRestrictedAssetTransferInputs(const CWalletTx& transaction, const std::string& asset_name) {
    // Do a validity check before commiting the transaction
    if (IsAssetNameAnRestricted(asset_name)) {
        if (pcoinsTip && passets) {
            for (auto input : transaction.tx->vin) {
                const COutPoint &prevout = input.prevout;
                const Coin &coin = pcoinsTip->AccessCoin(prevout);

                const bool fCoinAssetsV2 = IsAssetsV2Coin(coin.nHeight, GetAssetsV2Height(chainActive.Tip()));
                if (coin.IsAsset(fCoinAssetsV2)) {
                    CAssetOutputEntry data;
                    if (!GetAssetData(coin.out.scriptPubKey, data, fCoinAssetsV2))
                        throw JSONRPCError(RPC_DATABASE_ERROR, std::string(
                                _("Unable to get coin to verify restricted asset transfer from address")));


                    if (IsAssetNameAnRestricted(data.assetName)) {
                        if (passets->CheckForAddressRestriction(data.assetName, EncodeDestination(data.destination),
                                                                true)) {
                            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string(
                                    _("Restricted asset transfer from address that has been frozen")));
                        }
                    }
                }
            }
        }
    }
}

std::string AssetActivationWarning()
{
    return AreAssetsDeployed() ? "" : "\nTHIS COMMAND IS NOT YET ACTIVE!\nhttps://github.com/RavenProject/rips/blob/master/rip-0002.mediawiki\n";
}

std::string RestrictedActivationWarning()
{
    return AreRestrictedAssetsDeployed() ? "" : "\nTHIS COMMAND IS NOT YET ACTIVE! Restricted assets must be active\n\n";
}

std::string AssetTypeToString(AssetType& assetType)
{
    switch (assetType)
    {
        case AssetType::ROOT:               return "ROOT";
        case AssetType::SUB:                return "SUB";
        case AssetType::UNIQUE:             return "UNIQUE";
        case AssetType::OWNER:              return "OWNER";
        case AssetType::MSGCHANNEL:         return "MSGCHANNEL";
        case AssetType::VOTE:               return "VOTE";
        case AssetType::REISSUE:            return "REISSUE";
        case AssetType::QUALIFIER:          return "QUALIFIER";
        case AssetType::SUB_QUALIFIER:      return "SUB_QUALIFIER";
        case AssetType::RESTRICTED:         return "RESTRICTED";
        case AssetType::INVALID:            return "INVALID";
        case AssetType::MINEABLE:           return "MINEABLE";
        default:                            return "UNKNOWN";
    }
}

//! The hash keys of an asset: one for an IPFS hash, another for a transaction id
static void PushAssetHash(UniValue& out, const char* keyHash, const char* keyTxid, const std::string& hash)
{
    if (hash.size() == 32)
        out.push_back(Pair(keyTxid, EncodeAssetHashText(hash)));
    else
        out.push_back(Pair(keyHash, hash.size() == ASSET_HASH_CIDV1_SIZE ? EncodeAssetHashText(hash) : EncodeAssetData(hash)));
}

/** The options object of the issue and update calls (assets_v2) */
struct AssetV2Options
{
    int nVersion = 0; // not given
    bool fHasMetadataMutable = false;
    bool fMetadataMutable = false;
    bool fHasRemintable = false;
    bool fRemintable = false;
    // Tolls (version 3)
    bool fHasTollAmount = false;
    CAmount nTollAmount = 0;
    bool fHasTollAddress = false;
    std::string strTollHolder;
    bool fHasTollAmountMutable = false;
    bool fTollAmountMutable = true;
    bool fHasTollAddressMutable = false;
    bool fTollAddressMutable = true;
    // assets_v3: consumable (CS), expiry of uniques (EX), percentage tolls (PT)
    bool fHasConsumable = false;
    bool fConsumable = false;
    int64_t nExpiresIn = 0;
    bool fHasTollBps = false;
    int nTollBps = 0;
    bool fHasTollBpsMutable = false;
    bool fTollBpsMutable = true;
    bool fHasTollMin = false;
    CAmount nTollMin = 0;

    bool HasToll() const { return fHasTollAmount || fHasTollAddress || fHasTollAmountMutable || fHasTollAddressMutable || fHasTollBps || fHasTollBpsMutable || fHasTollMin; }
    //! Does the call use anything of assets_v3?
    bool UsesV3() const { return fConsumable || nExpiresIn > 0 || nTollBps > 0 || nTollMin > 0; }

    explicit AssetV2Options(const UniValue& options)
    {
        if (options.isNull())
            return;
        if (!options.isObject())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "options must be an object");
        for (const std::string& key : options.getKeys()) {
            const UniValue& value = options[key];
            if (key == "metadata_mutable" || key == "remintable") {
                if (!value.isBool())
                    throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("option %s must be a boolean", key));
                (key == "remintable" ? fRemintable : fMetadataMutable) = value.get_bool();
                (key == "remintable" ? fHasRemintable : fHasMetadataMutable) = true;
            } else if (key == "version") {
                if (!value.isNum() || value.get_int() < 1 || value.get_int() > 3)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option version must be 1, 2 or 3");
                nVersion = value.get_int();
            } else if (key == "toll_amount") {
                nTollAmount = AmountFromValue(value);
                fHasTollAmount = true;
            } else if (key == "toll_address") {
                if (!value.isStr())
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option toll_address must be a string");
                strTollHolder = TollHolderFromString(value.get_str());
                if (strTollHolder.empty())
                    throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "toll_address must be a P2PKH, P2SH or token-controlled address: " + value.get_str());
                fHasTollAddress = true;
            } else if (key == "consumable") {
                if (!value.isBool())
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option consumable must be a boolean");
                fConsumable = value.get_bool();
                fHasConsumable = true;
            } else if (key == "expires_in") {
                if (!value.isNum() || value.get_int64() < 1 || value.get_int64() > 0x7fffffff)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option expires_in must be a number of blocks from 1 to 2147483647");
                nExpiresIn = value.get_int64();
            } else if (key == "toll_bps") {
                if (!value.isNum() || value.get_int() < 0 || value.get_int() > (int)MAX_TOLL_BPS)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option toll_bps must be from 0 to 1000 basis points");
                nTollBps = value.get_int();
                fHasTollBps = true;
            } else if (key == "toll_min") {
                nTollMin = AmountFromValue(value, true);
                if (nTollMin > MAX_TOLL_AMOUNT)
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option toll_min is above the largest toll");
                fHasTollMin = true;
            } else if (key == "toll_bps_mutable") {
                if (!value.isBool())
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "option toll_bps_mutable must be a boolean");
                fTollBpsMutable = value.get_bool();
                fHasTollBpsMutable = true;
            } else if (key == "toll_amount_mutable" || key == "toll_address_mutable") {
                if (!value.isBool())
                    throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("option %s must be a boolean", key));
                (key == "toll_amount_mutable" ? fTollAmountMutable : fTollAddressMutable) = value.get_bool();
                (key == "toll_amount_mutable" ? fHasTollAmountMutable : fHasTollAddressMutable) = true;
            } else {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "unknown option: " + key);
            }
        }
    }

    //! Does the call use version 2? fFeature: it uses something that only version 2 has
    bool UseV2(bool fFeature) const
    {
        if (nVersion == 1 && (fFeature || HasToll()))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "version 1 has no permanent hash, no flags besides reissuable, no CIDv1 and no toll");
        if (nVersion == 2 && HasToll())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "a toll needs version 3");
        if (nVersion == 3 && !HasToll())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "version 3 needs toll_amount and toll_address");
        return nVersion >= 2 || fFeature || HasToll();
    }
};

static void EnsureTollsActive()
{
    if (!AreTollsActiveAfter(chainActive.Tip()))
        throw JSONRPCError(RPC_INVALID_REQUEST, "tolls are not active");
}

static void EnsureAssetsV3Active()
{
    if (!AreAssetsV3ActiveAfter(chainActive.Tip()))
        throw JSONRPCError(RPC_INVALID_REQUEST, "assets_v3 is not active");
}

static void EnsureAssetsV2Active()
{
    if (!IsAssetsV2ActiveAfter(chainActive.Tip()))
        throw JSONRPCError(RPC_INVALID_REQUEST, "assets_v2 is not active");
}

//! A hash argument: "" for none, IPFS CIDv0, transaction id, or CIDv1 (version 2 only)
static std::string ParseAssetHashParam(const UniValue& param, const std::string& name)
{
    if (param.isNull())
        return "";
    if (!param.isStr())
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be a string", name));
    const std::string& text = param.get_str();
    if (text.empty())
        return "";
    const std::string hash = DecodeAssetHashText(text);
    if (hash.empty())
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s is not an IPFS hash (CIDv0 or CIDv1) or a transaction id", name));
    return hash;
}

//! An issuance argument can be valid for version 1 only by its length; then the older check gives the error
static std::string ParseIssueHashParam(const std::string& text)
{
    if (text.size() == 59)
        return ParseAssetHashParam(UniValue(text), "ipfs_hash");
    CheckIPFSTxidMessage(text, 0);
    return DecodeAssetData(text);
}

//! Make the asset of an issue call version 2 if the call asks for it
static void ApplyIssueOptions(CNewAsset& asset, const AssetV2Options& options, const std::string& permanent)
{
    const bool fFeature = !permanent.empty() || options.fMetadataMutable || options.fRemintable || asset.GetMetadataHash().size() == ASSET_HASH_CIDV1_SIZE ||
                          options.UsesV3();
    if (!options.UseV2(fFeature))
        return;
    EnsureAssetsV2Active();
    if (options.UsesV3())
        EnsureAssetsV3Active();
    asset.nConsumable = options.fConsumable ? 1 : 0;
    asset.nExpiryBlocks = (int32_t)options.nExpiresIn;
    asset.nIssueVersion = 2;
    asset.nRecordVersion = 2;
    asset.nMetadataMutable = options.fMetadataMutable ? 1 : 0;
    asset.nRemintable = options.fRemintable ? 1 : 0;
    asset.strPermanentIPFSHash = permanent;
    if (asset.strIPFSHash.empty())
        asset.nHasIPFS = 0;
    if (options.HasToll()) {
        EnsureTollsActive();
        if (!IsTollableAssetName(asset.strName))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "only root, sub, unique and restricted assets can have a toll");
        if (!options.fHasTollAmount || !options.fHasTollAddress)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "a toll needs toll_amount and toll_address");
        asset.nTollAmount = options.nTollAmount;
        asset.strTollHolder = options.strTollHolder;
        asset.nTollAmountMutable = options.fTollAmountMutable ? 1 : 0;
        asset.nTollHolderMutable = options.fTollAddressMutable ? 1 : 0;
        asset.nTollBps = (uint16_t)options.nTollBps;
        asset.nTollBpsMutable = options.nTollBps > 0 && options.fTollBpsMutable ? 1 : 0;
        if (options.nTollMin > 0 && options.nTollBps == 0)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "toll_min needs toll_bps");
        asset.nTollMin = options.nTollMin;
    }

    CNewAsset decoded;
    std::string strReject;
    if (!DecodeIssueV2(EncodeIssueV2(asset), decoded, strReject))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strReject);
}

//! A version 2 update of an asset as it is
static CReissueAsset MakeAssetUpdate(const CNewAsset& record, AssetUpdateOperation op, bool fReissuable, const AssetV2Options& options)
{
    CReissueAsset update;
    update.strName = record.strName;
    update.nVersion = 2;
    update.nOperation = (int8_t)op;
    update.nUnits = -1;
    update.nReissuable = fReissuable ? 1 : 0;
    update.nMetadataMutable = (options.fHasMetadataMutable ? options.fMetadataMutable : record.IsMetadataMutable()) ? 1 : 0;
    update.nRemintable = (options.fHasRemintable ? options.fRemintable : record.IsRemintable()) ? 1 : 0;
    // CS-2: consumable is carried, or cleared on request
    update.nConsumable = (options.fHasConsumable ? options.fConsumable : record.nConsumable != 0) ? 1 : 0;
    if (update.nConsumable || options.UsesV3())
        EnsureAssetsV3Active();
    // M-3: an asset of version 1 that becomes fixed gets fixed metadata too
    if (!options.fHasMetadataMutable && record.nIssueVersion == 1 && !fReissuable)
        update.nMetadataMutable = 0;
    // T-3: new toll terms; what the call doesn't give stays as it is
    if (options.HasToll()) {
        EnsureTollsActive();
        update.fToll = true;
        update.nTollAmount = options.fHasTollAmount ? options.nTollAmount : record.nTollAmount;
        update.strTollHolder = options.fHasTollAddress ? options.strTollHolder : record.strTollHolder;
        update.nTollAmountMutable = (options.fHasTollAmountMutable ? options.fTollAmountMutable : record.nTollAmountMutable != 0) ? 1 : 0;
        update.nTollHolderMutable = (options.fHasTollAddressMutable ? options.fTollAddressMutable : record.nTollHolderMutable != 0) ? 1 : 0;
        // PT-3: the percentage stays unless the call changes it; a toll that ends has none
        update.nTollBps = (uint16_t)(options.fHasTollBps ? options.nTollBps : record.nTollBps);
        update.nTollBpsMutable = (options.fHasTollBpsMutable ? options.fTollBpsMutable : record.nTollBpsMutable != 0) ? 1 : 0;
        // PT-11: the minimum likewise
        update.nTollMin = options.fHasTollMin ? options.nTollMin : record.nTollMin;
        if (update.nTollAmount == 0 || update.nTollBps == 0) {
            update.nTollBps = 0;
            update.nTollBpsMutable = 0;
            update.nTollMin = 0;
        }
        if (update.nTollBps != record.nTollBps || update.nTollBpsMutable != record.nTollBpsMutable || update.nTollMin != record.nTollMin)
            EnsureAssetsV3Active();
    }
    return update;
}

static CNewAsset GetAssetRecord(const std::string& name)
{
    CNewAsset record;
    if (!GetCurrentAssetCache() || !GetCurrentAssetCache()->GetAssetMetaDataIfExists(name, record))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Unknown asset: ") + name);
    return record;
}

void ApplyRawIssueOptions(CNewAsset& asset, const UniValue& options, const UniValue& permanent, const UniValue& ipfs_hash)
{
    const AssetV2Options opts(options);
    // The older code reads a CIDv1 as no hash
    if (ipfs_hash.isStr() && ipfs_hash.get_str().size() == 59) {
        asset.strIPFSHash = ParseAssetHashParam(ipfs_hash, "ipfs_hash");
        asset.nHasIPFS = 1;
    }
    ApplyIssueOptions(asset, opts, ParseAssetHashParam(permanent, "permanent_ipfs_hash"));
}

std::vector<CTxOut> RawAssetUpdateOutputs(const UniValue& data, const std::string& address)
{
    static const std::set<std::string> KEYS{"asset_name", "operation", "asset_quantity", "units", "reissuable", "ipfs_hash",
                                            "permanent_ipfs_hash", "verifier_string", "owner_change_address", "options"};
    for (const std::string& key : data.getKeys())
        if (!KEYS.count(key))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "unknown key: " + key);
    EnsureAssetsV2Active();

    const UniValue& name = find_value(data, "asset_name");
    const UniValue& operation = find_value(data, "operation");
    if (!name.isStr() || !operation.isStr())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid parameter, asset_name and operation must be strings");
    AssetUpdateOperation op;
    if (operation.get_str() == "reissue")
        op = AssetUpdateOperation::REISSUE;
    else if (operation.get_str() == "metadata")
        op = AssetUpdateOperation::METADATA;
    else if (operation.get_str() == "remint")
        op = AssetUpdateOperation::REMINT;
    else
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid parameter, operation must be reissue, metadata or remint");

    const CNewAsset record = GetAssetRecord(name.get_str());
    const UniValue& reissuable = find_value(data, "reissuable");
    CReissueAsset update = MakeAssetUpdate(record, op, reissuable.isNull() ? record.IsReissuable() : reissuable.get_int() != 0,
                                           AssetV2Options(find_value(data, "options")));
    const UniValue& quantity = find_value(data, "asset_quantity");
    if (!quantity.isNull())
        update.nAmount = AmountFromValue(quantity);
    const UniValue& units = find_value(data, "units");
    if (!units.isNull())
        update.nUnits = (int8_t)units.get_int();
    update.strIPFSHash = ParseAssetHashParam(find_value(data, "ipfs_hash"), "ipfs_hash");
    update.strPermanentIPFSHash = ParseAssetHashParam(find_value(data, "permanent_ipfs_hash"), "permanent_ipfs_hash");

    CReissueAsset decoded;
    CNewAsset result;
    std::string strReject;
    if (!DecodeUpdateV2(EncodeUpdateV2(update), decoded, strReject) || !ApplyAssetUpdate(record, update, result, strReject))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strReject);

    std::vector<CTxOut> outputs;
    const UniValue& verifier = find_value(data, "verifier_string");
    if (!verifier.isNull()) {
        const std::string stripped = GetStrippedVerifierString(verifier.get_str());
        if (!IsAssetNameAnRestricted(update.strName) || op != AssetUpdateOperation::REISSUE)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "bad-asset-v2-operation");
        if (!ContextualCheckVerifierString(GetCurrentAssetCache(), stripped, address, strReject))
            throw JSONRPCError(RPC_INVALID_PARAMETER, strReject);
        CScript script;
        CNullAssetTxVerifierString(stripped).ConstructTransaction(script);
        outputs.emplace_back(0, script);
    }

    const UniValue& owner = find_value(data, "owner_change_address");
    const CTxDestination ownerDest = DecodeDestination(owner.isNull() ? address : owner.get_str());
    if (!IsValidDestination(ownerDest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid parameter, owner_change_address is not a valid Ravencoin address");
    CScript script = GetScriptForDestination(ownerDest);
    CAssetTransfer(AssetUpdateOwnerToken(update.strName), OWNER_ASSET_AMOUNT).ConstructTransaction(script);
    outputs.emplace_back(0, script);

    script = GetScriptForDestination(DecodeDestination(address));
    update.ConstructTransaction(script);
    outputs.emplace_back(0, script);
    return outputs;
}

#ifdef ENABLE_WALLET
//! The reissue calls: the version 2 form if the asset or the call needs it, else false
static bool MakeReissueV2(CReissueAsset& reissue, const AssetV2Options& options, const std::string& permanent)
{
    CNewAsset record;
    const bool fKnown = GetCurrentAssetCache() && GetCurrentAssetCache()->GetAssetMetaDataIfExists(reissue.strName, record);
    const bool fFeature = !permanent.empty() || options.fHasMetadataMutable || options.fHasRemintable || reissue.strIPFSHash.size() == ASSET_HASH_CIDV1_SIZE ||
                          options.HasToll() || options.fHasConsumable;
    if (!options.UseV2(fFeature) && !(fKnown && record.nRecordVersion == 2 && options.nVersion != 1))
        return false;
    EnsureAssetsV2Active();
    if (!fKnown)
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Unknown asset: ") + reissue.strName);
    CReissueAsset update = MakeAssetUpdate(record, AssetUpdateOperation::REISSUE, reissue.nReissuable != 0, options);
    update.nAmount = reissue.nAmount;
    update.nUnits = reissue.nUnits;
    update.strIPFSHash = reissue.strIPFSHash;
    update.strPermanentIPFSHash = permanent;
    reissue = update;
    return true;
}

//! Build, check and send a version 2 update. Returns the txid
static std::string SendAssetUpdate(CWallet* const pwallet, const CReissueAsset& update, const std::string& address, const std::string& change_address, std::string* verifier = nullptr)
{
    CCoinControl ctrl;
    ctrl.destChange = DecodeDestination(change_address);

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee = 0;
    std::pair<int, std::string> error;
    if (!CreateReissueAssetTransaction(pwallet, ctrl, update, address, error, transaction, reservekey, nRequiredFee, verifier))
        throw JSONRPCError(error.first, error.second);

    std::string strReject;
    if (!ContextualCheckAssetUpdate(passets, update, *transaction.tx, strReject))
        throw JSONRPCError(RPC_VERIFY_REJECTED, strReject);

    CValidationState state;
    if (!pwallet->CommitTransaction(transaction, reservekey, g_connman.get(), state))
        throw JSONRPCError(RPC_VERIFY_REJECTED, state.GetRejectReason());
    return transaction.GetHash().GetHex();
}

//! Destination argument of the update calls: "" for a new address of the wallet
static std::string ParseUpdateAddress(CWallet* const pwallet, const UniValue& param, const std::string& name)
{
    const std::string address = param.isNull() ? "" : param.get_str();
    if (!address.empty()) {
        if (!IsValidDestinationString(address))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, strprintf("Invalid Raven address in %s: %s", name, address));
        return address;
    }
    if (!pwallet->IsLocked())
        pwallet->TopUpKeyPool();
    CPubKey newKey;
    if (!pwallet->GetKeyFromPool(newKey))
        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
    pwallet->SetAddressBook(newKey.GetID(), "", "receive");
    return EncodeDestination(newKey.GetID());
}

static const char* const ASSET_V2_OPTIONS_HELP =
    "     {\n"
    "       \"metadata_mutable\": b   (boolean) whether the metadata hash can be changed later\n"
    "       \"remintable\": b         (boolean) whether units sent to the burn-mint address can be minted again\n"
    "       \"version\": n            (numeric) 1, 2 or 3, default 1 unless something that only version 2 or 3 has is used\n"
    "       \"toll_amount\": n        (numeric) toll: coins paid to toll_address per unit transferred (version 3, needs tolls)\n"
    "       \"toll_address\": \"s\"     (string) who gets the tolls: a P2PKH, P2SH or token-controlled address\n"
    "       \"toll_amount_mutable\": b  (boolean) whether the toll amount can be lowered later (default true)\n"
    "       \"toll_address_mutable\": b (boolean) whether toll_address can be changed later (default true)\n"
    "       \"toll_bps\": n           (numeric) assets_v3: a percentage toll, 1 to 1000 basis points of the coin the seller\n"
    "                               receives; toll_amount is then its floor per unit (0: fixed toll only)\n"
    "       \"toll_bps_mutable\": b   (boolean) assets_v3: whether toll_bps can be lowered later (default true)\n"
    "       \"consumable\": b         (boolean) assets_v3: units sent with the consume call are consumed (root, sub, unique,\n"
    "                               restricted). Updates can clear it, never set it\n"
    "       \"expires_in\": n         (numeric) assets_v3, uniques at issue only: blocks until the unique can only be burned\n"
    "                               or consumed; the burn scales with it (a hundredth of the unique burn at least, all of it from a year)\n"
    "     }\n"
    "     Needs assets_v2. The flags can be cleared later, never set. New assets: metadata_mutable and remintable default\n"
    "     to false. Updates: the default is to leave them as they are. A toll is set at issue and can only go down, never\n"
    "     from 0; qualifiers, channels and owner tokens have none.\n";
#endif

UniValue UnitValueFromAmount(const CAmount& amount, const std::string asset_name)
{

    auto currentActiveAssetCache = GetCurrentAssetCache();
    if (!currentActiveAssetCache)
        throw JSONRPCError(RPC_INTERNAL_ERROR, "Asset cache isn't available.");

    uint8_t units = OWNER_UNITS;
    if (!IsAssetNameAnOwner(asset_name)) {
        CNewAsset assetData;
        if (!currentActiveAssetCache->GetAssetMetaDataIfExists(asset_name, assetData))
            units = MAX_UNIT;
            //throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't load asset from cache: " + asset_name);
        else
            units = assetData.units;
    }

    return ValueFromAmount(amount, units);
}

#ifdef ENABLE_WALLET
UniValue UpdateAddressTag(const JSONRPCRequest &request, const int8_t &flag)
{
    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string tag_name = request.params[0].get_str();

    if (!IsAssetNameAQualifier(tag_name)) {
        std::string temp = QUALIFIER_CHAR + tag_name;

        auto index = temp.find("/");
        if (index != std::string::npos) {
            temp.insert(index+1, "#");
        }
        tag_name = temp;
    }

    AssetType assetType;
    std::string assetError = "";
    if (!IsAssetNameValid(tag_name, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + tag_name + std::string("\nError: ") + assetError);
    }

    if (assetType != AssetType::QUALIFIER && assetType != AssetType::SUB_QUALIFIER) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType));
    }

    std::string address = request.params[1].get_str();
    CTxDestination destination = DecodeDestination(address);
    if (!IsValidDestination(destination)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + address);
    }

    // Get the optional change address
    std::string change_address = "";
    if (request.params.size() > 2) {
        change_address = request.params[2].get_str();
        if (!change_address.empty()) {
           CTxDestination change_dest = DecodeDestination(change_address);
           if (!IsValidDestination(change_dest)) {
               throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven change address: ") + change_address);
           }
        }
    }

    // Get the optional asset data
    std::string asset_data = "";
    if (request.params.size() > 3) {
        asset_data = request.params[3].get_str();
        asset_data = DecodeAssetData(asset_data);

        if (asset_data.empty())
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset data hash"));
    }

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    CCoinControl ctrl;

    ctrl.destChange = DecodeDestination(change_address);

    // If the optional change address wasn't given create a new change address for this wallet
    if (change_address == "") {
        CKeyID keyID;
        std::string strFailReason;
        if (!pwallet->CreateNewChangeAddress(reservekey, keyID, strFailReason))
            throw JSONRPCError(RPC_WALLET_ERROR, strFailReason);

        change_address = EncodeDestination(keyID);
    }

    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    // Always transfer 1 of the qualifier tokens to the change address
    vTransfers.emplace_back(std::make_pair(CAssetTransfer(tag_name, 1 * COIN, asset_data), change_address));

    // Add the asset data with the flag to remove or add the tag 1 = Add, 0 = Remove
    std::vector< std::pair<CNullAssetTxData, std::string> > vecAssetData;
    vecAssetData.push_back(std::make_pair(CNullAssetTxData(tag_name, flag), address));

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee, &vecAssetData))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue UpdateAddressRestriction(const JSONRPCRequest &request, const int8_t &flag)
{
    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string restricted_name = request.params[0].get_str();

    if (!IsAssetNameAnRestricted(restricted_name)) {
        std::string temp = RESTRICTED_CHAR + restricted_name;
        restricted_name = temp;
    }

    AssetType assetType;
    std::string assetError = "";
    if (!IsAssetNameValid(restricted_name, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + restricted_name + std::string("\nError: ") + assetError);
    }

    if (assetType != AssetType::RESTRICTED) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType));
    }

    std::string address = request.params[1].get_str();
    CTxDestination destination = DecodeDestination(address);
    if (!IsValidDestination(destination)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + address);
    }

    // Get the optional change address
    std::string change_address = "";
    if (request.params.size() > 2) {
        change_address = request.params[2].get_str();
        if (!change_address.empty()) {
           CTxDestination change_dest = DecodeDestination(change_address);
           if (!IsValidDestination(change_dest)) {
               throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven change address: ") + change_address);
           }
        }
    }

    // Get the optional asset data
    std::string asset_data = "";
    if (request.params.size() > 3) {
        asset_data = request.params[3].get_str();
        asset_data = DecodeAssetData(asset_data);

        if (asset_data.empty())
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset data hash"));
    }

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    CCoinControl ctrl;

    // If the optional change address wasn't given create a new change address for this wallet
    if (change_address == "") {
        CKeyID keyID;
        std::string strFailReason;
        if (!pwallet->CreateNewChangeAddress(reservekey, keyID, strFailReason))
            throw JSONRPCError(RPC_WALLET_ERROR, strFailReason);

        change_address = EncodeDestination(keyID);
    }

    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    // Always transfer 1 of the restricted tokens to the change address
    // Use the ROOT owner token to make this change occur. if $TOKEN -> Use TOKEN!
    vTransfers.emplace_back(std::make_pair(CAssetTransfer(restricted_name.substr(1, restricted_name.size()) + OWNER_TAG, 1 * COIN, asset_data), change_address));

    // Add the asset data with the flag to remove or add the tag 1 = Freeze, 0 = Unfreeze
    std::vector< std::pair<CNullAssetTxData, std::string> > vecAssetData;
    vecAssetData.push_back(std::make_pair(CNullAssetTxData(restricted_name.substr(0, restricted_name.size()), flag), address));

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee, &vecAssetData))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}


UniValue UpdateGlobalRestrictedAsset(const JSONRPCRequest &request, const int8_t &flag)
{
    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string restricted_name = request.params[0].get_str();

    AssetType assetType;
    std::string assetError = "";
    if (!IsAssetNameValid(restricted_name, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + restricted_name + std::string("\nError: ") + assetError);
    }

    if (assetType != AssetType::RESTRICTED) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType));
    }

    if (flag == 1 && mempool.mapGlobalFreezingAssetTransactions.count(restricted_name)){
        throw JSONRPCError(RPC_TRANSACTION_REJECTED, std::string("Freezing transaction already in mempool"));
    }

    if (flag == 0 && mempool.mapGlobalUnFreezingAssetTransactions.count(restricted_name)){
        throw JSONRPCError(RPC_TRANSACTION_REJECTED, std::string("Unfreezing transaction already in mempool"));
    }

    // Get the optional change address
    std::string change_address = "";
    if (request.params.size() > 1) {
        change_address = request.params[1].get_str();
        if (!change_address.empty()) {
           CTxDestination change_dest = DecodeDestination(change_address);
           if (!IsValidDestination(change_dest)) {
               throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven change address: ") + change_address);
           }
        }
    }

    // Get the optional asset data
    std::string asset_data = "";
    if (request.params.size() > 2) {
        asset_data = request.params[2].get_str();
        asset_data = DecodeAssetData(asset_data);

        if (asset_data.empty())
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset data hash"));
    }

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    CCoinControl ctrl;

    // If the optional change address wasn't given create a new change address for this wallet
    if (change_address == "") {
        CKeyID keyID;
        std::string strFailReason;
        if (!pwallet->CreateNewChangeAddress(reservekey, keyID, strFailReason))
            throw JSONRPCError(RPC_WALLET_ERROR, strFailReason);

        change_address = EncodeDestination(keyID);
    }

    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    // Always transfer 1 of the restricted tokens to the change address
    // Use the ROOT owner token to make this change occur. if $TOKEN -> Use TOKEN!
    vTransfers.emplace_back(std::make_pair(CAssetTransfer(restricted_name.substr(1, restricted_name.size()) + OWNER_TAG, 1 * COIN, asset_data), change_address));

    // Add the global asset data, 1 = Freeze all transfers, 0 = Allow transfers
    std::vector<CNullAssetTxData> vecGlobalAssetData;
    vecGlobalAssetData.push_back(CNullAssetTxData(restricted_name.substr(0, restricted_name.size()), flag));

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee, nullptr, &vecGlobalAssetData))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue issue(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 1 || request.params.size() > 10)
        throw std::runtime_error(
            "issue \"asset_name\" qty \"( to_address )\" \"( change_address )\" ( units ) ( reissuable ) ( has_ipfs ) \"( ipfs_hash )\" \"( permanent_ipfs_hash )\" ( options )\n"
            + AssetActivationWarning() +
            "\nIssue an asset, subasset or unique asset.\n"
            "Asset name must not conflict with any existing asset.\n"
            "Unit as the number of decimals precision for the asset (0 for whole units (\"1\"), 8 for max precision (\"1.00000000\")\n"
            "Reissuable is true/false for whether additional units can be issued by the original issuer.\n"
            "If issuing a unique asset these values are required (and will be defaulted to): qty=1, units=0, reissuable=false.\n"

            "\nArguments:\n"
            "1. \"asset_name\"            (string, required) a unique name\n"
            "2. \"qty\"                   (numeric, optional, default=1) the number of units to be issued\n"
            "3. \"to_address\"            (string), optional, default=\"\"), address asset will be sent to, if it is empty, address will be generated for you\n"
            "4. \"change_address\"        (string), optional, default=\"\"), address the the rvn change will be sent to, if it is empty, change address will be generated for you\n"
            "5. \"units\"                 (integer, optional, default=0, min=0, max=8), the number of decimals precision for the asset (0 for whole units (\"1\"), 8 for max precision (\"1.00000000\")\n"
            "6. \"reissuable\"            (boolean, optional, default=true (false for unique assets)), whether future reissuance is allowed\n"
            "7. \"has_ipfs\"              (boolean, optional, default=false), whether ipfs hash is going to be added to the asset\n"
            "8. \"ipfs_hash\"             (string, optional but required if has_ipfs = 1), an ipfs hash or a txid hash once RIP5 is activated\n"
            "9. \"permanent_ipfs_hash\"   (string, optional, default=\"\"), an ipfs hash or txid that can never be changed (assets_v2)\n"
            "10. options                 (object, optional)\n"
            + std::string(ASSET_V2_OPTIONS_HELP) +

            "\nResult:\n"
            "\"txid\"                     (string) The transaction id\n"

            "\nExamples:\n"
            + HelpExampleCli("issue", "\"ASSET_NAME\" 1000")
            + HelpExampleCli("issue", "\"ASSET_NAME\" 1000 \"myaddress\"")
            + HelpExampleCli("issue", "\"ASSET_NAME\" 1000 \"myaddress\" \"changeaddress\" 4")
            + HelpExampleCli("issue", "\"ASSET_NAME\" 1000 \"myaddress\" \"changeaddress\" 2 true")
            + HelpExampleCli("issue", "\"ASSET_NAME\" 1000 \"myaddress\" \"changeaddress\" 8 false true QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E")
            + HelpExampleCli("issue", "\"ASSET_NAME/SUB_ASSET\" 1000 \"myaddress\" \"changeaddress\" 2 true")
            + HelpExampleCli("issue", "\"ASSET_NAME#uniquetag\"")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string assetName = request.params[0].get_str();
    AssetType assetType;
    std::string assetError = "";
    if (!IsAssetNameValid(assetName, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + assetName + std::string("\nError: ") + assetError);
    }

    // Push the user to use the issue restrictd rpc call if they are trying to issue a restricted asset
    if (assetType == AssetType::RESTRICTED) {
        throw (JSONRPCError(RPC_INVALID_PARAMETER, std::string("Use the rpc call issuerestricted to issue a restricted asset")));
    }

    // Push the user to use the issue restrictd rpc call if they are trying to issue a restricted asset
    if (assetType == AssetType::QUALIFIER || assetType == AssetType::SUB_QUALIFIER  ) {
        throw (JSONRPCError(RPC_INVALID_PARAMETER, std::string("Use the rpc call issuequalifierasset to issue a qualifier asset")));
    }

    // Mineable assets are created by a registration
    if (assetType == AssetType::MINEABLE) {
        throw (JSONRPCError(RPC_INVALID_PARAMETER, std::string("Use the rpc call issuemineable to issue a mineable asset")));
    }

    // Check for unsupported asset types
    if (assetType == AssetType::VOTE || assetType == AssetType::REISSUE || assetType == AssetType::OWNER || assetType == AssetType::INVALID) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType));
    }

    CAmount nAmount = COIN;
    if (!request.params[1].isNull())
        nAmount = AmountFromValue(request.params[1]);

    std::string address = "";
    if (!request.params[2].isNull())
        address = request.params[2].get_str();

    if (!address.empty()) {
        CTxDestination destination = DecodeDestination(address);
        if (!IsValidDestination(destination)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + address);
        }
    } else {
        // Create a new address
        std::string strAccount;

        if (!pwallet->IsLocked()) {
            pwallet->TopUpKeyPool();
        }

        // Generate a new key that is added to wallet
        CPubKey newKey;
        if (!pwallet->GetKeyFromPool(newKey)) {
            throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
        }
        CKeyID keyID = newKey.GetID();

        pwallet->SetAddressBook(keyID, strAccount, "receive");

        address = EncodeDestination(keyID);
    }

    std::string change_address = "";
    if (!request.params[3].isNull()) {
        change_address = request.params[3].get_str();
        if (!change_address.empty()) {
            CTxDestination destination = DecodeDestination(change_address);
            if (!IsValidDestination(destination)) {
                throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,
                                   std::string("Invalid Change Address: Invalid Raven address: ") + change_address);
            }
        }
    }

    int units = 0;
    if (!request.params[4].isNull())
        units = request.params[4].get_int();

    bool reissuable = assetType != AssetType::UNIQUE && assetType != AssetType::MSGCHANNEL && assetType != AssetType::QUALIFIER && assetType != AssetType::SUB_QUALIFIER;
    if (!request.params[5].isNull())
        reissuable = request.params[5].get_bool();

    bool has_ipfs = false;
    if (!request.params[6].isNull())
        has_ipfs = request.params[6].get_bool();

    // Check the ipfs
    std::string ipfs_hash = "";
    bool fMessageCheck = false;
    if (!request.params[7].isNull() && has_ipfs) {
        fMessageCheck = true;
        ipfs_hash = request.params[7].get_str();
    }

    // Check the message data
    std::string ipfs_data;
    if (fMessageCheck)
        ipfs_data = ParseIssueHashParam(ipfs_hash);

    const std::string permanent = ParseAssetHashParam(request.params[8], "permanent_ipfs_hash");
    const AssetV2Options options(request.params[9]);

    // check for required unique asset params
    if ((assetType == AssetType::UNIQUE || assetType == AssetType::MSGCHANNEL) && (nAmount != COIN || units != 0 || reissuable)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid parameters for issuing a unique asset."));
    }

    // check for required unique asset params
    if ((assetType == AssetType::QUALIFIER || assetType == AssetType::SUB_QUALIFIER) && (nAmount < QUALIFIER_ASSET_MIN_AMOUNT || nAmount > QUALIFIER_ASSET_MAX_AMOUNT  || units != 0 || reissuable)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid parameters for issuing a qualifier asset."));
    }

    CNewAsset asset(assetName, nAmount, units, reissuable ? 1 : 0, has_ipfs ? 1 : 0, ipfs_data);
    ApplyIssueOptions(asset, options, permanent);

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;

    CCoinControl crtl;
    crtl.destChange = DecodeDestination(change_address);

    // Create the Transaction
    if (!CreateAssetTransaction(pwallet, crtl, asset, address, error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue issueunique(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 2 || request.params.size() > 7)
        throw std::runtime_error(
                "issueunique \"root_name\" [asset_tags] ( [ipfs_hashes] ) \"( to_address )\" \"( change_address )\" ( [permanent_ipfs_hashes] ) ( options )\n"
                + AssetActivationWarning() +
                "\nIssue unique asset(s).\n"
                "root_name must be an asset you own.\n"
                "An asset will be created for each element of asset_tags.\n"
                "If provided ipfs_hashes must be the same length as asset_tags.\n"
                "Five (5) RVN will be burned for each asset created.\n"

                "\nArguments:\n"
                "1. \"root_name\"             (string, required) name of the asset the unique asset(s) are being issued under\n"
                "2. \"asset_tags\"            (array, required) the unique tag for each asset which is to be issued\n"
                "3. \"ipfs_hashes\"           (array, optional) ipfs hashes or txid hashes corresponding to each supplied tag (should be same size as \"asset_tags\")\n"
                "4. \"to_address\"            (string, optional, default=\"\"), address assets will be sent to, if it is empty, address will be generated for you\n"
                "5. \"change_address\"        (string, optional, default=\"\"), address the the rvn change will be sent to, if it is empty, change address will be generated for you\n"
                "6. \"permanent_ipfs_hashes\" (array, optional) hashes that can never be changed, one for each tag, \"\" for none (assets_v2)\n"
                "7. options                 (object, optional)\n"
                + std::string(ASSET_V2_OPTIONS_HELP) +

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("issueunique", "\"MY_ASSET\" \'[\"primo\",\"secundo\"]\'")
                + HelpExampleCli("issueunique", "\"MY_ASSET\" \'[\"primo\",\"secundo\"]\' \'[\"first_hash\",\"second_hash\"]\'")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);


    const std::string rootName = request.params[0].get_str();
    AssetType assetType;
    std::string assetError = "";
    if (!IsAssetNameValid(rootName, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + rootName  + std::string("\nError: ") + assetError);
    }
    if (assetType != AssetType::ROOT && assetType != AssetType::SUB) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Root asset must be a regular top-level or sub-asset."));
    }

    const UniValue& assetTags = request.params[1];
    if (!assetTags.isArray() || assetTags.size() < 1) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Asset tags must be a non-empty array."));
    }

    const UniValue& ipfsHashes = request.params[2];
    if (!ipfsHashes.isNull()) {
        if (!ipfsHashes.isArray() || ipfsHashes.size() != assetTags.size()) {
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("If provided, IPFS hashes must be an array of the same size as the asset tags array."));
        }
    }

    std::string address = "";
    if (!request.params[3].isNull())
        address = request.params[3].get_str();

    if (!address.empty()) {
        CTxDestination destination = DecodeDestination(address);
        if (!IsValidDestination(destination)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + address);
        }
    } else {
        // Create a new address
        std::string strAccount;

        if (!pwallet->IsLocked()) {
            pwallet->TopUpKeyPool();
        }

        // Generate a new key that is added to wallet
        CPubKey newKey;
        if (!pwallet->GetKeyFromPool(newKey)) {
            throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
        }
        CKeyID keyID = newKey.GetID();

        pwallet->SetAddressBook(keyID, strAccount, "receive");

        address = EncodeDestination(keyID);
    }

    std::string changeAddress = "";
    if (!request.params[4].isNull())
        changeAddress = request.params[4].get_str();
    if (!changeAddress.empty()) {
        CTxDestination destination = DecodeDestination(changeAddress);
        if (!IsValidDestination(destination)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,
                               std::string("Invalid Change Address: Invalid Raven address: ") + changeAddress);
        }
    }

    const UniValue& permanentHashes = request.params[5];
    if (!permanentHashes.isNull() && (!permanentHashes.isArray() || permanentHashes.size() != assetTags.size()))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("If provided, permanent IPFS hashes must be an array of the same size as the asset tags array."));

    // One version for the whole transaction (F-3)
    const AssetV2Options options(request.params[6]);
    bool fFeature = options.fMetadataMutable || options.fRemintable || options.UsesV3();
    for (unsigned int i = 0; i < assetTags.size(); i++) {
        if (!permanentHashes.isNull() && !ParseAssetHashParam(permanentHashes[i], "permanent_ipfs_hashes").empty())
            fFeature = true;
        if (!ipfsHashes.isNull() && ipfsHashes[i].isStr() && ipfsHashes[i].get_str().size() == 59)
            fFeature = true;
    }
    const bool fVersion2 = options.UseV2(fFeature);

    std::vector<CNewAsset> assets;
    for (int i = 0; i < (int)assetTags.size(); i++) {
        std::string tag = assetTags[i].get_str();

        if (!IsUniqueTagValid(tag)) {
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unique asset tag is invalid: " + tag));
        }

        std::string assetName = GetUniqueAssetName(rootName, tag);
        CNewAsset asset;

        if (ipfsHashes.isNull())
        {
            asset = CNewAsset(assetName, UNIQUE_ASSET_AMOUNT, UNIQUE_ASSET_UNITS, UNIQUE_ASSETS_REISSUABLE, 0, "");
        }
        else
        {
            asset = CNewAsset(assetName, UNIQUE_ASSET_AMOUNT, UNIQUE_ASSET_UNITS, UNIQUE_ASSETS_REISSUABLE, 1,
                              DecodeAssetData(ipfsHashes[i].get_str()));
        }

        if (fVersion2) {
            asset.strIPFSHash = ipfsHashes.isNull() ? "" : ParseAssetHashParam(ipfsHashes[i], "ipfs_hashes");
            asset.nHasIPFS = asset.strIPFSHash.empty() ? 0 : 1;
            AssetV2Options assetOptions = options;
            assetOptions.nVersion = assetOptions.HasToll() ? 3 : 2;
            ApplyIssueOptions(asset, assetOptions, permanentHashes.isNull() ? "" : ParseAssetHashParam(permanentHashes[i], "permanent_ipfs_hashes"));
        }

        assets.push_back(asset);
    }

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;

    CCoinControl crtl;

    crtl.destChange = DecodeDestination(changeAddress);

    // Create the Transaction
    if (!CreateAssetTransaction(pwallet, crtl, assets, address, error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}
#endif

UniValue listassetbalancesbyaddress(const JSONRPCRequest& request)
{
    if (!fAssetIndex) {
        return "_This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur";
    }

    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 1)
        throw std::runtime_error(
            "listassetbalancesbyaddress \"address\" (onlytotal) (count) (start)\n"
            + AssetActivationWarning() +
            "\nReturns a list of all asset balances for an address.\n"

            "\nArguments:\n"
            "1. \"address\"                  (string, required) a raven address\n"
            "2. \"onlytotal\"                (boolean, optional, default=false) when false result is just a list of assets balances -- when true the result is just a single number representing the number of assets\n"
            "3. \"count\"                    (integer, optional, default=50000, MAX=50000) truncates results to include only the first _count_ assets found\n"
            "4. \"start\"                    (integer, optional, default=0) results skip over the first _start_ assets found (if negative it skips back from the end)\n"

            "\nResult:\n"
            "{\n"
            "  (asset_name) : (quantity),\n"
            "  ...\n"
            "}\n"


            "\nExamples:\n"
            + HelpExampleCli("listassetbalancesbyaddress", "\"myaddress\" false 2 0")
            + HelpExampleCli("listassetbalancesbyaddress", "\"myaddress\" true")
            + HelpExampleCli("listassetbalancesbyaddress", "\"myaddress\"")
        );

    ObserveSafeMode();

    std::string address = request.params[0].get_str();
    CTxDestination destination = DecodeDestination(address);
    if (!IsValidDestination(destination)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + address);
    }

    bool fOnlyTotal = false;
    if (request.params.size() > 1)
        fOnlyTotal = request.params[1].get_bool();

    size_t count = INT_MAX;
    if (request.params.size() > 2) {
        if (request.params[2].get_int() < 1)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "count must be greater than 1.");
        count = request.params[2].get_int();
    }

    long start = 0;
    if (request.params.size() > 3) {
        start = request.params[3].get_int();
    }

    if (!passetsdb)
        throw JSONRPCError(RPC_INTERNAL_ERROR, "asset db unavailable.");

    LOCK(cs_main);
    std::vector<std::pair<std::string, CAmount> > vecAssetAmounts;
    int nTotalEntries = 0;
    if (!passetsdb->AddressDir(vecAssetAmounts, nTotalEntries, fOnlyTotal, address, count, start))
        throw JSONRPCError(RPC_INTERNAL_ERROR, "couldn't retrieve address asset directory.");

    // If only the number of addresses is wanted return it
    if (fOnlyTotal) {
        return nTotalEntries;
    }

    UniValue result(UniValue::VOBJ);
    for (auto& pair : vecAssetAmounts) {
        result.push_back(Pair(pair.first, UnitValueFromAmount(pair.second, pair.first)));
    }

    return result;
}

UniValue getassetdata(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() != 1)
        throw std::runtime_error(
                "getassetdata \"asset_name\"\n"
                + AssetActivationWarning() +
                "\nReturns assets metadata if that asset exists\n"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) the name of the asset\n"

                "\nResult:\n"
                "{\n"
                "  name: (string),\n"
                "  amount: (number),\n"
                "  units: (number),\n"
                "  reissuable: (number),\n"
                "  has_ipfs: (number),\n"
                "  ipfs_hash: (hash), (only if has_ipfs = 1 and that data is a ipfs hash)\n"
                "  txid: (hash), (only if has_ipfs = 1 and that data is a txid hash)\n"
                "  verifier_string: (string)\n"
                "  version: (number), 1 or 2: the form of the record (assets_v2)\n"
                "  issue_version: (number), 1 or 2: the form it was issued with\n"
                "  metadata_mutable: (boolean), whether the metadata hash can be changed\n"
                "  remintable: (boolean), whether units sent to the burn-mint address can be minted again\n"
                "  permanent_ipfs_hash: (hash), (only if there is one and it is an ipfs hash)\n"
                "  permanent_txid: (hash), (only if there is one and it is a txid hash)\n"
                "  burned_total: (number), units ever sent to the burn-mint address\n"
                "  currently_burned: (number), of those, not minted again\n"
                "  reminted_total: (number),\n"
                "  circulating: (number), amount - currently_burned - consumed_total\n"
                "  consumable: (boolean), whether units sent to the consume address are consumed (assets_v3)\n"
                "  consumed_total: (number), units consumed, ever (assets_v3)\n"
                "  expiry_height: (number), a unique can't move from this height on but to be burned or consumed (only if it expires)\n"
                "  expired: (boolean), whether it has expired for the next block (only if it expires)\n"
                "  toll_amount: (number), coin paid per unit transferred (only for assets issued with a toll; 0: none)\n"
                "  toll_address: (string), who gets the tolls (an address, or the script in hex)\n"
                "  toll_holder: (string), the same as a script in hex\n"
                "  toll_amount_mutable: (boolean), whether the toll amount can still be lowered\n"
                "  toll_address_mutable: (boolean), whether toll_address can still be changed\n"
                "  toll_mode: (string), \"fixed\" or \"percentage\" (of the coin the seller receives; toll_amount is the floor)\n"
                "  toll_bps: (number), the percentage in basis points (0: fixed)\n"
                "  toll_bps_mutable: (boolean), whether toll_bps can still be lowered\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("getassetdata", "\"ASSET_NAME\"")
                + HelpExampleRpc("getassetdata", "\"ASSET_NAME\"")
        );


    std::string asset_name = request.params[0].get_str();

    LOCK(cs_main);
    UniValue result (UniValue::VOBJ);

    auto currentActiveAssetCache = GetCurrentAssetCache();
    if (currentActiveAssetCache) {
        CNewAsset asset;
        if (!currentActiveAssetCache->GetAssetMetaDataIfExists(asset_name, asset))
            return NullUniValue;

        // A mineable asset's supply is what its schedule has minted (tracked by the mineable registry)
        CMineableSchedule mineable;
        if (mineableRegistry.Get(asset.strName, mineable))
            asset.nAmount = mineable.Minted();

        result.push_back(Pair("name", asset.strName));
        result.push_back(Pair("amount", UnitValueFromAmount(asset.nAmount, asset.strName)));
        result.push_back(Pair("units", asset.units));
        result.push_back(Pair("reissuable", asset.nReissuable));
        result.push_back(Pair("has_ipfs", asset.nHasIPFS));

        if (asset.nHasIPFS) {
            PushAssetHash(result, "ipfs_hash", "txid", asset.strIPFSHash);
        }

        CNullAssetTxVerifierString verifier;
        if (currentActiveAssetCache->GetAssetVerifierStringIfExists(asset.strName, verifier)) {
            result.push_back(Pair("verifier_string", verifier.verifier_string));
        }

        result.push_back(Pair("version", (int)asset.nRecordVersion));
        result.push_back(Pair("issue_version", (int)asset.nIssueVersion));
        result.push_back(Pair("metadata_mutable", asset.IsMetadataMutable()));
        result.push_back(Pair("remintable", asset.IsRemintable()));
        if (!asset.strPermanentIPFSHash.empty())
            PushAssetHash(result, "permanent_ipfs_hash", "permanent_txid", asset.strPermanentIPFSHash);
        result.push_back(Pair("burned_total", UnitValueFromAmount(asset.nBurnedTotal, asset.strName)));
        result.push_back(Pair("currently_burned", UnitValueFromAmount(asset.nCurrentlyBurned, asset.strName)));
        result.push_back(Pair("reminted_total", UnitValueFromAmount(asset.nBurnedTotal - asset.nCurrentlyBurned, asset.strName)));
        result.push_back(Pair("circulating", UnitValueFromAmount(asset.nAmount - asset.nCurrentlyBurned - asset.nConsumedTotal, asset.strName)));
        result.push_back(Pair("consumable", asset.nConsumable != 0));
        result.push_back(Pair("consumed_total", UnitValueFromAmount(asset.nConsumedTotal, asset.strName)));
        // assets_v3 (spec 9, Q-6): everything issued, and what is live (an expired unique counts nothing)
        const bool fExpired = asset.IsExpiredAt(chainActive.Height() + 1);
        result.push_back(Pair("total_issued", UnitValueFromAmount(asset.nAmount, asset.strName)));
        result.push_back(Pair("active_supply", UnitValueFromAmount(fExpired ? 0 : asset.nAmount - asset.nCurrentlyBurned - asset.nConsumedTotal, asset.strName)));
        if (asset.nExpiryHeight > 0) {
            result.push_back(Pair("expiry_height", asset.nExpiryHeight));
            result.push_back(Pair("expired", fExpired));
            // RN-2, RI-1: renewable before this height; from it on the name may be issued again
            result.push_back(Pair("grace_end_height", (int64_t)asset.nExpiryHeight + GetUniqueGraceBlocks()));
            result.push_back(Pair("renewable", !asset.IsPastGraceAt(chainActive.Height() + 1, GetUniqueGraceBlocks())));
        }
        if (asset.nGenerationHeight > 0)
            result.push_back(Pair("generation_height", asset.nGenerationHeight));
        if (asset.HasTollData()) {
            AddTollToUniv(asset.nTollAmount, asset.strTollHolder, asset.nTollAmountMutable != 0, asset.nTollHolderMutable != 0, result);
            result.push_back(Pair("toll_mode", asset.nTollBps ? "percentage" : "fixed"));
            result.push_back(Pair("toll_bps", (int)asset.nTollBps));
            result.push_back(Pair("toll_bps_mutable", asset.nTollBpsMutable != 0));
            if (asset.nTollMin > 0)
                result.push_back(Pair("toll_min", ValueFromAmount(asset.nTollMin)));
        }

        return result;
    }

    return NullUniValue;
}

template <class Iter, class Incr>
void safe_advance(Iter& curr, const Iter& end, Incr n)
{
    size_t remaining(std::distance(curr, end));
    if (remaining < n)
    {
        n = remaining;
    }
    std::advance(curr, n);
};

#ifdef ENABLE_WALLET
UniValue listmyassets(const JSONRPCRequest &request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() > 5)
        throw std::runtime_error(
                "listmyassets \"( asset )\" ( verbose ) ( count ) ( start ) (confs) \n"
                + AssetActivationWarning() +
                "\nReturns a list of all asset that are owned by this wallet\n"

                "\nArguments:\n"
                "1. \"asset\"                    (string, optional, default=\"*\") filters results -- must be an asset name or a partial asset name followed by '*' ('*' matches all trailing characters)\n"
                "2. \"verbose\"                  (boolean, optional, default=false) when false results only contain balances -- when true results include outpoints\n"
                "3. \"count\"                    (integer, optional, default=ALL) truncates results to include only the first _count_ assets found\n"
                "4. \"start\"                    (integer, optional, default=0) results skip over the first _start_ assets found (if negative it skips back from the end)\n"
                "5. \"confs\"                    (integet, optional, default=0) results are skipped if they don't have this number of confirmations\n"

                "\nResult (verbose=false):\n"
                "{\n"
                "  (asset_name): balance,\n"
                "  ...\n"
                "}\n"

                "\nResult (verbose=true):\n"
                "{\n"
                "  (asset_name):\n"
                "    {\n"
                "      \"balance\": balance,\n"
                "      \"outpoints\":\n"
                "        [\n"
                "          {\n"
                "            \"txid\": txid,\n"
                "            \"vout\": vout,\n"
                "            \"amount\": amount\n"
                "          }\n"
                "          {...}, {...}\n"
                "        ]\n"
                "    }\n"
                "}\n"
                "{...}, {...}\n"

                "\nExamples:\n"
                + HelpExampleRpc("listmyassets", "")
                + HelpExampleCli("listmyassets", "ASSET")
                + HelpExampleCli("listmyassets", "\"ASSET*\" true 10 20")
                  + HelpExampleCli("listmyassets", "\"ASSET*\" true 10 20 1")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    std::string filter = "*";
    if (request.params.size() > 0)
        filter = request.params[0].get_str();

    if (filter == "")
        filter = "*";

    bool verbose = false;
    if (request.params.size() > 1)
        verbose = request.params[1].get_bool();

    size_t count = INT_MAX;
    if (request.params.size() > 2) {
        if (request.params[2].get_int() < 1)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "count must be greater than 1.");
        count = request.params[2].get_int();
    }

    long start = 0;
    if (request.params.size() > 3) {
        start = request.params[3].get_int();
    }

    int confs = 0;
    if (request.params.size() > 4) {
        confs = request.params[4].get_int();
    }

    // retrieve balances
    std::map<std::string, CAmount> balances;
    std::map<std::string, std::vector<COutput> > outputs;
    if (filter == "*") {
        if (!GetAllMyAssetBalances(pwallet, outputs, balances, confs))
            throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset balances. For all assets");
    }
    else if (filter.back() == '*') {
        std::vector<std::string> assetNames;
        filter.pop_back();
        if (!GetAllMyAssetBalances(pwallet, outputs, balances, confs, filter))
            throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset balances. For all assets");
    }
    else {
        if (!IsAssetNameValid(filter))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid asset name.");
        if (!GetAllMyAssetBalances(pwallet, outputs, balances, confs, filter))
            throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset balances. For all assets");
    }

    // pagination setup
    auto bal = balances.begin();
    if (start >= 0)
        safe_advance(bal, balances.end(), (size_t)start);
    else
        safe_advance(bal, balances.end(), balances.size() + start);
    auto end = bal;
    safe_advance(end, balances.end(), count);

    // generate output
    UniValue result(UniValue::VOBJ);
    if (verbose) {
        for (; bal != end && bal != balances.end(); bal++) {
            UniValue asset(UniValue::VOBJ);
            asset.push_back(Pair("balance", UnitValueFromAmount(bal->second, bal->first)));

            UniValue outpoints(UniValue::VARR);
            for (auto const& out : outputs.at(bal->first)) {
                UniValue tempOut(UniValue::VOBJ);
                tempOut.push_back(Pair("txid", out.tx->GetHash().GetHex()));
                tempOut.push_back(Pair("vout", (int)out.i));

                //
                // get amount for this outpoint
                CAmount txAmount = 0;
                auto it = pwallet->mapWallet.find(out.tx->GetHash());
                if (it == pwallet->mapWallet.end()) {
                    throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid or non-wallet transaction id");
                }
                const CWalletTx* wtx = out.tx;
                CTxOut txOut = wtx->tx->vout[out.i];
                std::string strAddress;
                if (CheckIssueDataTx(txOut, true)) {
                    CNewAsset asset;
                    if (!AssetFromScript(txOut.scriptPubKey, asset, strAddress, true))
                        throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset from script.");
                    txAmount = asset.nAmount;
                }
                else if (CheckReissueDataTx(txOut, true)) {
                    CReissueAsset asset;
                    if (!ReissueAssetFromScript(txOut.scriptPubKey, asset, strAddress, true))
                        throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset from script.");
                    txAmount = asset.nAmount;
                }
                else if (CheckTransferOwnerTx(txOut, true)) {
                    CAssetTransfer asset;
                    if (!TransferAssetFromScript(txOut.scriptPubKey, asset, strAddress, true))
                        throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset from script.");
                    txAmount = asset.nAmount;
                }
                else if (CheckOwnerDataTx(txOut, true)) {
                    std::string assetName;
                    if (!OwnerAssetFromScript(txOut.scriptPubKey, assetName, strAddress, true))
                        throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't get asset from script.");
                    txAmount = OWNER_ASSET_AMOUNT;
                }
                tempOut.push_back(Pair("amount", UnitValueFromAmount(txAmount, bal->first)));
                //
                //

                outpoints.push_back(tempOut);
            }
            asset.push_back(Pair("outpoints", outpoints));
            result.push_back(Pair(bal->first, asset));
        }
    }
    else {
        for (; bal != end && bal != balances.end(); bal++) {
            result.push_back(Pair(bal->first, UnitValueFromAmount(bal->second, bal->first)));
        }
    }
    return result;
}

#endif

UniValue listaddressesbyasset(const JSONRPCRequest &request)
{
    if (!fAssetIndex) {
        return "_This rpc call is not functional unless -assetindex is enabled. To enable, please run the wallet with -assetindex, this will require a reindex to occur";
    }

    if (request.fHelp || !AreAssetsDeployed() || request.params.size() > 4 || request.params.size() < 1)
        throw std::runtime_error(
                "listaddressesbyasset \"asset_name\" (onlytotal) (count) (start)\n"
                + AssetActivationWarning() +
                "\nReturns a list of all address that own the given asset (with balances)"
                "\nOr returns the total size of how many address own the given asset"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of asset\n"
                "2. \"onlytotal\"                (boolean, optional, default=false) when false result is just a list of addresses with balances -- when true the result is just a single number representing the number of addresses\n"
                "3. \"count\"                    (integer, optional, default=50000, MAX=50000) truncates results to include only the first _count_ assets found\n"
                "4. \"start\"                    (integer, optional, default=0) results skip over the first _start_ assets found (if negative it skips back from the end)\n"

                "\nResult:\n"
                "[ "
                "  (address): balance,\n"
                "  ...\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listaddressesbyasset", "\"ASSET_NAME\" false 2 0")
                + HelpExampleCli("listaddressesbyasset", "\"ASSET_NAME\" true")
                + HelpExampleCli("listaddressesbyasset", "\"ASSET_NAME\"")
        );

    LOCK(cs_main);

    std::string asset_name = request.params[0].get_str();
    bool fOnlyTotal = false;
    if (request.params.size() > 1)
        fOnlyTotal = request.params[1].get_bool();

    size_t count = INT_MAX;
    if (request.params.size() > 2) {
        if (request.params[2].get_int() < 1)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "count must be greater than 1.");
        count = request.params[2].get_int();
    }

    long start = 0;
    if (request.params.size() > 3) {
        start = request.params[3].get_int();
    }

    if (!IsAssetNameValid(asset_name))
        return "_Not a valid asset name";

    LOCK(cs_main);
    std::vector<std::pair<std::string, CAmount> > vecAddressAmounts;
    int nTotalEntries = 0;
    if (!passetsdb->AssetAddressDir(vecAddressAmounts, nTotalEntries, fOnlyTotal, asset_name, count, start))
        throw JSONRPCError(RPC_INTERNAL_ERROR, "couldn't retrieve address asset directory.");

    // If only the number of addresses is wanted return it
    if (fOnlyTotal) {
        return nTotalEntries;
    }

    UniValue result(UniValue::VOBJ);
    for (auto& pair : vecAddressAmounts) {
        result.push_back(Pair(pair.first, UnitValueFromAmount(pair.second, asset_name)));
    }


    return result;
}
#ifdef ENABLE_WALLET

UniValue transfer(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 3 || request.params.size() > 10)
        throw std::runtime_error(
                "transfer \"asset_name\" qty \"to_address\" \"message\" expire_time \"change_address\" \"asset_change_address\" \"expected_address\" replaceable not_before\n"
                + AssetActivationWarning() +
                "\nTransfers a quantity of an owned asset to a given address"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of asset\n"
                "2. \"qty\"                      (numeric, required) number of assets you want to send to the address\n"
                "3. \"to_address\"               (string, required) address to send the asset to\n"
                "4. \"message\"                  (string, optional) Once RIP5 is voted in ipfs hash or txid hash to send along with the transfer\n"
                "5. \"expire_time\"              (numeric, optional) UTC timestamp of when the message expires\n"
                "6. \"change_address\"       (string, optional, default = \"\") the transactions RVN change will be sent to this address\n"
                "7. \"asset_change_address\"     (string, optional, default = \"\") the transactions Asset change will be sent to this address\n"
                "8. \"expected_address\"     (string, optional) names: not on this branch, only null is accepted\n"
                "9. replaceable                (boolean, optional) RBF: not on this branch, only null is accepted\n"
                "10. not_before                (numeric, optional, default = 0) assets_v3: the output can't be spent before this block height (0: no lock)\n"
                "\nThe message may also be a CIDv1 (\"b...\") once assets_v3 is active.\n"

                "\nResult:\n"
                "txid"
                "[ \n"
                "txid\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("transfer", "\"ASSET_NAME\" 20 \"address\" \"\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\" 15863654")
                + HelpExampleCli("transfer", "\"ASSET_NAME\" 20 \"address\" \"\" 0 \"\" \"\" null null 2000000")
                + HelpExampleCli("transfer", "\"ASSET_NAME\" 20 \"address\" \"\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\" 15863654")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    std::string asset_name = request.params[0].get_str();

    if (IsAssetNameAQualifier(asset_name))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Please use the rpc call transferqualifierasset to send qualifier assets from this wallet.");

    CAmount nAmount = AmountFromValue(request.params[1]);

    std::string to_address = request.params[2].get_str();
    CTxDestination to_dest = DecodeDestination(to_address);
    if (!IsValidDestination(to_dest)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + to_address);
    }

    bool fMessageCheck = false;
    std::string message = "";
    if (request.params.size() > 3) {
        message = request.params[3].get_str();
        if (!message.empty())
            fMessageCheck = true;
    }

    int64_t expireTime = 0;
    if (!message.empty()) {
        if (request.params.size() > 4) {
            expireTime = request.params[4].get_int64();
        }
    }

    if (!message.empty() || expireTime > 0) {
        if (!AreMessagesDeployed()) {
            throw JSONRPCError(RPC_INVALID_PARAMS, std::string("Unable to send messages until Messaging RIP5 is enabled"));
        }
    }

    // CID-1: a CIDv1 message needs assets_v3
    std::string strMessageData;
    if (fMessageCheck && message.size() == 59 && message[0] == 'b') {
        EnsureAssetsV3Active();
        strMessageData = ParseAssetHashParam(UniValue(message), "message");
    } else {
        if (fMessageCheck)
            CheckIPFSTxidMessage(message, expireTime);
        strMessageData = DecodeAssetData(message);
    }

    std::string rvn_change_address = "";
    if (request.params.size() > 5) {
        rvn_change_address = request.params[5].get_str();
    }

    std::string asset_change_address = "";
    if (request.params.size() > 6) {
        asset_change_address = request.params[6].get_str();
    }

    // expected_address (names) and replaceable (RBF) come from other branches; not_before is the tenth argument as in
    // the merged tree, so only null is accepted for them here
    if ((request.params.size() > 7 && !request.params[7].isNull()) || (request.params.size() > 8 && !request.params[8].isNull()))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "expected_address and replaceable aren't on this branch: pass null");

    // NB: a lock above the next block's height
    int64_t nNotBefore = 0;
    if (request.params.size() > 9 && !request.params[9].isNull()) {
        nNotBefore = request.params[9].get_int64();
        if (nNotBefore < 0 || nNotBefore > 0x7fffffff)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "not_before must be a block height from 0 to 2147483647");
        if (nNotBefore > 0) {
            EnsureAssetsV3Active();
            if (nNotBefore <= chainActive.Height() + 1)
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("not_before must be above the next block's height (%d)", chainActive.Height() + 1));
        }
    }

    CTxDestination rvn_change_dest = DecodeDestination(rvn_change_address);
    if (!rvn_change_address.empty() && !IsValidDestination(rvn_change_dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("RVN change address must be a valid address. Invalid address: ") + rvn_change_address);

    CTxDestination asset_change_dest = DecodeDestination(asset_change_address);
    if (!asset_change_address.empty() && !IsValidDestination(asset_change_dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Asset change address must be a valid address. Invalid address: ") + asset_change_address);

    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    CAssetTransfer transfer(asset_name, nAmount, strMessageData, expireTime);
    transfer.nNotBefore = (int32_t)nNotBefore;

    vTransfers.emplace_back(std::make_pair(transfer, to_address));
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;

    CCoinControl ctrl;
    ctrl.destChange = rvn_change_dest;
    ctrl.assetDestChange = asset_change_dest;

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Do a validity check before commiting the transaction
    CheckRestrictedAssetTransferInputs(transaction, asset_name);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue transfermany(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 2 || request.params.size() > 6)
        throw std::runtime_error(
                "transfermany \"asset_name\" {\"address\":qty,...} ( \"message\" expire_time \"change_address\" \"asset_change_address\" )\n"
                + AssetActivationWarning() +
                "\nTransfers an owned asset to several addresses in one transaction, like sendmany does with RVN"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of asset\n"
                "2. \"amounts\"                  (string, required) a json object with addresses and quantities\n"
                "    {\n"
                "      \"address\":qty           (numeric or string) the raven address is the key, the quantity of the asset it gets is the value\n"
                "      ,...\n"
                "    }\n"
                "3. \"message\"                  (string, optional) ipfs hash or txid hash to send along with every transfer\n"
                "4. \"expire_time\"              (numeric, optional) UTC timestamp of when the message expires\n"
                "5. \"change_address\"           (string, optional, default = \"\") the transactions RVN change will be sent to this address\n"
                "6. \"asset_change_address\"     (string, optional, default = \"\") the transactions Asset change will be sent to this address\n"

                "\nResult:\n"
                "\"txid\"                        (string) the transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("transfermany", "\"ASSET_NAME\" \"{\\\"address1\\\":20,\\\"address2\\\":5}\"")
                + HelpExampleRpc("transfermany", "\"ASSET_NAME\", {\"address1\":20,\"address2\":5}")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    const std::string asset_name = request.params[0].get_str();
    if (IsAssetNameAQualifier(asset_name))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Please use the rpc call transferqualifier to send qualifier assets from this wallet.");

    const UniValue& amounts = request.params[1].get_obj();
    const std::vector<std::string> addresses = amounts.getKeys();
    if (addresses.empty())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "amounts must not be empty");

    const std::string message = request.params[2].isNull() ? "" : request.params[2].get_str();
    const int64_t expireTime = message.empty() || request.params[3].isNull() ? 0 : request.params[3].get_int64();
    if (!message.empty()) {
        if (!AreMessagesDeployed())
            throw JSONRPCError(RPC_INVALID_PARAMS, std::string("Unable to send messages until Messaging RIP5 is enabled"));
        CheckIPFSTxidMessage(message, expireTime);
    }

    CCoinControl ctrl;
    if (!request.params[4].isNull() && !request.params[4].get_str().empty()) {
        ctrl.destChange = DecodeDestination(request.params[4].get_str());
        if (!IsValidDestination(ctrl.destChange))
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("RVN change address must be a valid address. Invalid address: ") + request.params[4].get_str());
    }
    if (!request.params[5].isNull() && !request.params[5].get_str().empty()) {
        ctrl.assetDestChange = DecodeDestination(request.params[5].get_str());
        if (!IsValidDestination(ctrl.assetDestChange))
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Asset change address must be a valid address. Invalid address: ") + request.params[5].get_str());
    }

    std::set<CTxDestination> destinations;
    std::vector<std::pair<CAssetTransfer, std::string>> vTransfers;
    CAmount total = 0;
    for (size_t i = 0; i < addresses.size(); i++) {
        const CTxDestination dest = DecodeDestination(addresses[i]);
        if (!IsValidDestination(dest))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + addresses[i]);
        if (!destinations.insert(dest).second)
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid parameter, duplicated address: ") + addresses[i]);

        // By position, find_value() would return the first of two equal keys
        const CAmount nAmount = AmountFromValue(amounts[i]);
        if (nAmount <= 0)
            throw JSONRPCError(RPC_TYPE_ERROR, "Invalid amount for send");
        total += nAmount;
        if (!MoneyRange(total))
            throw JSONRPCError(RPC_TYPE_ERROR, "Amount out of range");

        vTransfers.emplace_back(CAssetTransfer(asset_name, nAmount, DecodeAssetData(message), expireTime), addresses[i]);
    }

    std::pair<int, std::string> error;
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Do a validity check before commiting the transaction
    CheckRestrictedAssetTransferInputs(transaction, asset_name);

    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    return txid;
}

UniValue consume(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 2 || request.params.size() > 6)
        throw std::runtime_error(
                "consume \"asset_name\" qty ( \"memo\" \"change_address\" \"asset_change_address\" \"reason\" )\n"
                + AssetActivationWarning() +
                "\nConsumes units of a consumable asset (assets_v3): sends them to the chain's consume address, where they are\n"
                "destroyed for good and counted in the asset's consumed_total.\n"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) a consumable asset\n"
                "2. qty                        (numeric, required) units to consume\n"
                "3. \"memo\"                     (string, optional) an IPFS hash (CIDv0 or CIDv1) or a txid, kept with the consumption\n"
                "4. \"change_address\"           (string, optional) coin change\n"
                "5. \"asset_change_address\"     (string, optional) asset change\n"
                "6. \"reason\"                   (string, optional) up to 28 bytes: the explicit form (CS-13), sent to the global burn\n"
                "                               address with the reason; releases without assets_v3 see a burn. Not with a memo\n"

                "\nResult:\n"
                "\"txid\"                       (string) the transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("consume", "\"TICKET\" 1")
                + HelpExampleCli("consume", "\"TICKET\" 1 \"\" \"\" \"\" \"redeemed at gate 3\"")
                + HelpExampleRpc("consume", "\"TICKET\", 1, \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\"")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureAssetsV3Active();

    const std::string asset_name = request.params[0].get_str();
    const CNewAsset record = GetAssetRecord(asset_name);
    if (!record.nConsumable)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "asset is not consumable: " + asset_name);
    const CAmount nAmount = AmountFromValue(request.params[1]);
    if (nAmount <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "qty must be above 0");

    const std::string memo = request.params.size() > 2 ? ParseAssetHashParam(request.params[2], "memo") : std::string();
    const std::string change_address = request.params.size() > 3 && !request.params[3].isNull() ? request.params[3].get_str() : "";
    const std::string asset_change_address = request.params.size() > 4 && !request.params[4].isNull() ? request.params[4].get_str() : "";
    CTxDestination change_dest = DecodeDestination(change_address);
    if (!change_address.empty() && !IsValidDestination(change_dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid change address: " + change_address);
    CTxDestination asset_change_dest = DecodeDestination(asset_change_address);
    if (!asset_change_address.empty() && !IsValidDestination(asset_change_dest))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid asset change address: " + asset_change_address);

    const std::string reason = request.params.size() > 5 && !request.params[5].isNull() ? request.params[5].get_str() : "";
    if (reason.size() > MAX_CONSUME_REASON_SIZE)
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("reason is longer than %d bytes", (int)MAX_CONSUME_REASON_SIZE));
    const bool fExplicit = request.params.size() > 5 && !request.params[5].isNull();
    if (fExplicit && !memo.empty())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "an explicit consumption carries a reason, not a memo");

    std::vector<std::pair<CAssetTransfer, std::string> > vTransfers;
    if (fExplicit) {
        CAssetTransfer transfer(asset_name, nAmount, "", 0);
        transfer.fConsume = true;
        transfer.strConsumeReason = reason;
        vTransfers.emplace_back(transfer, GetParams().GlobalBurnAddress());
    } else {
        vTransfers.emplace_back(CAssetTransfer(asset_name, nAmount, memo, 0), GetParams().ConsumeAddress());
    }
    std::pair<int, std::string> error;
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    CCoinControl ctrl;
    ctrl.destChange = change_dest;
    ctrl.assetDestChange = asset_change_dest;
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);
    CheckRestrictedAssetTransferInputs(transaction, asset_name);
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);
    return txid;
}

UniValue renewunique(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
                "renewunique \"asset_name\" blocks ( \"to_address\" )\n"
                + AssetActivationWarning() +
                "\nRenews an expiring unique asset of the wallet (assets_v3 RN): its expiry moves to max(expiry, next block) + blocks.\n"
                "Allowed until the grace period after the expiry ends (getassetdata: grace_end_height). Burns what an issue with\n"
                "that duration costs.\n"

                "\nArguments:\n"
                "1. \"asset_name\"   (string, required) the unique, e.g. \"ACME#ticket\"\n"
                "2. blocks         (numeric, required) 1 to 2147483647\n"
                "3. \"to_address\"   (string, optional) where the unique goes; default a new address of the wallet\n"

                "\nResult:\n"
                "\"txid\"           (string) the transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("renewunique", "\"ACME#ticket\" 52560")
                + HelpExampleRpc("renewunique", "\"ACME#ticket\", 52560")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);
    EnsureAssetsV3Active();

    const std::string asset_name = request.params[0].get_str();
    const CNewAsset record = GetAssetRecord(asset_name);
    if (record.nExpiryHeight <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "asset doesn't expire: " + asset_name);
    if (record.IsPastGraceAt(chainActive.Height() + 1, GetUniqueGraceBlocks()))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "the grace period of " + asset_name + " is over: it can't be renewed");
    const int64_t nBlocks = request.params[1].get_int64();
    if (nBlocks < 1 || nBlocks > 0x7fffffff ||
        (int64_t)std::max(record.nExpiryHeight, chainActive.Height() + 1) + nBlocks > 0x7fffffff)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "blocks out of range");

    std::string to_address;
    if (request.params.size() > 2 && !request.params[2].isNull()) {
        to_address = request.params[2].get_str();
        if (!IsValidDestination(DecodeDestination(to_address)))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid address: " + to_address);
    } else {
        pwallet->TopUpKeyPool();
        CPubKey newKey;
        if (!pwallet->GetKeyFromPool(newKey))
            throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
        pwallet->SetAddressBook(newKey.GetID(), "", "receive");
        to_address = EncodeDestination(newKey.GetID());
    }

    CAssetTransfer transfer(asset_name, UNIQUE_ASSET_AMOUNT, "", 0);
    transfer.nRenewBlocks = (int32_t)nBlocks;
    std::vector<std::pair<CAssetTransfer, std::string> > vTransfers;
    vTransfers.emplace_back(transfer, to_address);
    std::pair<int, std::string> error;
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    CCoinControl ctrl;
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);
    return txid;
}

UniValue listlockedassets(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 0)
        throw std::runtime_error(
                "listlockedassets\n"
                "\nLists the wallet's asset outputs with a \"not before\" lock (assets_v3) that can't be spent yet.\n"
                "\nResult:\n"
                "[ { \"txid\", \"vout\", \"asset\", \"amount\", \"address\", \"not_before\", \"blocks_left\" } ]\n"
                "\nExamples:\n"
                + HelpExampleCli("listlockedassets", "")
                + HelpExampleRpc("listlockedassets", "")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;
    LOCK2(cs_main, pwallet->cs_wallet);

    UniValue result(UniValue::VARR);
    const int nAssetsV3Height = GetAssetsV3Height(chainActive.Tip());
    if (nAssetsV3Height < 0)
        return result;
    const int nNext = chainActive.Height() + 1;
    for (const auto& entry : pwallet->mapWallet) {
        const CWalletTx& wtx = entry.second;
        const int nDepth = wtx.GetDepthInMainChain();
        if (nDepth < 0 || (nDepth == 0 && !wtx.InMempool()))
            continue;
        const int nCoinHeight = nDepth > 0 ? chainActive.Height() - nDepth + 1 : MEMPOOL_HEIGHT;
        if (!IsAssetsV3Coin(nCoinHeight, nAssetsV3Height))
            continue;
        for (unsigned int i = 0; i < wtx.tx->vout.size(); i++) {
            const CTxOut& out = wtx.tx->vout[i];
            const int32_t nNotBefore = GetTransferNotBefore(out.scriptPubKey);
            if (nNotBefore <= nNext || pwallet->IsSpent(entry.first, i) || pwallet->IsMine(out) == ISMINE_NO)
                continue;
            CAssetOutputEntry data;
            if (!GetAssetData(out.scriptPubKey, data, true))
                continue;
            UniValue obj(UniValue::VOBJ);
            obj.push_back(Pair("txid", entry.first.GetHex()));
            obj.push_back(Pair("vout", (int)i));
            obj.push_back(Pair("asset", data.assetName));
            obj.push_back(Pair("amount", UnitValueFromAmount(data.nAmount, data.assetName)));
            obj.push_back(Pair("address", EncodeDestination(data.destination)));
            obj.push_back(Pair("not_before", nNotBefore));
            obj.push_back(Pair("blocks_left", nNotBefore - nNext));
            result.push_back(obj);
        }
    }
    return result;
}

UniValue transferfromaddresses(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 4 || request.params.size() > 8)
        throw std::runtime_error(
            "transferfromaddresses \"asset_name\" [\"from_addresses\"] qty \"to_address\" \"message\" expire_time \"rvn_change_address\" \"asset_change_address\"\n"
            + AssetActivationWarning() +
            "\nTransfer a quantity of an owned asset in specific address(es) to a given address"

            "\nArguments:\n"
            "1. \"asset_name\"               (string, required) name of asset\n"
            "2. \"from_addresses\"           (array, required) list of from addresses to send from\n"
            "3. \"qty\"                      (numeric, required) number of assets you want to send to the address\n"
            "4. \"to_address\"               (string, required) address to send the asset to\n"
            "5. \"message\"                  (string, optional) Once RIP5 is voted in ipfs hash or txid hash to send along with the transfer\n"
            "6. \"expire_time\"              (numeric, optional) UTC timestamp of when the message expires\n"
            "7. \"rvn_change_address\"       (string, optional, default = \"\") the transactions RVN change will be sent to this address\n"
            "8. \"asset_change_address\"     (string, optional, default = \"\") the transactions Asset change will be sent to this address\n"

            "\nResult:\n"
            "txid"
            "[ \n"
                "txid\n"
                "]\n"

            "\nExamples:\n"
            + HelpExampleCli("transferfromaddresses", "\"ASSET_NAME\" \'[\"fromaddress1\", \"fromaddress2\"]\' 20 \"to_address\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\" 154652365")
            + HelpExampleRpc("transferfromaddresses", "\"ASSET_NAME\" \'[\"fromaddress1\", \"fromaddress2\"]\' 20 \"to_address\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\" 154652365")
            );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    std::string asset_name = request.params[0].get_str();

    const UniValue& from_addresses = request.params[1];

    if (!from_addresses.isArray() || from_addresses.size() < 1) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("From addresses must be a non-empty array."));
    }

    std::set<std::string> setFromDestinations;

    // Add the given array of addresses into the set of destinations
    for (int i = 0; i < (int) from_addresses.size(); i++) {
        std::string address = from_addresses[i].get_str();
        CTxDestination dest = DecodeDestination(address);
        if (!IsValidDestination(dest))
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("From addresses must be valid addresses. Invalid address: ") + address);

        setFromDestinations.insert(address);
    }

    CAmount nAmount = AmountFromValue(request.params[2]);

    std::string address = request.params[3].get_str();

    bool fMessageCheck = false;
    std::string message = "";
    if (request.params.size() > 4) {
        message = request.params[4].get_str();
        if (!message.empty())
            fMessageCheck = true;
    }

    int64_t expireTime = 0;
    if (!message.empty()) {
        if (request.params.size() > 5) {
            expireTime = request.params[5].get_int64();
        }
    }

    if (fMessageCheck)
        CheckIPFSTxidMessage(message, expireTime);

    std::string rvn_change_address = "";
    if (request.params.size() > 6) {
        rvn_change_address = request.params[6].get_str();
    }

    std::string asset_change_address = "";
    if (request.params.size() > 7) {
        asset_change_address = request.params[7].get_str();
    }

    CTxDestination rvn_change_dest = DecodeDestination(rvn_change_address);
    if (!rvn_change_address.empty() && !IsValidDestination(rvn_change_dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("RVN change address must be a valid address. Invalid address: ") + rvn_change_address);

    CTxDestination asset_change_dest = DecodeDestination(asset_change_address);
    if (!asset_change_address.empty() && !IsValidDestination(asset_change_dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Asset change address must be a valid address. Invalid address: ") + asset_change_address);

    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    vTransfers.emplace_back(std::make_pair(CAssetTransfer(asset_name, nAmount, DecodeAssetData(message), expireTime), address));
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;

    CCoinControl ctrl;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);

    // Set the change addresses
    ctrl.destChange = rvn_change_dest;
    ctrl.assetDestChange = asset_change_dest;

    if (!mapAssetCoins.count(asset_name)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Wallet doesn't own the asset_name: " + asset_name));
    }

    // Add all the asset outpoints that match the set of given from addresses
    for (const auto& out : mapAssetCoins.at(asset_name)) {
        // Get the address that the coin resides in, because to send a valid message. You need to send it to the same address that it currently resides in.
        CTxDestination dest;
        ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest);

        if (setFromDestinations.count(EncodeDestination(dest)))
            ctrl.SelectAsset(COutPoint(out.tx->GetHash(), out.i));
    }

    std::vector<COutPoint> outs;
    ctrl.ListSelectedAssets(outs);
    if (!outs.size()) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("No asset outpoints are selected from the given addresses, failed to create the transaction"));
    }

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
    throw JSONRPCError(error.first, error.second);

    // Do a validity check before commiting the transaction
    CheckRestrictedAssetTransferInputs(transaction, asset_name);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
    throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue transferfromaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 4 || request.params.size() > 8)
        throw std::runtime_error(
                "transferfromaddress \"asset_name\" \"from_address\" qty \"to_address\" \"message\" expire_time \"rvn_change_address\" \"asset_change_address\"\n"
                + AssetActivationWarning() +
                "\nTransfer a quantity of an owned asset in a specific address to a given address"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of asset\n"
                "2. \"from_address\"             (string, required) address that the asset will be transferred from\n"
                "3. \"qty\"                      (numeric, required) number of assets you want to send to the address\n"
                "4. \"to_address\"               (string, required) address to send the asset to\n"
                "5. \"message\"                  (string, optional) Once RIP5 is voted in ipfs hash or txid hash to send along with the transfer\n"
                "6. \"expire_time\"              (numeric, optional) UTC timestamp of when the message expires\n"
                "7. \"rvn_change_address\"       (string, optional, default = \"\") the transaction RVN change will be sent to this address\n"
                "8. \"asset_change_address\"     (string, optional, default = \"\") the transaction Asset change will be sent to this address\n"

                "\nResult:\n"
                "txid"
                "[ \n"
                "txid\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("transferfromaddress", "\"ASSET_NAME\" \"fromaddress\" 20 \"address\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\", 156545652")
                + HelpExampleRpc("transferfromaddress", "\"ASSET_NAME\" \"fromaddress\" 20 \"address\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\", 156545652")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    std::string asset_name = request.params[0].get_str();

    std::string from_address = request.params[1].get_str();

    // Check to make sure the given from address is valid
    CTxDestination dest = DecodeDestination(from_address);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("From address must be valid addresses. Invalid address: ") + from_address);

    CAmount nAmount = AmountFromValue(request.params[2]);

    std::string address = request.params[3].get_str();


    bool fMessageCheck = false;
    std::string message = "";
    if (request.params.size() > 4) {

        message = request.params[4].get_str();
        if (!message.empty())
            fMessageCheck = true;
    }

    int64_t expireTime = 0;
    if (!message.empty()) {
        if (request.params.size() > 5) {
            expireTime = request.params[5].get_int64();
        }
    }

    if (fMessageCheck)
        CheckIPFSTxidMessage(message, expireTime);

    std::string rvn_change_address = "";
    if (request.params.size() > 6) {
        rvn_change_address = request.params[6].get_str();
    }

    std::string asset_change_address = "";
    if (request.params.size() > 7) {
        asset_change_address = request.params[7].get_str();
    }

    CTxDestination rvn_change_dest = DecodeDestination(rvn_change_address);
    if (!rvn_change_address.empty() && !IsValidDestination(rvn_change_dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("RVN change address must be a valid address. Invalid address: ") + rvn_change_address);

    CTxDestination asset_change_dest = DecodeDestination(asset_change_address);
    if (!asset_change_address.empty() && !IsValidDestination(asset_change_dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Asset change address must be a valid address. Invalid address: ") + asset_change_address);


    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    vTransfers.emplace_back(std::make_pair(CAssetTransfer(asset_name, nAmount, DecodeAssetData(message), expireTime), address));
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;

    CCoinControl ctrl;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);

    // Set the change addresses
    ctrl.destChange = rvn_change_dest;
    ctrl.assetDestChange = asset_change_dest;

    if (!mapAssetCoins.count(asset_name)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Wallet doesn't own the asset_name: " + asset_name));
    }

    // Add all the asset outpoints that match the given from addresses
    for (const auto& out : mapAssetCoins.at(asset_name)) {
        // Get the address that the coin resides in, because to send a valid message. You need to send it to the same address that it currently resides in.
        CTxDestination dest;
        ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest);

        if (from_address == EncodeDestination(dest))
            ctrl.SelectAsset(COutPoint(out.tx->GetHash(), out.i));
    }

    std::vector<COutPoint> outs;
    ctrl.ListSelectedAssets(outs);
    if (!outs.size()) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("No asset outpoints are selected from the given address, failed to create the transaction"));
    }

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Do a validity check before commiting the transaction
    CheckRestrictedAssetTransferInputs(transaction, asset_name);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}


UniValue reissue(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() > 9 || request.params.size() < 3)
        throw std::runtime_error(
                "reissue \"asset_name\" qty \"to_address\" \"change_address\" ( reissuable ) ( new_units) \"( new_ipfs )\" \"( permanent_ipfs )\" ( options )\n"
                + AssetActivationWarning() +
                "\nReissues a quantity of an asset to an owned address if you own the Owner Token"
                "\nCan change the reissuable flag during reissuance"
                "\nCan change the ipfs hash during reissuance"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of asset that is being reissued\n"
                "2. \"qty\"                      (numeric, required) number of assets to reissue\n"
                "3. \"to_address\"               (string, required) address to send the asset to\n"
                "4. \"change_address\"           (string, optional) address that the change of the transaction will be sent to\n"
                "5. \"reissuable\"               (boolean, optional, default=true), whether future reissuance is allowed\n"
                "6. \"new_units\"                (numeric, optional, default=-1), the new units that will be associated with the asset\n"
                "7. \"new_ipfs\"                 (string, optional, default=\"\"), whether to update the current ipfs hash or txid once RIP5 is active\n"
                "8. \"permanent_ipfs\"           (string, optional, default=\"\"), set the permanent ipfs hash or txid, if there is none yet (assets_v2)\n"
                "9. options                      (object, optional)\n"
                + std::string(ASSET_V2_OPTIONS_HELP) +

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("reissue", "\"ASSET_NAME\" 20 \"address\"")
                + HelpExampleRpc("reissue", "\"ASSET_NAME\" 20 \"address\" \"change_address\" \"true\" 8 \"Qmd286K6pohQcTKYqnS1YhWrCiS4gz7Xi34sdwMe9USZ7u\"")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    // To send a transaction the wallet must be unlocked
    EnsureWalletIsUnlocked(pwallet);

    // Get that paramaters
    std::string asset_name = request.params[0].get_str();
    CAmount nAmount = AmountFromValue(request.params[1]);
    std::string address = request.params[2].get_str();

    std::string changeAddress =  "";
    if (!request.params[3].isNull())
        changeAddress = request.params[3].get_str();

    bool reissuable = true;
    if (!request.params[4].isNull()) {
        reissuable = request.params[4].get_bool();
    }

    int newUnits = -1;
    if (!request.params[5].isNull()) {
        newUnits = request.params[5].get_int();
    }

    std::string newipfs = "";
    bool fMessageCheck = false;

    if (!request.params[6].isNull() && !(request.params.size() > 7 && request.params[6].get_str().empty())) {
        fMessageCheck = true;
        newipfs = request.params[6].get_str();
    }

    // Check the message data
    std::string newipfs_data;
    if (fMessageCheck)
        newipfs_data = ParseIssueHashParam(newipfs);

    CReissueAsset reissueAsset(asset_name, nAmount, newUnits, reissuable, newipfs_data);

    if (MakeReissueV2(reissueAsset, AssetV2Options(request.params[8]), ParseAssetHashParam(request.params[7], "permanent_ipfs"))) {
        UniValue result(UniValue::VARR);
        result.push_back(SendAssetUpdate(pwallet, reissueAsset, address, changeAddress));
        return result;
    }

    std::pair<int, std::string> error;
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;

    CCoinControl crtl;
    crtl.destChange = DecodeDestination(changeAddress);

    // Create the Transaction
    if (!CreateReissueAssetTransaction(pwallet, crtl, reissueAsset, address, error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    std::string strError = "";
    if (!ContextualCheckReissueAsset(passets, reissueAsset, strError, *transaction.tx.get(), AreAssetsV2Deployed()))
        throw JSONRPCError(RPC_INVALID_REQUEST, strError);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}
#endif

#ifdef ENABLE_WALLET
UniValue updatemetadata(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 5)
        throw std::runtime_error(
                "updatemetadata \"asset_name\" ( \"change_address\" ) ( \"new_ipfs\" ) ( \"permanent_ipfs\" ) ( options )\n"
                "\nChange the metadata of an asset without issuing units, if you own the owner token. Burns "
                + FormatMoney(GetParams().UpdateMetadataBurnAmount()) + " RVN.\n"
                "A unique asset (ROOT#TAG) is updated with the owner token of the root.\n"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of the asset\n"
                "2. \"change_address\"           (string, optional, default=\"\") address that the change and the owner token will be sent to\n"
                "3. \"new_ipfs\"                 (string, optional, default=\"\") the new ipfs hash or txid\n"
                "4. \"permanent_ipfs\"           (string, optional, default=\"\") set the permanent ipfs hash or txid, if there is none yet\n"
                "5. options                      (object, optional)\n"
                + std::string(ASSET_V2_OPTIONS_HELP) +

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("updatemetadata", "\"ASSET_NAME\" \"\" \"Qmd286K6pohQcTKYqnS1YhWrCiS4gz7Xi34sdwMe9USZ7u\"")
                + HelpExampleRpc("updatemetadata", "\"ASSET_NAME\", \"\", \"\", \"\", {\"metadata_mutable\": false}")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureAssetsV2Active();

    const CNewAsset record = GetAssetRecord(request.params[0].get_str());
    const std::string ipfs = ParseAssetHashParam(request.params[2], "new_ipfs");
    const std::string permanent = ParseAssetHashParam(request.params[3], "permanent_ipfs");
    const AssetV2Options options(request.params[4]);
    if (options.nVersion == 1)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "version 1 has no metadata update");

    EnsureWalletIsUnlocked(pwallet);
    const std::string change_address = ParseUpdateAddress(pwallet, request.params[1], "change_address");

    CReissueAsset update = MakeAssetUpdate(record, AssetUpdateOperation::METADATA, record.IsReissuable(), options);
    update.strIPFSHash = ipfs;
    update.strPermanentIPFSHash = permanent;

    return SendAssetUpdate(pwallet, update, change_address, change_address);
}

UniValue remint(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 5)
        throw std::runtime_error(
                "remint \"asset_name\" qty \"to_address\" ( \"change_address\" ) ( remintable )\n"
                "\nMint units again that were sent to the burn-mint address, if you own the owner token. Burns "
                + FormatMoney(GetParams().RemintAssetBurnAmount()) + " RVN.\n"
                "The total of the asset doesn't change. getassetdata shows what is currently burned.\n"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of the asset\n"
                "2. qty                          (numeric, required) number of units, at most currently_burned\n"
                "3. \"to_address\"               (string, required) address the units will be sent to\n"
                "4. \"change_address\"           (string, optional, default=\"\") address that the change and the owner token will be sent to\n"
                "5. remintable                   (boolean, optional, default=true) false: the asset can't be reminted any more, for good\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("remint", "\"ASSET_NAME\" 10 \"to_address\"")
                + HelpExampleRpc("remint", "\"ASSET_NAME\", 10, \"to_address\", \"\", false")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureAssetsV2Active();

    const CNewAsset record = GetAssetRecord(request.params[0].get_str());
    const CAmount nAmount = AmountFromValue(request.params[1]);
    const std::string to_address = request.params[2].get_str();
    if (!IsValidDestinationString(to_address))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address in to_address: ") + to_address);

    EnsureWalletIsUnlocked(pwallet);
    const std::string change_address = ParseUpdateAddress(pwallet, request.params[3], "change_address");

    CReissueAsset update = MakeAssetUpdate(record, AssetUpdateOperation::REMINT, record.IsReissuable(), AssetV2Options(NullUniValue));
    update.nAmount = nAmount;
    if (!request.params[4].isNull() && !request.params[4].get_bool())
        update.nRemintable = 0;

    return SendAssetUpdate(pwallet, update, to_address, change_address);
}
#endif

UniValue getburnaddresses(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
                "getburnaddresses\n"
                "\nReturns the addresses that asset operations burn RVN to, the global burn address, and the burn-mint address.\n"
                "Units of an asset sent to the burn-mint address can be minted again by its owner (remint, assets_v2).\n"

                "\nResult:\n"
                "{\n"
                "  \"issue_asset\": \"address\",\n"
                "  ...\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("getburnaddresses", "")
                + HelpExampleRpc("getburnaddresses", "")
        );

    const CChainParams& params = GetParams();
    UniValue result(UniValue::VOBJ);
    result.pushKV("issue_asset", params.IssueAssetBurnAddress());
    result.pushKV("issue_sub_asset", params.IssueSubAssetBurnAddress());
    result.pushKV("issue_unique_asset", params.IssueUniqueAssetBurnAddress());
    result.pushKV("issue_msg_channel_asset", params.IssueMsgChannelAssetBurnAddress());
    result.pushKV("issue_qualifier_asset", params.IssueQualifierAssetBurnAddress());
    result.pushKV("issue_sub_qualifier_asset", params.IssueSubQualifierAssetBurnAddress());
    result.pushKV("issue_restricted_asset", params.IssueRestrictedAssetBurnAddress());
    result.pushKV("issue_mineable_asset", params.IssueMineableAssetBurnAddress());
    result.pushKV("reissue_or_remint_asset", params.ReissueAssetBurnAddress());
    result.pushKV("add_null_qualifier_tag", params.AddNullQualifierTagBurnAddress());
    result.pushKV("global_burn_address", params.GlobalBurnAddress());
    result.pushKV("burn_mint_address", params.BurnMintAddress());
    result.pushKV("consume_address", params.ConsumeAddress());
    return result;
}

UniValue listassetconsumptions(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 3)
        throw std::runtime_error(
                "listassetconsumptions \"asset_name\" ( count start )\n"
                "\nLists the consumptions of an asset (assets_v3): its transfers to the consume address, and the explicit ones to the\n"
                "global burn address (CS-13). Needs -addressindex.\n"
                "\nArguments:\n"
                "1. \"asset_name\"   (string, required)\n"
                "2. count          (numeric, optional, default=50000) how many, from start\n"
                "3. start          (numeric, optional, default=0) the first to list (negative: from the end)\n"
                "\nResult:\n"
                "[ { \"txid\", \"vout\", \"height\", \"amount\", \"memo\" or \"reason\" (if any) } ]\n"
                "\nExamples:\n"
                + HelpExampleCli("listassetconsumptions", "\"TICKET\"")
                + HelpExampleRpc("listassetconsumptions", "\"TICKET\"")
        );

    if (!fAddressIndex)
        throw JSONRPCError(RPC_MISC_ERROR, "listassetconsumptions needs -addressindex");
    const std::string asset_name = request.params[0].get_str();
    int nCount = request.params.size() > 1 ? request.params[1].get_int() : 50000;
    int nStart = request.params.size() > 2 ? request.params[2].get_int() : 0;
    if (nCount < 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "count must be 0 or more");

    const CTxDestination dest = DecodeDestination(GetParams().ConsumeAddress());
    const CKeyID* keyID = boost::get<CKeyID>(&dest);
    if (!keyID)
        throw JSONRPCError(RPC_MISC_ERROR, "this network has no consume address");

    std::vector<std::pair<CAddressIndexKey, CAmount> > vIndex;
    if (!GetAddressIndex(uint160(*keyID), 1, asset_name, vIndex))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "No information available for the consume address");
    // CS-13: explicit consumptions are transfers to the global burn address with the consume suffix
    const CTxDestination burnDest = DecodeDestination(GetParams().GlobalBurnAddress());
    const CKeyID* burnKeyID = boost::get<CKeyID>(&burnDest);
    std::vector<std::pair<CAddressIndexKey, CAmount> > vBurnIndex;
    if (burnKeyID)
        GetAddressIndex(uint160(*burnKeyID), 1, asset_name, vBurnIndex);

    LOCK(cs_main);
    // The output as it is in its block (nullptr if not on the active chain)
    std::map<int, CBlock> mapBlocks;
    const auto Output = [&mapBlocks](const CAddressIndexKey& key) -> const CTxOut* {
        if (key.blockHeight < 0 || key.blockHeight > chainActive.Height())
            return nullptr;
        auto it = mapBlocks.find(key.blockHeight);
        if (it == mapBlocks.end()) {
            CBlock block;
            if (!ReadBlockFromDisk(block, chainActive[key.blockHeight], GetParams().GetConsensus()))
                return nullptr;
            it = mapBlocks.emplace(key.blockHeight, std::move(block)).first;
        }
        if (key.txindex >= it->second.vtx.size() || key.index >= it->second.vtx[key.txindex]->vout.size())
            return nullptr;
        return &it->second.vtx[key.txindex]->vout[key.index];
    };

    std::vector<std::pair<CAddressIndexKey, CAmount> > vReceived;
    for (const auto& entry : vIndex)
        if (!entry.first.spending && entry.second > 0)
            vReceived.push_back(entry);
    for (const auto& entry : vBurnIndex) {
        if (entry.first.spending || entry.second <= 0)
            continue;
        const CTxOut* out = Output(entry.first);
        std::string name;
        CAmount amount;
        if (out && AssetConsumeFromOutput(*out, name, amount))
            vReceived.push_back(entry);
    }
    std::sort(vReceived.begin(), vReceived.end(), [](const std::pair<CAddressIndexKey, CAmount>& a, const std::pair<CAddressIndexKey, CAmount>& b) {
        return std::make_tuple(a.first.blockHeight, a.first.txindex, a.first.index) < std::make_tuple(b.first.blockHeight, b.first.txindex, b.first.index);
    });
    if (nStart < 0)
        nStart = std::max(0, (int)vReceived.size() + nStart);

    UniValue result(UniValue::VARR);
    for (int i = nStart; i < (int)vReceived.size() && (int)result.size() < nCount; i++) {
        const CAddressIndexKey& key = vReceived[i].first;
        UniValue obj(UniValue::VOBJ);
        obj.push_back(Pair("txid", key.txhash.GetHex()));
        obj.push_back(Pair("vout", (int)key.index));
        obj.push_back(Pair("height", key.blockHeight));
        obj.push_back(Pair("amount", UnitValueFromAmount(vReceived[i].second, asset_name)));
        // The memo is the transfer's message, the reason that of an explicit consumption: read the block it is in
        if (const CTxOut* out = Output(key)) {
            CAssetTransfer transfer;
            std::string strAddress;
            if (TransferAssetFromScript(out->scriptPubKey, transfer, strAddress, true)) {
                if (transfer.fConsume)
                    obj.push_back(Pair("reason", transfer.strConsumeReason));
                else if (!transfer.message.empty())
                    obj.push_back(Pair("memo", EncodeAssetHashText(transfer.message)));
            }
        }
        result.push_back(obj);
    }
    return result;
}

UniValue getassetstatedigest(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 1)
        throw std::runtime_error(
                "getassetstatedigest ( verbose )\n"
                "\nFor tests: SHA256 over the sorted lines of the asset state (assets, owner tokens, tags, freezes, verifiers, mineable schedules).\n"

                "\nArguments:\n"
                "1. verbose    (boolean, optional, default=false) also return the lines\n"

                "\nResult:\n"
                "{\n"
                "  \"bestblock\": \"hash\",\n"
                "  \"digest\": \"hash\",\n"
                "  \"lines\": [...]   (only with verbose)\n"
                "}\n"
        );

    LOCK(cs_main);
    if (!passetsdb || !prestricteddb)
        throw JSONRPCError(RPC_INTERNAL_ERROR, "asset db unavailable.");

    std::vector<CDatabasedAssetData> assets;
    if (!passetsdb->AssetDir(assets)) // flushes first
        throw JSONRPCError(RPC_INTERNAL_ERROR, "couldn't retrieve asset directory.");

    std::vector<std::string> lines;
    for (const CDatabasedAssetData& data : assets)
        lines.push_back(AssetDigestLine(data.asset));

    const auto Holder = [](const std::string& address) {
        const CScript script = GetScriptForDestination(DecodeDestination(address));
        return HexStr(script.begin(), script.end());
    };
    std::vector<std::pair<std::string, std::string> > entries;
    prestricteddb->GetAllQualifierAddresses(entries);
    for (const auto& entry : entries)
        lines.push_back("T|" + entry.first + "|" + Holder(entry.second));
    entries.clear();
    prestricteddb->GetAllRestrictedAddresses(entries);
    for (const auto& entry : entries)
        lines.push_back("F|" + entry.first + "|" + Holder(entry.second));
    entries.clear();
    prestricteddb->GetAllVerifiers(entries);
    for (const auto& entry : entries)
        lines.push_back("V|" + entry.first + "|" + entry.second);
    std::vector<std::string> globals;
    prestricteddb->GetGlobalRestrictions(globals);
    for (const std::string& name : globals)
        lines.push_back("G|" + name);

    for (const auto& item : mineableRegistry.mapSchedules)
        lines.push_back(MineableDigestLine(item.second));

    // Owner tokens: the base of the output that holds each of them
    const int nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    std::unique_ptr<CCoinsViewCursor> pcursor(pcoinsdbview->Cursor());
    for (; pcursor->Valid(); pcursor->Next()) {
        COutPoint outpoint;
        Coin coin;
        if (!pcursor->GetKey(outpoint) || !pcursor->GetValue(coin))
            throw JSONRPCError(RPC_INTERNAL_ERROR, "unable to read the UTXO set");
        std::string name;
        CAmount nAmount;
        const CScript& script = coin.out.scriptPubKey;
        const bool fCoinAssetsV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
        if (!coin.IsAsset(fCoinAssetsV2) || !GetAssetInfoFromScript(script, name, nAmount, fCoinAssetsV2) || !IsAssetNameAnOwner(name))
            continue;
        size_t nBase = 25;
        int nBaseType;
        if (!script.GetAssetBase(nBaseType, nBase))
            nBase = 25; // the reading before assets_v2 credits any 25 bytes
        lines.push_back("O|" + name + "|" + HexStr(script.begin(), script.begin() + nBase));
    }

    UniValue result(UniValue::VOBJ);
    result.pushKV("bestblock", pcoinsTip->GetBestBlock().GetHex());
    result.pushKV("digest", AssetStateDigest(lines));
    if (request.params.size() > 0 && request.params[0].get_bool()) {
        std::sort(lines.begin(), lines.end());
        UniValue array(UniValue::VARR);
        for (const std::string& line : lines)
            array.push_back(line);
        result.pushKV("lines", array);
    }
    return result;
}

UniValue listassets(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() > 4)
        throw std::runtime_error(
                "listassets \"( asset )\" ( verbose ) ( count ) ( start )\n"
                + AssetActivationWarning() +
                "\nReturns a list of all assets\n"
                "\nThis could be a slow/expensive operation as it reads from the database\n"

                "\nArguments:\n"
                "1. \"asset\"                    (string, optional, default=\"*\") filters results -- must be an asset name or a partial asset name followed by '*' ('*' matches all trailing characters)\n"
                "2. \"verbose\"                  (boolean, optional, default=false) when false result is just a list of asset names -- when true results are asset name mapped to metadata\n"
                "3. \"count\"                    (integer, optional, default=ALL) truncates results to include only the first _count_ assets found\n"
                "4. \"start\"                    (integer, optional, default=0) results skip over the first _start_ assets found (if negative it skips back from the end)\n"

                "\nResult (verbose=false):\n"
                "[\n"
                "  asset_name,\n"
                "  ...\n"
                "]\n"

                "\nResult (verbose=true):\n"
                "{\n"
                "  (asset_name):\n"
                "    {\n"
                "      amount: (number),\n"
                "      units: (number),\n"
                "      reissuable: (number),\n"
                "      has_ipfs: (number),\n"
                "      ipfs_hash: (hash) (only if has_ipfs = 1 and data is a ipfs hash)\n"
                "      ipfs_hash: (hash) (only if has_ipfs = 1 and data is a txid hash)\n"
                "    },\n"
                "  {...}, {...}\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleRpc("listassets", "")
                + HelpExampleCli("listassets", "ASSET")
                + HelpExampleCli("listassets", "\"ASSET*\" true 10 20")
        );

    ObserveSafeMode();

    if (!passetsdb)
        throw JSONRPCError(RPC_INTERNAL_ERROR, "asset db unavailable.");

    std::string filter = "*";
    if (request.params.size() > 0)
        filter = request.params[0].get_str();

    if (filter == "")
        filter = "*";

    bool verbose = false;
    if (request.params.size() > 1)
        verbose = request.params[1].get_bool();

    size_t count = INT_MAX;
    if (request.params.size() > 2) {
        if (request.params[2].get_int() < 1)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "count must be greater than 1.");
        count = request.params[2].get_int();
    }

    long start = 0;
    if (request.params.size() > 3) {
        start = request.params[3].get_int();
    }

    std::vector<CDatabasedAssetData> assets;
    if (!passetsdb->AssetDir(assets, filter, count, start))
        throw JSONRPCError(RPC_INTERNAL_ERROR, "couldn't retrieve asset directory.");

    UniValue result;
    result = verbose ? UniValue(UniValue::VOBJ) : UniValue(UniValue::VARR);

    for (auto data : assets) {
        CNewAsset asset = data.asset;
        if (verbose) {
            UniValue detail(UniValue::VOBJ);
            detail.push_back(Pair("name", asset.strName));
            detail.push_back(Pair("amount", UnitValueFromAmount(asset.nAmount, asset.strName)));
            detail.push_back(Pair("units", asset.units));
            detail.push_back(Pair("reissuable", asset.nReissuable));
            detail.push_back(Pair("has_ipfs", asset.nHasIPFS));
            detail.push_back(Pair("block_height", data.nHeight));
            detail.push_back(Pair("blockhash", data.blockHash.GetHex()));
            if (asset.nHasIPFS) {
                PushAssetHash(detail, "ipfs_hash", "txid_hash", asset.strIPFSHash);
            }
            result.push_back(Pair(asset.strName, detail));
        } else {
            result.push_back(asset.strName);
        }
    }

    return result;
}

UniValue getcacheinfo(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size())
        throw std::runtime_error(
                "getcacheinfo \n"
                + AssetActivationWarning() +

                "\nResult:\n"
                "[\n"
                "  uxto cache size:\n"
                "  asset total (exclude dirty):\n"
                "  asset address map:\n"
                "  asset address balance:\n"
                "  my unspent asset:\n"
                "  reissue data:\n"
                "  asset metadata map:\n"
                "  asset metadata list (est):\n"
                "  dirty cache (est):\n"


                "]\n"

                "\nExamples:\n"
                + HelpExampleRpc("getcacheinfo", "")
                + HelpExampleCli("getcacheinfo", "")
        );

    auto currentActiveAssetCache = GetCurrentAssetCache();
    if (!currentActiveAssetCache)
        throw JSONRPCError(RPC_VERIFY_ERROR, "asset cache is null");

    if (!pcoinsTip)
        throw JSONRPCError(RPC_VERIFY_ERROR, "coins tip cache is null");

    if (!passetsCache)
        throw JSONRPCError(RPC_VERIFY_ERROR, "asset metadata cache is nul");

    UniValue result(UniValue::VARR);

    UniValue info(UniValue::VOBJ);
    info.push_back(Pair("uxto cache size", (int)pcoinsTip->DynamicMemoryUsage()));
    info.push_back(Pair("asset total (exclude dirty)", (int)currentActiveAssetCache->DynamicMemoryUsage()));

    UniValue descendants(UniValue::VOBJ);

    descendants.push_back(Pair("asset address balance",   (int)memusage::DynamicUsage(currentActiveAssetCache->mapAssetsAddressAmount)));
    descendants.push_back(Pair("reissue data",   (int)memusage::DynamicUsage(currentActiveAssetCache->mapReissuedAssetData)));

    info.push_back(Pair("reissue tracking (memory only)", (int)memusage::DynamicUsage(mapReissuedAssets) + (int)memusage::DynamicUsage(mapReissuedTx)));
    info.push_back(Pair("asset data", descendants));
    info.push_back(Pair("asset metadata map",  (int)memusage::DynamicUsage(passetsCache->GetItemsMap())));
    info.push_back(Pair("asset metadata list (est)",  (int)passetsCache->GetItemsList().size() * (32 + 80))); // Max 32 bytes for asset name, 80 bytes max for asset data
    info.push_back(Pair("dirty cache (est)",  (int)currentActiveAssetCache->GetCacheSize()));
    info.push_back(Pair("dirty cache V2 (est)",  (int)currentActiveAssetCache->GetCacheSizeV2()));

    result.push_back(info);
    return result;
}

#ifdef ENABLE_WALLET
UniValue addtagtoaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
                "addtagtoaddress tag_name to_address (change_address) (asset_data)\n"
                + RestrictedActivationWarning() +
                "\nAssign a tag to a address\n"

                "\nArguments:\n"
                "1. \"tag_name\"            (string, required) the name of the tag you are assigning to the address, if it doens't have '#' at the front it will be added\n"
                "2. \"to_address\"          (string, required) the address that will be assigned the tag\n"
                "3. \"change_address\"      (string, optional) The change address for the qualifier token to be sent to\n"
                "4. \"asset_data\"          (string, optional) The asset data (ipfs or a hash) to be applied to the transfer of the qualifier token\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("addtagtoaddress", "\"#TAG\" \"to_address\"")
                + HelpExampleRpc("addtagtoaddress", "\"#TAG\" \"to_address\"")
                + HelpExampleCli("addtagtoaddress", "\"#TAG\" \"to_address\" \"change_address\"")
                + HelpExampleRpc("addtagtoaddress", "\"#TAG\" \"to_address\" \"change_address\"")
        );

    // 1 - on
    return UpdateAddressTag(request, 1);
}

UniValue removetagfromaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
                "removetagfromaddress tag_name to_address (change_address) (asset_data)\n"
                + RestrictedActivationWarning() +
                "\nRemove a tag from a address\n"

                "\nArguments:\n"
                "1. \"tag_name\"            (string, required) the name of the tag you are removing from the address\n"
                "2. \"to_address\"          (string, required) the address that the tag will be removed from\n"
                "3. \"change_address\"      (string, optional) The change address for the qualifier token to be sent to\n"
                "4. \"asset_data\"          (string, optional) The asset data (ipfs or a hash) to be applied to the transfer of the qualifier token\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("removetagfromaddress", "\"#TAG\" \"to_address\"")
                + HelpExampleRpc("removetagfromaddress", "\"#TAG\" \"to_address\"")
                + HelpExampleCli("removetagfromaddress", "\"#TAG\" \"to_address\" \"change_address\"")
                + HelpExampleRpc("removetagfromaddress", "\"#TAG\" \"to_address\" \"change_address\"")
        );

    // 0 = off
    return UpdateAddressTag(request, 0);
}

UniValue freezeaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
                "freezeaddress asset_name address (change_address) (asset_data)\n"
                + RestrictedActivationWarning() +
                "\nFreeze an address from transferring a restricted asset\n"

                "\nArguments:\n"
                "1. \"asset_name\"       (string, required) the name of the restricted asset you want to freeze\n"
                "2. \"address\"          (string, required) the address that will be frozen\n"
                "3. \"change_address\"   (string, optional) The change address for the owner token of the restricted asset\n"
                "4. \"asset_data\"       (string, optional) The asset data (ipfs or a hash) to be applied to the transfer of the owner token\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("freezeaddress", "\"$RESTRICTED_ASSET\" \"address\"")
                + HelpExampleRpc("freezeaddress", "\"$RESTRICTED_ASSET\" \"address\"")
                + HelpExampleCli("freezeaddress", "\"$RESTRICTED_ASSET\" \"address\" \"change_address\"")
                + HelpExampleRpc("freezeaddress", "\"$RESTRICTED_ASSET\" \"address\" \"change_address\"")
        );

    // 1 = Freeze
    return UpdateAddressRestriction(request, 1);
}

UniValue unfreezeaddress(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 2 || request.params.size() > 4)
        throw std::runtime_error(
                "unfreezeaddress asset_name address (change_address) (asset_data)\n"
                + RestrictedActivationWarning() +
                "\nUnfreeze an address from transferring a restricted asset\n"

                "\nArguments:\n"
                "1. \"asset_name\"       (string, required) the name of the restricted asset you want to unfreeze\n"
                "2. \"address\"          (string, required) the address that will be unfrozen\n"
                "3. \"change_address\"   (string, optional) The change address for the owner token of the restricted asset\n"
                "4. \"asset_data\"       (string, optional) The asset data (ipfs or a hash) to be applied to the transfer of the owner token\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("unfreezeaddress", "\"$RESTRICTED_ASSET\" \"address\"")
                + HelpExampleRpc("unfreezeaddress", "\"$RESTRICTED_ASSET\" \"address\"")
                + HelpExampleCli("unfreezeaddress", "\"$RESTRICTED_ASSET\" \"address\" \"change_address\"")
                + HelpExampleRpc("unfreezeaddress", "\"$RESTRICTED_ASSET\" \"address\" \"change_address\"")
        );

    // 0 = Unfreeze
    return UpdateAddressRestriction(request, 0);
}

UniValue freezerestrictedasset(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 1 || request.params.size() > 3)
        throw std::runtime_error(
                "freezerestrictedasset asset_name (change_address) (asset_data)\n"
                + RestrictedActivationWarning() +
                "\nFreeze all trading for a specific restricted asset\n"

                "\nArguments:\n"
                "1. \"asset_name\"       (string, required) the name of the restricted asset you want to unfreeze\n"
                "2. \"change_address\"   (string, optional) The change address for the owner token of the restricted asset\n"
                "3. \"asset_data\"       (string, optional) The asset data (ipfs or a hash) to be applied to the transfer of the owner token\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("freezerestrictedasset", "\"$RESTRICTED_ASSET\"")
                + HelpExampleRpc("freezerestrictedasset", "\"$RESTRICTED_ASSET\"")
                + HelpExampleCli("freezerestrictedasset", "\"$RESTRICTED_ASSET\" \"change_address\"")
                + HelpExampleRpc("freezerestrictedasset", "\"$RESTRICTED_ASSET\" \"change_address\"")
        );

    // 1 = Freeze all trading
    return UpdateGlobalRestrictedAsset(request, 1);
}

UniValue unfreezerestrictedasset(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 1 || request.params.size() > 3)
        throw std::runtime_error(
                "unfreezerestrictedasset asset_name (change_address) (asset_data)\n"
                + RestrictedActivationWarning() +
                "\nUnfreeze all trading for a specific restricted asset\n"

                "\nArguments:\n"
                "1. \"asset_name\"       (string, required) the name of the restricted asset you want to unfreeze\n"
                "2. \"change_address\"   (string, optional) The change address for the owner token of the restricted asset\n"
                "4. \"asset_data\"       (string, optional) The asset data (ipfs or a hash) to be applied to the transfer of the owner token\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("unfreezerestrictedasset", "\"$RESTRICTED_ASSET\"")
                + HelpExampleRpc("unfreezerestrictedasset", "\"$RESTRICTED_ASSET\"")
                + HelpExampleCli("unfreezerestrictedasset", "\"$RESTRICTED_ASSET\" \"change_address\"")
                + HelpExampleRpc("unfreezerestrictedasset", "\"$RESTRICTED_ASSET\" \"change_address\"")
        );

    // 0 = Unfreeze all trading
    return UpdateGlobalRestrictedAsset(request, 0);
}
#endif

UniValue listtagsforaddress(const JSONRPCRequest &request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() !=1)
        throw std::runtime_error(
                "listtagsforaddress address\n"
                + RestrictedActivationWarning() +
                "\nList all tags assigned to an address\n"

                "\nArguments:\n"
                "1. \"address\"          (string, required) the address to list tags for\n"

                "\nResult:\n"
                "["
                "\"tag_name\",        (string) The tag name\n"
                "...,\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listtagsforaddress", "\"address\"")
                + HelpExampleRpc("listtagsforaddress", "\"address\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    std::string address = request.params[0].get_str();

    // Check to make sure the given from address is valid
    CTxDestination dest = DecodeDestination(address);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Not valid RVN address: ") + address);

    std::vector<std::string> qualifiers;

    // This function forces a FlushStateToDisk so that a database scan and occur
    if (!prestricteddb->GetAddressQualifiers(address, qualifiers)) {
        throw JSONRPCError(RPC_DATABASE_ERROR, "Failed to search the database");
    }

    UniValue ret(UniValue::VARR);
    for (auto item : qualifiers) {
        ret.push_back(item);
    }

    return ret;
}

UniValue listaddressesfortag(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() !=1)
        throw std::runtime_error(
                "listaddressesfortag tag_name\n"
                + RestrictedActivationWarning() +
                "\nList all addresses that have been assigned a given tag\n"

                "\nArguments:\n"
                "1. \"tag_name\"          (string, required) the tag asset name to search for\n"

                "\nResult:\n"
                "["
                "\"address\",        (string) The address\n"
                "...,\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listaddressesfortag", "\"#TAG\"")
                + HelpExampleRpc("listaddressesfortag", "\"#TAG\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    std::string qualifier_name = request.params[0].get_str();

    if (!IsAssetNameAQualifier(qualifier_name))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "You must use qualifier asset names only, qualifier assets start with '#'");


    std::vector<std::string> addresses;

    // This function forces a FlushStateToDisk so that a database scan and occur
    if (!prestricteddb->GetQualifierAddresses(qualifier_name, addresses)) {
        throw JSONRPCError(RPC_DATABASE_ERROR, "Failed to search the database");
    }

    UniValue ret(UniValue::VARR);
    for (auto item : addresses) {
        ret.push_back(item);
    }

    return ret;
}

UniValue listaddressrestrictions(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() !=1)
        throw std::runtime_error(
                "listaddressrestrictions address\n"
                + RestrictedActivationWarning() +
                "\nList all assets that have frozen this address\n"

                "\nArguments:\n"
                "1. \"address\"          (string), required) the address to list restrictions for\n"

                "\nResult:\n"
                "["
                "\"asset_name\",        (string) The restriction name\n"
                "...,\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listaddressrestrictions", "\"address\"")
                + HelpExampleRpc("listaddressrestrictions", "\"address\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    std::string address = request.params[0].get_str();

    // Check to make sure the given from address is valid
    CTxDestination dest = DecodeDestination(address);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Not valid RVN address: ") + address);

    std::vector<std::string> restrictions;

    if (!prestricteddb->GetAddressRestrictions(address, restrictions)) {
        throw JSONRPCError(RPC_DATABASE_ERROR, "Failed to search the database");
    }

    UniValue ret(UniValue::VARR);
    for (auto item : restrictions) {
        ret.push_back(item);
    }

    return ret;
}

UniValue listglobalrestrictions(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() != 0)
        throw std::runtime_error(
                "listglobalrestrictions\n"
                + RestrictedActivationWarning() +
                "\nList all global restricted assets\n"


                "\nResult:\n"
                "["
                "\"asset_name\", (string) The asset name\n"
                "...,\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("listglobalrestrictions", "")
                + HelpExampleRpc("listglobalrestrictions", "")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    std::vector<std::string> restrictions;

    if (!prestricteddb->GetGlobalRestrictions(restrictions)) {
        throw JSONRPCError(RPC_DATABASE_ERROR, "Failed to search the database");
    }

    UniValue ret(UniValue::VARR);
    for (auto item : restrictions) {
        ret.push_back(item);
    }

    return ret;
}

UniValue getverifierstring(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() != 1)
        throw std::runtime_error(
                "getverifierstring restricted_name\n"
                + RestrictedActivationWarning() +
                "\nRetrieve the verifier string that belongs to the given restricted asset\n"

                "\nArguments:\n"
                "1. \"restricted_name\"          (string, required) the asset_name\n"

                "\nResult:\n"
                "\"verifier_string\", (string) The verifier for the asset\n"

                "\nExamples:\n"
                + HelpExampleCli("getverifierstring", "\"restricted_name\"")
                + HelpExampleRpc("getverifierstring", "\"restricted_name\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    if (!passets) {
        throw JSONRPCError(RPC_DATABASE_ERROR, "Assets cache not available");
    }

    std::string asset_name = request.params[0].get_str();

    CNullAssetTxVerifierString verifier;
    if (!passets->GetAssetVerifierStringIfExists(asset_name, verifier))
        throw JSONRPCError(RPC_INVALID_PARAMETER, _("Verifier not found for asset: ") + asset_name);

    return verifier.verifier_string;
}

UniValue checkaddresstag(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() != 2)
        throw std::runtime_error(
                "checkaddresstag address tag_name\n"
                + RestrictedActivationWarning() +
                "\nChecks to see if an address has the given tag\n"

                "\nArguments:\n"
                "1. \"address\"          (string, required) the RVN address to search\n"
                "1. \"tag_name\"         (string, required) the tag to search\n"

                "\nResult:\n"
                "\"true/false\", (boolean) If the address has the tag\n"

                "\nExamples:\n"
                + HelpExampleCli("checkaddresstag", "\"address\" \"tag_name\"")
                + HelpExampleRpc("checkaddresstag", "\"address\" \"tag_name\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    if (!passetsQualifierCache)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Qualifier cache not available");

    if (!passets)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Asset cache not available");


    std::string address = request.params[0].get_str();
    std::string qualifier_name = request.params[1].get_str();

    // Check to make sure the given from address is valid
    CTxDestination dest = DecodeDestination(address);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Not valid RVN address: ") + address);

    return passets->CheckForAddressQualifier(qualifier_name, address);
}

UniValue checkaddressrestriction(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() != 2)
        throw std::runtime_error(
                "checkaddressrestriction address restricted_name\n"
                + RestrictedActivationWarning() +
                "\nChecks to see if an address has been frozen by the given restricted asset\n"

                "\nArguments:\n"
                "1. \"address\"          (string, required) the RVN address to search\n"
                "1. \"restricted_name\"   (string, required) the restricted asset to search\n"

                "\nResult:\n"
                "\"true/false\", (boolean) If the address is frozen\n"

                "\nExamples:\n"
                + HelpExampleCli("checkaddressrestriction", "\"address\" \"restricted_name\"")
                + HelpExampleRpc("checkaddressrestriction", "\"address\" \"restricted_name\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    if (!passetsRestrictionCache)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restriction cache not available");

    if (!passets)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Asset cache not available");

    std::string address = request.params[0].get_str();
    std::string restricted_name = request.params[1].get_str();

    // Check to make sure the given from address is valid
    CTxDestination dest = DecodeDestination(address);
    if (!IsValidDestination(dest))
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Not valid RVN address: ") + address);

    return passets->CheckForAddressRestriction(restricted_name, address);
}

UniValue checkglobalrestriction(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() != 1)
        throw std::runtime_error(
                "checkglobalrestriction restricted_name\n"
                + RestrictedActivationWarning() +
                "\nChecks to see if a restricted asset is globally frozen\n"

                "\nArguments:\n"
                "1. \"restricted_name\"   (string, required) the restricted asset to search\n"

                "\nResult:\n"
                "\"true/false\", (boolean) If the restricted asset is frozen globally\n"

                "\nExamples:\n"
                + HelpExampleCli("checkglobalrestriction", "\"restricted_name\"")
                + HelpExampleRpc("checkglobalrestriction", "\"restricted_name\"")
        );

    if (!prestricteddb)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restricted asset database not available");

    if (!passetsGlobalRestrictionCache)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Restriction cache not available");

    if (!passets)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Asset cache not available");

    std::string restricted_name = request.params[0].get_str();

    return passets->CheckForGlobalRestriction(restricted_name, true);
}

#ifdef ENABLE_WALLET

UniValue issuequalifierasset(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 1 || request.params.size() > 6)
        throw std::runtime_error(
                "issuequalifierasset \"asset_name\" qty \"( to_address )\" \"( change_address )\" ( has_ipfs ) \"( ipfs_hash )\"\n"
                + RestrictedActivationWarning() +
                "\nIssue an qualifier or sub qualifier asset\n"
                "If the '#' character isn't added, it will be added automatically\n"
                "Amount is a number between 1 and 10\n"
                "Asset name must not conflict with any existing asset.\n"
                "Unit is always set to Zero (0) for qualifier assets\n"
                "Reissuable is always set to false for qualifier assets\n"

                "\nArguments:\n"
                "1. \"asset_name\"            (string, required) a unique name\n"
                "2. \"qty\"                   (numeric, optional, default=1) the number of units to be issued\n"
                "3. \"to_address\"            (string), optional, default=\"\"), address asset will be sent to, if it is empty, address will be generated for you\n"
                "4. \"change_address\"        (string), optional, default=\"\"), address the the rvn change will be sent to, if it is empty, change address will be generated for you\n"
                "5. \"has_ipfs\"              (boolean, optional, default=false), whether ipfs hash is going to be added to the asset\n"
                "6. \"ipfs_hash\"             (string, optional but required if has_ipfs = 1), an ipfs hash or a txid hash once RIP5 is activated\n"

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("issuequalifierasset", "\"#ASSET_NAME\" 1000")
                + HelpExampleCli("issuequalifierasset", "\"ASSET_NAME\" 1000 \"myaddress\"")
                + HelpExampleCli("issuequalifierasset", "\"#ASSET_NAME\" 1000 \"myaddress\" \"changeaddress\"")
                + HelpExampleCli("issuequalifierasset", "\"ASSET_NAME\" 1000 \"myaddress\" \"changeaddress\"")
                + HelpExampleCli("issuequalifierasset", "\"#ASSET_NAME\" 1000 \"myaddress\" \"changeaddress\" true QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E")
                + HelpExampleCli("issuequalifierasset", "\"ASSET_NAME/SUB_QUALIFIER\" 1000 \"myaddress\" \"changeaddress\"")
                + HelpExampleCli("issuequalifierasset", "\"#ASSET_NAME\"")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string assetName = request.params[0].get_str();

    if (!IsAssetNameAQualifier(assetName)) {
        std::string temp = QUALIFIER_CHAR + assetName;
        assetName = temp;
    }

    AssetType assetType;
    std::string assetError = "";
    if (!IsAssetNameValid(assetName, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + assetName + std::string("\nError: ") + assetError);
    }

    if (assetType != AssetType::QUALIFIER && assetType != AssetType::SUB_QUALIFIER) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType) +  " Please use a valid qualifier name" );
    }

    CAmount nAmount = COIN;
    if (request.params.size() > 1)
        nAmount = AmountFromValue(request.params[1]);

    if (nAmount < QUALIFIER_ASSET_MIN_AMOUNT || nAmount > QUALIFIER_ASSET_MAX_AMOUNT) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid parameters for issuing a qualifier asset. Amount must be between 1 and 10"));
    }

    std::string address = "";
    if (request.params.size() > 2)
        address = request.params[2].get_str();

    if (!address.empty()) {
        CTxDestination destination = DecodeDestination(address);
        if (!IsValidDestination(destination)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + address);
        }
    } else {
        // Create a new address
        std::string strAccount;

        if (!pwallet->IsLocked()) {
            pwallet->TopUpKeyPool();
        }

        // Generate a new key that is added to wallet
        CPubKey newKey;
        if (!pwallet->GetKeyFromPool(newKey)) {
            throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
        }
        CKeyID keyID = newKey.GetID();

        pwallet->SetAddressBook(keyID, strAccount, "receive");

        address = EncodeDestination(keyID);
    }

    std::string change_address = "";
    if (request.params.size() > 3) {
        change_address = request.params[3].get_str();
        if (!change_address.empty()) {
            CTxDestination destination = DecodeDestination(change_address);
            if (!IsValidDestination(destination)) {
                throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,
                                   std::string("Invalid Change Address: Invalid Raven address: ") + change_address);
            }
        }
    }

    int units = 0;
    bool reissuable = false;

    bool has_ipfs = false;
    if (request.params.size() > 4)
        has_ipfs = request.params[4].get_bool();

    // Check the ipfs
    std::string ipfs_hash = "";
    bool fMessageCheck = false;
    if (request.params.size() > 5 && has_ipfs) {
        fMessageCheck = true;
        ipfs_hash = request.params[5].get_str();
    }

    // Reissues don't have an expire time
    int64_t expireTime = 0;

    // Check the message data
    if (fMessageCheck)
        CheckIPFSTxidMessage(ipfs_hash, expireTime);

    CNewAsset asset(assetName, nAmount, units, reissuable ? 1 : 0, has_ipfs ? 1 : 0, DecodeAssetData(ipfs_hash));

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;

    CCoinControl crtl;
    crtl.destChange = DecodeDestination(change_address);

    // Create the Transaction
    if (!CreateAssetTransaction(pwallet, crtl, asset, address, error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue issuerestrictedasset(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 4 || request.params.size() > 11)
        throw std::runtime_error(
                "issuerestrictedasset \"asset_name\" qty \"verifier\" \"to_address\" \"( change_address )\" (units) ( reissuable ) ( has_ipfs ) \"( ipfs_hash )\" \"( permanent_ipfs_hash )\" ( options )\n"
                + RestrictedActivationWarning() +
                "\nIssue a restricted asset.\n"
                "Restricted asset names must not conflict with any existing restricted asset.\n"
                "Restricted assets have units set to 0.\n"
                "Reissuable is true/false for whether additional asset quantity can be created and if the verifier string can be changed\n"

                "\nArguments:\n"
                "1. \"asset_name\"            (string, required) a unique name, starts with '$', if '$' is not there it will be added automatically\n"
                "2. \"qty\"                   (numeric, required) the quantity of the asset to be issued\n"
                "3. \"verifier\"              (string, required) the verifier string that will be evaluated when restricted asset transfers are made\n"
                "4. \"to_address\"            (string, required) address asset will be sent to, this address must meet the verifier string requirements\n"
                "5. \"change_address\"        (string, optional, default=\"\") address that the rvn change will be sent to, if it is empty, change address will be generated for you\n"
                "6. \"units\"                 (integer, optional, default=0, min=0, max=8) the number of decimals precision for the asset (0 for whole units (\"1\"), 8 for max precision (\"1.00000000\")\n"
                "7. \"reissuable\"            (boolean, optional, default=true (false for unique assets)) whether future reissuance is allowed\n"
                "8. \"has_ipfs\"              (boolean, optional, default=false) whether an ipfs hash or txid hash is going to be added to the asset\n"
                "9. \"ipfs_hash\"             (string, optional but required if has_ipfs = 1) an ipfs hash or a txid hash once RIP5 is activated\n"
                "10. \"permanent_ipfs_hash\"  (string, optional, default=\"\") an ipfs hash or txid that can never be changed (assets_v2)\n"
                "11. options                 (object, optional)\n"
                + std::string(ASSET_V2_OPTIONS_HELP) +

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("issuerestrictedasset", "\"$ASSET_NAME\" 1000 \"#KYC & !#AML\" \"myaddress\"")
                + HelpExampleCli("issuerestrictedasset", "\"$ASSET_NAME\" 1000 \"#KYC & !#AML\" \"myaddress\"")
                + HelpExampleCli("issuerestrictedasset", "\"$ASSET_NAME\" 1000 \"#KYC & !#AML\" \"myaddress\" \"changeaddress\" 5")
                + HelpExampleCli("issuerestrictedasset", "\"$ASSET_NAME\" 1000 \"#KYC & !#AML\" \"myaddress\" \"changeaddress\" 8 true")
                + HelpExampleCli("issuerestrictedasset", "\"$ASSET_NAME\" 1000 \"#KYC & !#AML\" \"myaddress\" \"changeaddress\" 0 false true QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string assetName = request.params[0].get_str();
    AssetType assetType;
    std::string assetError = "";

    if (!IsAssetNameAnRestricted(assetName))
    {
        std::string temp = RESTRICTED_CHAR + assetName;
        assetName = temp;
    }

    if (!IsAssetNameValid(assetName, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + assetName + std::string("\nError: ") + assetError);
    }

    // Check for unsupported asset types, only restricted assets are allowed for this rpc call
    if (assetType != AssetType::RESTRICTED) {
            throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType));
    }

    // Get the remaining three required parameters
    CAmount nAmount = AmountFromValue(request.params[1]);
    std::string verifier_string = request.params[2].get_str();
    std::string to_address = request.params[3].get_str();

    // Validate the address
    CTxDestination destination = DecodeDestination(to_address);
    if (!IsValidDestination(destination)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + to_address);
    }


    std::string verifierStripped = GetStrippedVerifierString(verifier_string);

    // Validate the verifier string with the given to_address
    std::string strError = "";
    if (!ContextualCheckVerifierString(passets, verifierStripped, to_address, strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);

    // Get the change address if one was given
    std::string change_address = "";
    if (!request.params[4].isNull())
        change_address = request.params[4].get_str();
    if (!change_address.empty()) {
        CTxDestination destination = DecodeDestination(change_address);
        if (!IsValidDestination(destination)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,
                               std::string("Invalid Change Address: Invalid Raven address: ") + change_address);
        }
    }

    int units = MIN_UNIT;
    if (!request.params[5].isNull())
        units = request.params[5].get_int();

    if (units < MIN_UNIT || units > MAX_UNIT)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Units must be between 0 and 8");

    // Restristed assets are reissuable by default
    bool reissuable = true;
    if (!request.params[6].isNull())
        reissuable = request.params[6].get_bool();

    bool has_ipfs = false;
    if (!request.params[7].isNull())
        has_ipfs = request.params[7].get_bool();

    // Check the ipfs
    std::string ipfs_hash = "";
    bool fMessageCheck = false;
    if (!request.params[8].isNull() && has_ipfs) {
        fMessageCheck = true;
        ipfs_hash = request.params[8].get_str();
    }

    // Check the message data
    std::string ipfs_data;
    if (fMessageCheck)
        ipfs_data = ParseIssueHashParam(ipfs_hash);

    CNewAsset asset(assetName, nAmount, units, reissuable ? 1 : 0, has_ipfs ? 1 : 0, ipfs_data);
    ApplyIssueOptions(asset, AssetV2Options(request.params[10]), ParseAssetHashParam(request.params[9], "permanent_ipfs_hash"));

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;

    CCoinControl crtl;
    crtl.destChange = DecodeDestination(change_address);

    // Create the Transaction
    if (!CreateAssetTransaction(pwallet, crtl, asset, to_address, error, transaction, reservekey, nRequiredFee, &verifierStripped))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue reissuerestrictedasset(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() < 3 || request.params.size() > 11)
        throw std::runtime_error(
                "reissuerestrictedasset \"asset_name\" qty to_address ( change_verifier ) ( \"new_verifier\" ) \"( change_address )\" ( new_units ) ( reissuable ) \"( new_ipfs )\" \"( permanent_ipfs )\" ( options )\n"
                + RestrictedActivationWarning() +
                "\nReissue an already created restricted asset\n"
                "Reissuable is true/false for whether additional asset quantity can be created and if the verifier string can be changed\n"

                "\nArguments:\n"
                "1. \"asset_name\"            (string, required) a unique name, starts with '$'\n"
                "2. \"qty\"                   (numeric, required) the additional quantity of the asset to be issued\n"
                "3. \"to_address\"            (string, required) address asset will be sent to, this address must meet the verifier string requirements\n"
                "4. \"change_verifier\"       (boolean, optional, default=false) if the verifier string will get changed\n"
                "5. \"new_verifier\"          (string, optional, default=\"\") the new verifier string that will be evaluated when restricted asset transfers are made\n"
                "6. \"change_address\"        (string, optional, default=\"\") address that the rvn change will be sent to, if it is empty, change address will be generated for you\n"
                "7. \"new_units\"             (numeric, optional, default=-1) the new units that will be associated with the asset\n"
                "8. \"reissuable\"            (boolean, optional, default=true (false for unique assets)) whether future reissuance is allowed\n"
                "9. \"new_ipfs\"              (string, optional, default=\"\") whether to update the current ipfs hash or txid once RIP5 is active\n"
                "10. \"permanent_ipfs\"       (string, optional, default=\"\") set the permanent ipfs hash or txid, if there is none yet (assets_v2)\n"
                "11. options                 (object, optional)\n"
                + std::string(ASSET_V2_OPTIONS_HELP) +

                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"

                "\nExamples:\n"
                + HelpExampleCli("reissuerestrictedasset", "\"$ASSET_NAME\" 1000  \"myaddress\" true \"KYC & !AML\"")
                + HelpExampleCli("reissuerestrictedasset", "\"$ASSET_NAME\" 1000  \"myaddress\" true \"KYC & !AML\" ")
                + HelpExampleCli("reissuerestrictedasset", "\"$ASSET_NAME\" 1000  \"myaddress\" true \"KYC & !AML\" \"changeaddress\"")
                + HelpExampleCli("reissuerestrictedasset", "\"$ASSET_NAME\" 1000  \"myaddress\" true \"KYC & !AML\" \"changeaddress\" -1 true")
                + HelpExampleCli("reissuerestrictedasset", "\"$ASSET_NAME\" 1000  \"myaddress\" false \"\" \"changeaddress\" -1 false QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    // Check asset name and infer assetType
    std::string assetName = request.params[0].get_str();
    AssetType assetType;
    std::string assetError = "";

    if (!IsAssetNameAnRestricted(assetName))
    {
        std::string temp = RESTRICTED_CHAR + assetName;
        assetName = temp;
    }

    if (!IsAssetNameValid(assetName, assetType, assetError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Invalid asset name: ") + assetName + std::string("\nError: ") + assetError);
    }

    // Check for unsupported asset types, only restricted assets are allowed for this rpc call
    if (assetType != AssetType::RESTRICTED) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, std::string("Unsupported asset type: ") + AssetTypeToString(assetType));
    }

    CAmount nAmount = AmountFromValue(request.params[1]);
    std::string to_address = request.params[2].get_str();

    CTxDestination to_dest = DecodeDestination(to_address);
    if (!IsValidDestination(to_dest)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + to_address);
    }

    bool fChangeVerifier = false;
    if (!request.params[3].isNull())
        fChangeVerifier = request.params[3].get_bool();

    std::string verifier_string = "";
    if (!request.params[4].isNull())
        verifier_string = request.params[4].get_str();

    std::string change_address = "";
    if (!request.params[5].isNull()) {
        change_address = request.params[5].get_str();
        CTxDestination change_dest = DecodeDestination(change_address);
        if (!IsValidDestination(change_dest)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,
                               std::string("Invalid Change Address: Invalid Raven address: ") + change_address);
        }
    }

    int newUnits = -1;
    if (!request.params[6].isNull())
        newUnits = request.params[6].get_int();

    if (newUnits < -1 || newUnits > MAX_UNIT)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Units must be between -1 and 8, -1 means don't change the current units");

    bool reissuable = true;
    if (!request.params[7].isNull())
        reissuable = request.params[7].get_bool();

    std::string new_ipfs_data = "";
    bool fMessageCheck = false;

    if (!request.params[8].isNull() && !(request.params.size() > 9 && request.params[8].get_str().empty())) {
        fMessageCheck = true;
        new_ipfs_data = request.params[8].get_str();
    }

    // Check the message data
    std::string new_ipfs_hash;
    if (fMessageCheck)
        new_ipfs_hash = ParseIssueHashParam(new_ipfs_data);

    CReissueAsset reissueAsset(assetName, nAmount, newUnits, reissuable ? 1 : 0, new_ipfs_hash);

    if (MakeReissueV2(reissueAsset, AssetV2Options(request.params[10]), ParseAssetHashParam(request.params[9], "permanent_ipfs"))) {
        std::string verifier = GetStrippedVerifierString(verifier_string);
        UniValue result(UniValue::VARR);
        result.push_back(SendAssetUpdate(pwallet, reissueAsset, to_address, change_address, fChangeVerifier ? &verifier : nullptr));
        return result;
    }

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;

    CCoinControl crtl;
    crtl.destChange = DecodeDestination(change_address);

    std::string verifierStripped = GetStrippedVerifierString(verifier_string);

    // Create the Transaction
    if (!CreateReissueAssetTransaction(pwallet, crtl, reissueAsset, to_address, error, transaction, reservekey, nRequiredFee, fChangeVerifier ? &verifierStripped : nullptr))
        throw JSONRPCError(error.first, error.second);

    std::string strError = "";
    if (!ContextualCheckReissueAsset(passets, reissueAsset, strError, *transaction.tx.get(), AreAssetsV2Deployed()))
        throw JSONRPCError(RPC_INVALID_REQUEST, strError);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}

UniValue transferqualifier(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 3 || request.params.size() > 6)
        throw std::runtime_error(
                "transferqualifier \"qualifier_name\" qty \"to_address\" (\"change_address\") (\"message\") (expire_time) \n"
                + RestrictedActivationWarning() +
                "\nTransfer a qualifier asset owned by this wallet to the given address"

                "\nArguments:\n"
                "1. \"qualifier_name\"           (string, required) name of qualifier asset\n"
                "2. \"qty\"                      (numeric, required) number of assets you want to send to the address\n"
                "3. \"to_address\"               (string, required) address to send the asset to\n"
                "4. \"change_address\"           (string, optional, default = \"\") the transaction change will be sent to this address\n"
                "5. \"message\"                  (string, optional) Once RIP5 is voted in ipfs hash or txid hash to send along with the transfer\n"
                "6. \"expire_time\"              (numeric, optional) UTC timestamp of when the message expires\n"

                "\nResult:\n"
                "txid"
                "[ \n"
                "txid\n"
                "]\n"

                "\nExamples:\n"
                + HelpExampleCli("transferqualifier", "\"#QUALIFIER\" 20 \"to_address\" \"\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\" 15863654")
                + HelpExampleCli("transferqualifier", "\"#QUALIFIER\" 20 \"to_address\" \"change_address\" \"QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E\" 15863654")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp)) {
        return NullUniValue;
    }

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);

    EnsureWalletIsUnlocked(pwallet);

    std::string asset_name = request.params[0].get_str();

    if (!IsAssetNameAQualifier(asset_name))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Only use this rpc call to send Qualifier assets. Qualifier assets start with the character '#'");

    CAmount nAmount = AmountFromValue(request.params[1]);

    std::string to_address = request.params[2].get_str();
    CTxDestination to_dest = DecodeDestination(to_address);
    if (!IsValidDestination(to_dest)) {
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + to_address);
    }

    std::string change_address = "";
    if(request.params.size() > 3) {
        change_address = request.params[3].get_str();

        CTxDestination change_dest = DecodeDestination(change_address);
        if (!IsValidDestination(change_dest)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Raven address: ") + change_address);
        }
    }

    if (request.params.size() > 4) {
        if (!AreMessagesDeployed()) {
            throw JSONRPCError(RPC_INVALID_PARAMS, std::string("Unable to send messages until Messaging RIP5 is enabled"));
        }
    }

    bool fMessageCheck = false;
    std::string message = "";
    if (request.params.size() > 4) {
        fMessageCheck = true;
        message = request.params[4].get_str();
    }

    int64_t expireTime = 0;
    if (!message.empty()) {
        if (request.params.size() > 5) {
            expireTime = request.params[5].get_int64();
        }
    }

    if (fMessageCheck)
        CheckIPFSTxidMessage(message, expireTime);

    std::pair<int, std::string> error;
    std::vector< std::pair<CAssetTransfer, std::string> >vTransfers;

    CAssetTransfer transfer(asset_name, nAmount, DecodeAssetData(message), expireTime);

    vTransfers.emplace_back(std::make_pair(transfer, to_address));
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;

    CCoinControl ctrl;
    ctrl.destChange = DecodeDestination(change_address);

    // Create the Transaction
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    // Send the Transaction to the network
    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);

    // Display the transaction id
    UniValue result(UniValue::VARR);
    result.push_back(txid);
    return result;
}
#endif

UniValue isvalidverifierstring(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreRestrictedAssetsDeployed() || request.params.size() != 1)
        throw std::runtime_error(
                "isvalidverifierstring verifier_string\n"
                + RestrictedActivationWarning() +
                "\nChecks to see if the given verifier string is valid\n"

                "\nArguments:\n"
                "1. \"verifier_string\"   (string, required) the verifier string to check\n"

                "\nResult:\n"
                "\"xxxxxxx\", (string) If the verifier string is valid, and the reason\n"

                "\nExamples:\n"
                + HelpExampleCli("isvalidverifierstring", "\"verifier_string\"")
                + HelpExampleRpc("isvalidverifierstring", "\"verifier_string\"")
        );

    ObserveSafeMode();
    LOCK(cs_main);

    if (!passets)
        throw JSONRPCError(RPC_DATABASE_ERROR, "Asset cache not available");

    std::string verifier_string = request.params[0].get_str();

    std::string stripped_verifier_string = GetStrippedVerifierString(verifier_string);

    std::string strError;
    if (!ContextualCheckVerifierString(passets, stripped_verifier_string, "", strError)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);
    }

    return _("Valid Verifier");
}

UniValue getsnapshot(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 2)
        throw std::runtime_error(
                "getsnapshot \"asset_name\" block_height\n"
                + AssetActivationWarning() +
                "\nReturns details for the asset snapshot, at the specified height\n"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) the name of the asset\n"
                "2. block_height                 (int, required) the block height of the snapshot\n"

                "\nResult:\n"
                "{\n"
                "  name: (string),\n"
                "  height: (number),\n"
                "  owners: [\n"
                "    {\n"
                "      address: (string),\n"
                "      amount_owned: (number),\n"
                "    }\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleRpc("getsnapshot", "\"ASSET_NAME\" 28546")
        );


    std::string asset_name = request.params[0].get_str();
    int block_height = request.params[1].get_int();

    if (!pAssetSnapshotDb)
        throw JSONRPCError(RPC_DATABASE_ERROR, std::string("Asset Snapshot database is not setup. Please restart wallet to try again"));

    LOCK(cs_main);
    UniValue result (UniValue::VOBJ);

    CAssetSnapshotDBEntry snapshotDbEntry;

    if (pAssetSnapshotDb->RetrieveOwnershipSnapshot(asset_name, block_height, snapshotDbEntry)) {
        result.push_back(Pair("name", snapshotDbEntry.assetName));
        result.push_back(Pair("height", snapshotDbEntry.height));

        UniValue entries(UniValue::VARR);
        for (auto const & ownerAndAmt : snapshotDbEntry.ownersAndAmounts) {
            UniValue entry(UniValue::VOBJ);

            entry.push_back(Pair("address", ownerAndAmt.first));
            entry.push_back(Pair("amount_owned", UnitValueFromAmount(ownerAndAmt.second, snapshotDbEntry.assetName)));

            entries.push_back(entry);
        }

        result.push_back(Pair("owners", entries));

        return result;
    }

    return NullUniValue;
}

UniValue purgesnapshot(const JSONRPCRequest& request)
{
    if (request.fHelp || !AreAssetsDeployed() || request.params.size() < 2)
        throw std::runtime_error(
                "purgesnapshot \"asset_name\" block_height\n"
                + AssetActivationWarning() +
                "\nRemoves details for the asset snapshot, at the specified height\n"

                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) the name of the asset\n"
                "2. block_height                 (int, required) the block height of the snapshot\n"

                "\nResult:\n"
                "{\n"
                "  name: (string),\n"
                "  height: (number),\n"
                "}\n"

                "\nExamples:\n"
                + HelpExampleCli("purgesnapshot", "\"ASSET_NAME\" 28546")
                + HelpExampleRpc("purgesnapshot", "\"ASSET_NAME\" 28546")
        );


    std::string asset_name = request.params[0].get_str();
    int block_height = 0;
    if (request.params.size() > 1) {
        block_height = request.params[2].get_int();
    }

    if (!pAssetSnapshotDb)
        throw JSONRPCError(RPC_DATABASE_ERROR, std::string("Asset Snapshot database is not setup. Please restart wallet to try again"));

    LOCK(cs_main);
    UniValue result (UniValue::VOBJ);

    if (pAssetSnapshotDb->RemoveOwnershipSnapshot(asset_name, block_height)) {
        result.push_back(Pair("name", asset_name));
        if (block_height > 0) {
            result.push_back(Pair("height", block_height));
        }

        return result;
    }

    return NullUniValue;
}

/** Mineable assets (assets_v2, docs/proposals/mineable-assets.md) */

/** "&NAME" from "NAME" or "&NAME" (issue #1120's asset_name is the root asset's name) */
static std::string MineableNameFromParam(const std::string& name)
{
    return name.empty() || name[0] == '&' ? name : "&" + name;
}

/** The decoded hash of an ipfs_hash argument */
static std::string MineableHashFromParam(const std::string& hash)
{
    CheckIPFSTxidMessage(hash, 0);
    const std::string decoded = DecodeAssetData(hash);
    if (decoded.empty())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid IPFS/Txid hash");
    return decoded;
}

/** The leading arguments issuemineable and issuemineabletestrun share (issue #1120's order and defaults) */
static CMineableAsset MineableAssetFromParams(const UniValue& params)
{
    CMineableAsset asset;
    asset.strName = MineableNameFromParam(params[0].get_str());
    asset.nTotal = AmountFromValue(params[1]);
    asset.nPerBlock = AmountFromValue(params[2]);
    asset.nInterval = params.size() > 3 && !params[3].isNull() ? params[3].get_int() : MINEABLE_DEFAULT_INTERVAL;
    const int nUnits = params.size() > 4 && !params[4].isNull() ? params[4].get_int() : 0;
    if (nUnits < 0 || nUnits > MAX_UNIT)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "bad-mineable-units");
    asset.nUnits = nUnits;
    asset.nFundAmount = params.size() > 5 && !params[5].isNull() ? AmountFromValue(params[5]) : 0;
    return asset;
}

static const std::string MINEABLE_ARGUMENTS_HELP =
    "1. \"asset_name\"       (string, required) the root or sub-asset name, with or without the leading \"&\". You must hold its\n"
    "                       ownership token and, for a sub-asset, the root's as well\n"
    "2. qty                (numeric, required) total number of assets to be mined, min=1, max=21000000000\n"
    "3. per_block          (numeric, required) number of assets in one payout; qty must be divisible by it\n"
    "4. nth_block          (integer, optional, default=10, min=1, max=10080) number of blocks between payouts\n"
    "5. units              (integer, optional, default=0, min=0, max=8) number of decimals\n"
    "6. fund_amt           (numeric, optional, default=0) part of per_block sent to the address holding the ownership token;\n"
    "                       less than per_block\n";

UniValue issuemineabletestrun(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 6)
        throw std::runtime_error(
            "issuemineabletestrun \"asset_name\" qty per_block ( nth_block ) ( units ) ( fund_amt )\n"
            "\nCalculates the cost and the distribution time of a mineable asset. Creates nothing.\n"
            "\nArguments:\n" + MINEABLE_ARGUMENTS_HELP +
            "\nResult:\n"
            "{\n"
            "  \"asset_name\": \"&NAME\",\n"
            "  \"cost\": x,                (numeric) RVN burned: 1 per payout, at least 500\n"
            "  \"payouts\": n,\n"
            "  \"duration_blocks\": n,     (numeric) payouts * nth_block: the shortest time it can take\n"
            "  \"days\": x, \"months\": x, \"years\": x,  (numeric) at one block per minute\n"
            "  \"total_mined\": x,         (numeric) qty\n"
            "  \"total_funded\": x,        (numeric) the part of it that goes to the ownership token's address\n"
            "  \"total_to_miners\": x,     (numeric) the rest\n"
            "  \"summary\": \"text\"       (string) the same in words\n"
            "}\n"
            "\nExamples:\n"
            + HelpExampleCli("issuemineabletestrun", "\"MYCORPCOIN\" 21000000 6000 60")
            + HelpExampleCli("issuemineabletestrun", "\"MYCORPCOIN\" 21000000 1000 60 0 50"));

    const CMineableAsset asset = MineableAssetFromParams(request.params);
    std::string strError;
    if (!asset.IsValid(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);

    const int64_t nBlocks = asset.Payouts();
    const int64_t nDuration = nBlocks * asset.nInterval;
    // One block per minute; a month is a twelfth of a 365-day year
    const double dDays = nDuration / 1440.0;
    const CAmount nFunded = nBlocks * asset.nFundAmount;

    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("asset_name", asset.strName));
    result.push_back(Pair("cost", ValueFromAmount(asset.RegistrationCost())));
    result.push_back(Pair("payouts", nBlocks));
    result.push_back(Pair("duration_blocks", nDuration));
    result.push_back(Pair("days", dDays));
    result.push_back(Pair("months", dDays * 12 / 365));
    result.push_back(Pair("years", dDays / 365));
    result.push_back(Pair("total_mined", ValueFromAmount(asset.nTotal, asset.nUnits)));
    result.push_back(Pair("total_funded", ValueFromAmount(nFunded, asset.nUnits)));
    result.push_back(Pair("total_to_miners", ValueFromAmount(asset.nTotal - nFunded, asset.nUnits)));
    result.push_back(Pair("summary", strprintf("Cost: %s RVN\nIssued over %.2f days, %.2f months, or %.2f years\nTotal Mined: %s\nTotal Funded: %s",
                                               ValueFromAmountString(asset.RegistrationCost(), 8), dDays, dDays * 12 / 365, dDays / 365,
                                               ValueFromAmountString(asset.nTotal, asset.nUnits), ValueFromAmountString(nFunded, asset.nUnits))));
    return result;
}

#ifdef ENABLE_WALLET
UniValue issuemineable(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 9)
        throw std::runtime_error(
            "issuemineable \"asset_name\" qty per_block ( nth_block ) ( units ) ( fund_amt ) \"( change_address )\" ( has_ipfs ) \"( ipfs_hash )\"\n"
            "\nIssues a mineable asset: qty units, per_block of them every nth_block blocks, claimed in coinbases.\n"
            "Burns 1 RVN per payout, at least 500 RVN (see issuemineabletestrun). Payouts that miners do not claim stay\n"
            "claimable. The asset can't be reissued.\n"
            "The fund share goes to wherever the ownership token is when a claim is mined.\n"
            "\nArguments:\n" + MINEABLE_ARGUMENTS_HELP +
            "7. \"change_address\"   (string, optional, default=\"\") address the RVN change is sent to; a new one if empty\n"
            "8. has_ipfs           (boolean, optional, default=false) whether an ipfs hash is added to the asset\n"
            "9. \"ipfs_hash\"        (string, optional but required if has_ipfs is true) an ipfs hash or a txid hash\n"
            "\nResult:\n"
            "\"txid\"               (string) The transaction id\n"
            "\nExamples:\n"
            + HelpExampleCli("issuemineable", "\"MYCORPCOIN\" 21000000 6000 60")
            + HelpExampleCli("issuemineable", "\"MYCORPCOIN/GAME\" 21000000 6000 60 0 100 \"\" true QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"));

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);

    if (!IsAssetsV2ActiveAfter(chainActive.Tip()))
        throw JSONRPCError(RPC_INVALID_REQUEST, "Mineable assets are not active yet (assets_v2)");

    CMineableAsset asset = MineableAssetFromParams(request.params);

    CCoinControl coinControl;
    if (request.params.size() > 6 && !request.params[6].isNull() && !request.params[6].get_str().empty()) {
        coinControl.destChange = DecodeDestination(request.params[6].get_str());
        if (!IsValidDestination(coinControl.destChange))
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid Change Address: Invalid Raven address: " + request.params[6].get_str());
    }

    const bool fHasIpfs = request.params.size() > 7 && !request.params[7].isNull() && request.params[7].get_bool();
    const bool fHash = request.params.size() > 8 && !request.params[8].isNull() && !request.params[8].get_str().empty();
    if (fHasIpfs != fHash)
        throw JSONRPCError(RPC_INVALID_PARAMETER, fHasIpfs ? "ipfs_hash is required when has_ipfs is true" : "ipfs_hash is given but has_ipfs is false");
    if (fHasIpfs)
        asset.strHash = MineableHashFromParam(request.params[8].get_str());

    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    std::pair<int, std::string> error;
    if (!CreateMineableTransaction(pwallet, coinControl, asset, error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);

    std::string txid;
    if (!SendAssetTransaction(pwallet, transaction, reservekey, error, txid))
        throw JSONRPCError(error.first, error.second);
    return txid;
}
#endif

UniValue mineableregistrationscript(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 4 || request.params.size() > 7)
        throw std::runtime_error(
            "mineableregistrationscript \"asset_name\" total per_block interval ( units fund_amount \"ipfs_hash\" )\n"
            "\nReturns the OP_RETURN script of a mineable asset registration, what it costs and how many payouts\n"
            "it has. A registration transaction must also spend the owner tokens listed and send them on, and\n"
            "burn the cost to the burn address. The fund share of each payout goes to wherever the owner token\n"
            "named like the asset is when the payout is claimed. issuemineable does all of this.\n"
            "\nArguments:\n"
            "1. \"asset_name\"   (string, required) \"&\" + an existing root or sub-asset name\n"
            "2. total          (numeric, required) total that will ever be mined\n"
            "3. per_block      (numeric, required) amount of one payout; total must be a multiple\n"
            "4. interval       (numeric, required) a payout matures every interval blocks, 1-10080\n"
            "5. units          (numeric, optional, default=0) decimals, 0-8\n"
            "6. fund_amount    (numeric, optional, default=0) part of per_block that goes to the fund address\n"
            "7. \"ipfs_hash\"    (string, optional) an ipfs hash or a txid hash\n"
            "\nResult:\n"
            "{\n"
            "  \"script\": \"hex\",          (string) the OP_RETURN script\n"
            "  \"data\": \"hex\",            (string) the pushed payload, for createrawtransaction's \"data\" key\n"
            "  \"cost\": x.xxx,            (numeric) RVN to burn\n"
            "  \"burn_address\": \"addr\",   (string)\n"
            "  \"payouts\": n,     (numeric)\n"
            "  \"owner_tokens\": [\"NAME!\"]  (array) the owner tokens to spend and send on; the first receives the fund share\n"
            "}\n"
            + HelpExampleCli("mineableregistrationscript", "\"&MYCOIN\" 21000000 100 10 0 10"));

    CMineableAsset asset;
    asset.strName = request.params[0].get_str();
    const int nUnits = request.params.size() > 4 ? request.params[4].get_int() : 0;
    if (nUnits < 0 || nUnits > MAX_UNIT)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "bad-mineable-units");
    asset.nUnits = nUnits;
    asset.nTotal = AmountFromValue(request.params[1]);
    asset.nPerBlock = AmountFromValue(request.params[2]);
    asset.nInterval = request.params[3].get_int();
    asset.nFundAmount = request.params.size() > 5 ? AmountFromValue(request.params[5]) : 0;
    if (request.params.size() > 6 && !request.params[6].get_str().empty())
        asset.strHash = MineableHashFromParam(request.params[6].get_str());
    std::string strError;
    if (!asset.IsValid(strError))
        throw JSONRPCError(RPC_INVALID_PARAMETER, strError);

    CScript script = asset.RegistrationScript();
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype opcode;
    std::vector<unsigned char> data;
    script.GetOp(pc, opcode, data);

    UniValue result(UniValue::VOBJ);
    result.push_back(Pair("script", HexStr(script.begin(), script.end())));
    result.push_back(Pair("data", HexStr(data.begin(), data.end())));
    result.push_back(Pair("cost", ValueFromAmount(asset.RegistrationCost())));
    result.push_back(Pair("burn_address", GetParams().IssueMineableAssetBurnAddress()));
    result.push_back(Pair("payouts", asset.Payouts()));
    UniValue tokens(UniValue::VARR);
    for (const std::string& strToken : MineableRequiredTokens(asset.strName))
        tokens.push_back(strToken);
    result.push_back(Pair("owner_tokens", tokens));
    return result;
}

UniValue getmineableinfo(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 1)
        throw std::runtime_error(
            "getmineableinfo \"asset_name\"\n"
            "\nReturns the schedule and the supply of a mineable asset.\n"
            "\nArguments:\n"
            "1. \"asset_name\"   (string, required) the mineable asset (\"&\" + root or sub-asset name)\n"
            "\nResult:\n"
            "{\n"
            "  \"name\": \"&NAME\",\n"
            "  \"total\": x,                 (numeric) most that will ever exist\n"
            "  \"per_block\": x,             (numeric) one payout\n"
            "  \"interval\": n,              (numeric) a payout matures every n blocks\n"
            "  \"units\": n,\n"
            "  \"fund_amount\": x,           (numeric) part of per_block paid to the owner token's address\n"
            "  \"has_ipfs\": true|false,\n"
            "  \"ipfs_hash\": \"hash\",       (string) only if has_ipfs\n"
            "  \"fund_token\": \"NAME!\",     (string) the owner token whose address receives the fund share\n"
            "  \"fund_address\": \"addr\",    (string) where the owner token is now (receives the next fund share)\n"
            "  \"owner_outpoint\": \"txid:n\", (string) the output holding the owner token\n"
            "  \"start_height\": n,          (numeric) the registration block\n"
            "  \"last_height\": n,           (numeric) when the last payout matures\n"
            "  \"payouts\": n,\n"
            "  \"registration_cost\": x,     (numeric) RVN burned at registration\n"
            "  \"payouts_matured\": n,       (numeric) payouts scheduled up to the tip\n"
            "  \"payouts_claimed\": n,       (numeric) payouts claimed so far\n"
            "  \"minted\": x,                (numeric) supply: units created by claims\n"
            "  \"remaining\": x,             (numeric) units not created yet, matured or not\n"
            "  \"backlog\": n,               (numeric) payouts the next block could draw on: matured and not claimed. Never expires\n"
            "  \"backlog_amount\": x,        (numeric) the same in units\n"
            "  \"claimable\": n,             (numeric) payouts a claim in the next block pays: the backlog, at most 10\n"
            "  \"claimable_amount\": x,      (numeric) the same in units\n"
            "  \"complete\": true|false,     (boolean) every payout claimed\n"
            "  \"next_payout_height\": n     (numeric) when the next payout matures, -1 if none\n"
            "}\n"
            + HelpExampleCli("getmineableinfo", "\"&MYCOIN\""));

    LOCK(cs_main);
    CMineableSchedule schedule;
    if (!mineableRegistry.Get(request.params[0].get_str(), schedule))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "No mineable asset with that name");
    return MineableScheduleToJSON(schedule, chainActive.Height());
}

UniValue listmineableassets(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 0)
        throw std::runtime_error(
            "listmineableassets\n"
            "\nLists every registered mineable asset (see getmineableinfo).\n");

    LOCK(cs_main);
    UniValue result(UniValue::VARR);
    for (const auto& item : mineableRegistry.mapSchedules)
        result.push_back(MineableScheduleToJSON(item.second, chainActive.Height()));
    return result;
}

UniValue getcalculatedtoll(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 1 || request.params.size() > 5)
        throw std::runtime_error(
                "getcalculatedtoll \"asset_name\" ( amount ) ( change_amount ) ( overwrite_toll_fee ) ( paid )\n"
                "\nThe toll for sending an amount of an asset to one new holder (tolls). The same rule as consensus: the toll\n"
                "per output is toll_fee per unit, at least 0.00005 and at most 1000000000 RVN.\n"
                "\nArguments:\n"
                "1. \"asset_name\"          (string, required) the asset; \"\" with overwrite_toll_fee to compute without one\n"
                "2. amount                  (numeric, optional, default=1) the amount of the asset being sent\n"
                "3. change_amount           (numeric, optional, default=0) of that, what goes back to the script it came from\n"
                "4. overwrite_toll_fee      (numeric, optional) use this toll per unit instead of the asset's\n"
                "5. paid                    (numeric, optional, default=0) assets_v3 percentage tolls: the coin the seller's\n"
                "                           source scripts receive (net of their coin inputs); the toll is then\n"
                "                           max(the fixed toll, floor(paid x toll_bps / 10000))\n"
                "\nResult:\n"
                "{\n"
                "  \"asset_name\": \"s\",          (string) the asset\n"
                "  \"toll_fee\": n,              (numeric) the toll per unit used\n"
                "  \"toll_address\": \"s\",        (string) who gets the toll (\"\" if no asset)\n"
                "  \"amount_sending\": n,        (numeric) amount - change_amount: what pays the toll\n"
                "  \"toll_mode\": \"s\",           (string) \"fixed\" or \"percentage\"\n"
                "  \"toll_bps\": n,              (numeric) the percentage in basis points (0: fixed)\n"
                "  \"est_calculated_toll\": n    (numeric) the toll\n"
                "}\n"
                "\nExamples:\n"
                + HelpExampleCli("getcalculatedtoll", "\"ASSET_NAME\" 100 10")
                + HelpExampleRpc("getcalculatedtoll", "\"ASSET_NAME\", 100, 10, 0.05")
        );

    LOCK(cs_main);
    const std::string asset_name = request.params[0].get_str();
    const CAmount amount = request.params[1].isNull() ? COIN : AmountFromValue(request.params[1]);
    const CAmount change_amount = request.params[2].isNull() ? 0 : AmountFromValue(request.params[2]);
    if (change_amount > amount)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "change_amount can't be bigger than amount");
    if (amount - change_amount <= 0)
        throw JSONRPCError(RPC_INVALID_PARAMETER, "amount - change_amount must be above zero");

    CAmount toll_fee = 0;
    uint16_t toll_bps = 0;
    std::string toll_address;
    if (!asset_name.empty()) {
        const CNewAsset record = GetAssetRecord(asset_name);
        toll_fee = record.HasActiveToll() ? record.nTollAmount : 0;
        toll_bps = record.HasActiveToll() ? record.nTollBps : 0;
        toll_address = record.HasTollData() ? TollHolderToString(record.strTollHolder) : "";
    } else if (request.params[3].isNull()) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, "give asset_name or overwrite_toll_fee");
    }
    if (!request.params[3].isNull())
        toll_fee = AmountFromValue(request.params[3]);

    UniValue result(UniValue::VOBJ);
    result.pushKV("asset_name", asset_name);
    result.pushKV("toll_fee", ValueFromAmount(toll_fee));
    result.pushKV("toll_address", toll_address);
    result.pushKV("amount_sending", ValueFromAmount(amount - change_amount));
    const CAmount paid = request.params.size() > 4 && !request.params[4].isNull() ? AmountFromValue(request.params[4]) : 0;
    const CAmount fixed = toll_fee > 0 ? CalculateToll(amount - change_amount, toll_fee) : 0;
    result.pushKV("toll_mode", toll_bps ? "percentage" : "fixed");
    result.pushKV("toll_bps", (int)toll_bps);
    result.pushKV("est_calculated_toll", ValueFromAmount(toll_bps && fixed > 0 ? std::max(fixed, PercentToll(paid, toll_bps)) : fixed));
    return result;
}

#ifdef ENABLE_WALLET
UniValue TollsOfWalletTx(CWallet* const pwallet, const CTransaction& tx)
{
    std::vector<CTollLine> vLines;
    std::map<std::string, CAmount> mapPaid;
    pwallet->GetTransactionTolls(tx, vLines, mapPaid);
    UniValue tolls(UniValue::VARR);
    for (const CTollLine& line : vLines) {
        UniValue entry(UniValue::VOBJ);
        entry.pushKV("asset_name", line.name);
        entry.pushKV("vout", (int)line.nOutput);
        entry.pushKV("tollable", UnitValueFromAmount(line.nTollable, line.name));
        entry.pushKV("toll", ValueFromAmount(line.nToll));
        entry.pushKV("toll_address", TollHolderToString(line.holder));
        entry.pushKV("paid", ValueFromAmount(mapPaid[line.holder]));
        tolls.push_back(entry);
    }
    return tolls;
}

UniValue estimatetransfertoll(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 5)
        throw std::runtime_error(
                "estimatetransfertoll \"asset_name\" qty \"to_address\" ( \"change_address\" ) ( \"asset_change_address\" )\n"
                "\nWhat `transfer` with these arguments would pay in tolls and fee, without sending anything (tolls).\n"
                "The wallet sends asset change of an asset with a toll back to the addresses it came from, which pays no toll.\n"
                "\nArguments:\n"
                "1. \"asset_name\"            (string, required) name of the asset\n"
                "2. qty                       (numeric, required) amount to send\n"
                "3. \"to_address\"            (string, required) the receiver\n"
                "4. \"change_address\"        (string, optional) RVN change\n"
                "5. \"asset_change_address\"  (string, optional) asset change of assets without a toll\n"
                "\nResult:\n"
                "{\n"
                "  \"tolls\": [ { \"asset_name\", \"vout\", \"tollable\", \"toll\", \"toll_address\", \"paid\" } ],\n"
                "  \"total_toll\": n,   (numeric) coin the transaction pays in tolls\n"
                "  \"fee\": n           (numeric) the fee\n"
                "}\n"
                "\nExamples:\n"
                + HelpExampleCli("estimatetransfertoll", "\"ASSET_NAME\" 20 \"address\"")
                + HelpExampleRpc("estimatetransfertoll", "\"ASSET_NAME\", 20, \"address\"")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureWalletIsUnlocked(pwallet);

    const std::string asset_name = request.params[0].get_str();
    const CAmount nAmount = AmountFromValue(request.params[1]);
    const std::string to_address = request.params[2].get_str();
    if (!IsValidDestinationString(to_address))
        throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, std::string("Invalid Ravencoin address: ") + to_address);
    CCoinControl ctrl;
    if (!request.params[3].isNull() && !request.params[3].get_str().empty()) {
        ctrl.destChange = DecodeDestination(request.params[3].get_str());
        if (!IsValidDestination(ctrl.destChange))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid change_address");
    }
    if (!request.params[4].isNull() && !request.params[4].get_str().empty()) {
        ctrl.assetDestChange = DecodeDestination(request.params[4].get_str());
        if (!IsValidDestination(ctrl.assetDestChange))
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid asset_change_address");
    }

    std::pair<int, std::string> error;
    std::vector<std::pair<CAssetTransfer, std::string>> vTransfers;
    vTransfers.emplace_back(CAssetTransfer(asset_name, nAmount), to_address);
    CReserveKey reservekey(pwallet);
    CWalletTx transaction;
    CAmount nRequiredFee;
    if (!CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", error, transaction, reservekey, nRequiredFee))
        throw JSONRPCError(error.first, error.second);
    reservekey.ReturnKey();

    UniValue result(UniValue::VOBJ);
    const UniValue tolls = TollsOfWalletTx(pwallet, *transaction.tx);
    CAmount nTotal = 0;
    std::set<std::string> setHolders;
    for (const UniValue& entry : tolls.getValues())
        if (setHolders.insert(entry["toll_address"].get_str()).second)
            nTotal += AmountFromValue(entry["paid"]);
    result.pushKV("tolls", tolls);
    result.pushKV("total_toll", ValueFromAmount(nTotal));
    result.pushKV("fee", ValueFromAmount(nRequiredFee));
    return result;
}

UniValue updatetoll(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 2 || request.params.size() > 3)
        throw std::runtime_error(
                "updatetoll \"asset_name\" options ( \"change_address\" )\n"
                "\nChange the toll of an asset, if you own the owner token (tolls). Burns "
                + FormatMoney(GetParams().UpdateMetadataBurnAmount()) + " RVN (a metadata update).\n"
                "The toll amount can only go down, and only while toll_amount_mutable; toll_address can change while\n"
                "toll_address_mutable. Both flags can be cleared, never set. A toll of 0 is no toll, for good.\n"
                "A unique asset (ROOT#TAG) is updated with the owner token of the root.\n"
                "\nArguments:\n"
                "1. \"asset_name\"               (string, required) name of the asset\n"
                "2. options                      (object, required) the new terms; what isn't given stays as it is\n"
                "     {\n"
                "       \"toll_amount\": n          (numeric) the new toll per unit, not above the present one\n"
                "       \"toll_address\": \"s\"       (string) the new toll address\n"
                "       \"toll_amount_mutable\": b  (boolean) false: the amount can't change any more\n"
                "       \"toll_address_mutable\": b (boolean) false: the address can't change any more\n"
                "       \"toll_bps\": n             (numeric) assets_v3: the new percentage, not above the present one (0: none)\n"
                "       \"toll_bps_mutable\": b     (boolean) false: the percentage can't change any more\n"
                "     }\n"
                "3. \"change_address\"           (string, optional, default=\"\") address that the change and the owner token will be sent to\n"
                "\nResult:\n"
                "\"txid\"                     (string) The transaction id\n"
                "\nExamples:\n"
                + HelpExampleCli("updatetoll", "\"ASSET_NAME\" '{\"toll_amount\": 0.01}'")
                + HelpExampleRpc("updatetoll", "\"ASSET_NAME\", {\"toll_address\": \"address\", \"toll_address_mutable\": false}")
        );

    CWallet * const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, request.fHelp))
        return NullUniValue;

    ObserveSafeMode();
    LOCK2(cs_main, pwallet->cs_wallet);
    EnsureAssetsV2Active();
    EnsureTollsActive();

    const CNewAsset record = GetAssetRecord(request.params[0].get_str());
    const AssetV2Options options(request.params[1]);
    if (!options.HasToll() || options.fHasMetadataMutable || options.fHasRemintable || (options.nVersion != 0 && options.nVersion != 3))
        throw JSONRPCError(RPC_INVALID_PARAMETER, "options takes toll_amount, toll_address, toll_amount_mutable, toll_address_mutable, toll_bps and toll_bps_mutable");
    if (!record.HasActiveToll())
        throw JSONRPCError(RPC_INVALID_PARAMETER, "bad-asset-toll-none: this asset has no toll, and none can be added");

    EnsureWalletIsUnlocked(pwallet);
    const std::string change_address = ParseUpdateAddress(pwallet, request.params[2], "change_address");

    CReissueAsset update = MakeAssetUpdate(record, AssetUpdateOperation::METADATA, record.IsReissuable(), options);
    return SendAssetUpdate(pwallet, update, change_address, change_address);
}
#endif

static const CRPCCommand commands[] =
{ //  category    name                          actor (function)             argNames
  //  ----------- ------------------------      -----------------------      ----------
#ifdef ENABLE_WALLET
    { "assets",   "issue",                      &issue,                      {"asset_name","qty","to_address","change_address","units","reissuable","has_ipfs","ipfs_hash","permanent_ipfs_hash","options"} },
    { "assets",   "issueunique",                &issueunique,                {"root_name", "asset_tags", "ipfs_hashes", "to_address", "change_address", "permanent_ipfs_hashes", "options"}},
    { "assets",   "listmyassets",               &listmyassets,               {"asset", "verbose", "count", "start", "confs"}},
#endif
    { "assets",   "listassetbalancesbyaddress", &listassetbalancesbyaddress, {"address", "onlytotal", "count", "start"} },
    { "assets",   "getassetdata",               &getassetdata,               {"asset_name"}},
    { "assets",   "listaddressesbyasset",       &listaddressesbyasset,       {"asset_name", "onlytotal", "count", "start"}},
#ifdef ENABLE_WALLET
    { "assets",   "transferfromaddress",        &transferfromaddress,        {"asset_name", "from_address", "qty", "to_address", "message", "expire_time", "rvn_change_address", "asset_change_address"}},
    { "assets",   "transferfromaddresses",      &transferfromaddresses,      {"asset_name", "from_addresses", "qty", "to_address", "message", "expire_time", "rvn_change_address", "asset_change_address"}},
    { "assets",   "transfer",                   &transfer,                   {"asset_name", "qty", "to_address", "message", "expire_time", "change_address", "asset_change_address", "expected_address", "replaceable", "not_before"}},
    { "assets",   "transfermany",               &transfermany,               {"asset_name", "amounts", "message", "expire_time", "change_address", "asset_change_address"}},
    { "assets",   "consume",                    &consume,                    {"asset_name", "qty", "memo", "change_address", "asset_change_address", "reason"}},
    { "assets",   "renewunique",                &renewunique,                {"asset_name", "blocks", "to_address"}},
    { "assets",   "listlockedassets",           &listlockedassets,           {}},
    { "assets",   "reissue",                    &reissue,                    {"asset_name", "qty", "to_address", "change_address", "reissuable", "new_units", "new_ipfs", "permanent_ipfs", "options"}},
    { "assets",   "updatemetadata",             &updatemetadata,             {"asset_name", "change_address", "new_ipfs", "permanent_ipfs", "options"}},
    { "assets",   "remint",                     &remint,                     {"asset_name", "qty", "to_address", "change_address", "remintable"}},
    { "assets",   "updatetoll",                 &updatetoll,                 {"asset_name", "options", "change_address"}},
    { "assets",   "estimatetransfertoll",       &estimatetransfertoll,       {"asset_name", "qty", "to_address", "change_address", "asset_change_address"}},
#endif
    { "assets",   "getcalculatedtoll",          &getcalculatedtoll,          {"asset_name", "amount", "change_amount", "overwrite_toll_fee", "paid"}},
    { "assets",   "listassets",                 &listassets,                 {"asset", "verbose", "count", "start"}},
    { "assets",   "getcacheinfo",               &getcacheinfo,               {}},
    { "assets",   "getburnaddresses",           &getburnaddresses,           {}},
    { "assets",   "listassetconsumptions",      &listassetconsumptions,      {"asset_name", "count", "start"}},

#ifdef ENABLE_WALLET
    { "restricted assets",   "transferqualifier",          &transferqualifier,          {"qualifier_name", "qty", "to_address", "change_address", "message", "expire_time"}},
    { "restricted assets",   "issuerestrictedasset",       &issuerestrictedasset,       {"asset_name","qty","verifier","to_address","change_address","units","reissuable","has_ipfs","ipfs_hash","permanent_ipfs_hash","options"} },
    { "restricted assets",   "issuequalifierasset",        &issuequalifierasset,        {"asset_name","qty","to_address","change_address","has_ipfs","ipfs_hash"} },
    { "restricted assets",   "reissuerestrictedasset",     &reissuerestrictedasset,     {"asset_name", "qty", "to_address", "change_verifier", "new_verifier", "change_address", "new_units", "reissuable", "new_ipfs", "permanent_ipfs", "options"}},
    { "restricted assets",   "addtagtoaddress",            &addtagtoaddress,            {"tag_name", "to_address", "change_address", "asset_data"}},
    { "restricted assets",   "removetagfromaddress",       &removetagfromaddress,       {"tag_name", "to_address", "change_address", "asset_data"}},
    { "restricted assets",   "freezeaddress",              &freezeaddress,              {"asset_name", "address", "change_address", "asset_data"}},
    { "restricted assets",   "unfreezeaddress",            &unfreezeaddress,            {"asset_name", "address", "change_address", "asset_data"}},
    { "restricted assets",   "freezerestrictedasset",      &freezerestrictedasset,      {"asset_name", "change_address", "asset_data"}},
    { "restricted assets",   "unfreezerestrictedasset",    &unfreezerestrictedasset,    {"asset_name", "change_address", "asset_data"}},
#endif
    { "restricted assets",   "listaddressesfortag",        &listaddressesfortag,        {"tag_name"}},
    { "restricted assets",   "listtagsforaddress",         &listtagsforaddress,         {"address"}},
    { "restricted assets",   "listaddressrestrictions",    &listaddressrestrictions,    {"address"}},
    { "restricted assets",   "listglobalrestrictions",     &listglobalrestrictions,     {}},
    { "restricted assets",   "getverifierstring",          &getverifierstring,          {"restricted_name"}},
    { "restricted assets",   "checkaddresstag",            &checkaddresstag,            {"address", "tag_name"}},
    { "restricted assets",   "checkaddressrestriction",    &checkaddressrestriction,    {"address", "restricted_name"}},
    { "restricted assets",   "checkglobalrestriction",     &checkglobalrestriction,     {"restricted_name"}},
    { "restricted assets",   "isvalidverifierstring",      &isvalidverifierstring,      {"verifier_string"}},

    { "assets",   "getsnapshot",                &getsnapshot,                {"asset_name", "block_height"}},
    { "assets",   "purgesnapshot",              &purgesnapshot,              {"asset_name", "block_height"}},
    { "assets",   "mineableregistrationscript", &mineableregistrationscript, {"asset_name", "total", "per_block", "interval", "units", "fund_amount", "ipfs_hash"}},
    { "assets",   "issuemineabletestrun",       &issuemineabletestrun,       {"asset_name", "qty", "per_block", "nth_block", "units", "fund_amt"}},
#ifdef ENABLE_WALLET
    { "assets",   "issuemineable",              &issuemineable,              {"asset_name", "qty", "per_block", "nth_block", "units", "fund_amt", "change_address", "has_ipfs", "ipfs_hash"}},
#endif
    { "assets",   "getmineableinfo",            &getmineableinfo,            {"asset_name"}},
    { "assets",   "listmineableassets",         &listmineableassets,         {}},

    { "hidden",   "getassetstatedigest",        &getassetstatedigest,        {"verbose"}},
};

void RegisterAssetRPCCommands(CRPCTable &t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++)
        t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
