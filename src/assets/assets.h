// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.


#ifndef RAVENCOIN_ASSET_PROTOCOL_H
#define RAVENCOIN_ASSET_PROTOCOL_H

#include "amount.h"
#include "tinyformat.h"
#include "assettypes.h"

#include <string>
#include <set>
#include <map>
#include <unordered_map>
#include <list>

#define RVN_R 114
#define RVN_V 118
#define RVN_N 110
#define RVN_Q 113
#define RVN_T 116
#define RVN_O 111

#define DEFAULT_UNITS 0
#define DEFAULT_REISSUABLE 1
#define DEFAULT_HAS_IPFS 0
#define DEFAULT_IPFS ""
#define MIN_ASSET_LENGTH 3
#define MAX_ASSET_LENGTH 32
#define OWNER_TAG "!"
#define OWNER_LENGTH 1
#define OWNER_UNITS 0
#define OWNER_ASSET_AMOUNT 1 * COIN
#define UNIQUE_ASSET_AMOUNT 1 * COIN
#define UNIQUE_ASSET_UNITS 0
#define UNIQUE_ASSETS_REISSUABLE 0

#define RESTRICTED_CHAR '$'
#define QUALIFIER_CHAR '#'

#define QUALIFIER_ASSET_MIN_AMOUNT 1 * COIN
#define QUALIFIER_ASSET_MAX_AMOUNT 10 * COIN
#define QUALIFIER_ASSET_UNITS 0

#define ASSET_TRANSFER_STRING "transfer_asset"
#define ASSET_NEW_STRING "new_asset"
#define ASSET_REISSUE_STRING "reissue_asset"

#define MINIMUM_REWARDS_PAYOUT_HEIGHT 60

class CScript;
class CDataStream;
class CTransaction;
class CTxOut;
class Coin;
class CCoinsViewCache;
class CWallet;
class CReserveKey;
class CWalletTx;
struct CAssetOutputEntry;
class CCoinControl;
struct CBlockAssetUndo;
struct CAssetRecordUndo;
class COutput;
class CValidationState;

// 2500 * 82 Bytes == 205 KB (kilobytes) of memory
#define MAX_CACHE_ASSETS_SIZE 2500

// Create map that store that state of current reissued transaction that the mempool as accepted.
// If an asset name is in this map, any other reissue transactions wont be accepted into the mempool
extern std::map<uint256, std::string> mapReissuedTx;
extern std::map<std::string, uint256> mapReissuedAssets;

class CAssets {
public:
    std::map<std::pair<std::string, std::string>, CAmount> mapAssetsAddressAmount; // pair < Asset Name , Address > -> Quantity of tokens in the address

    // Dirty, Gets wiped once flushed to database
    std::map<std::string, CNewAsset> mapReissuedAssetData; // Asset Name -> New Asset Data

    CAssets(const CAssets& assets) {
        this->mapAssetsAddressAmount = assets.mapAssetsAddressAmount;
        this->mapReissuedAssetData = assets.mapReissuedAssetData;
    }

    CAssets& operator=(const CAssets& other) {
        mapAssetsAddressAmount = other.mapAssetsAddressAmount;
        mapReissuedAssetData = other.mapReissuedAssetData;
        return *this;
    }

    CAssets() {
        SetNull();
    }

    void SetNull() {
        mapAssetsAddressAmount.clear();
        mapReissuedAssetData.clear();
    }
};

struct ErrorReport {

    enum ErrorType {
        NotSetError = 0,
        InvalidQualifierName = 1,
        EmptyString = 2,
        LengthToLarge = 3,
        InvalidSubExpressionFormula = 4,
        InvalidSyntax = 5,
        AssetDoesntExist = 6,
        FailedToVerifyAgainstAddress = 7,
        EmptySubExpression = 8,
        UnknownOperator = 9,
        ParenthesisParity = 10,
        VariableNotFound = 11
    };

    ErrorType type = ErrorType::NotSetError;
    std::string strDevData;
    std::vector<std::string> vecUserData;
};

std::string GetUserErrorString(const ErrorReport& report);

class CAssetsCache : public CAssets
{
private:
    bool AddBackSpentAsset(const Coin& coin, const std::string& assetName, const std::string& address, const CAmount& nAmount, const COutPoint& out);
    void AddToAssetBalance(const std::string& strName, const std::string& address, const CAmount& nAmount);
    bool UndoTransfer(const CAssetTransfer& transfer, const std::string& address, const COutPoint& outToRemove);
public :
    //! These are memory only containers that show dirty entries that will be databased when flushed
    std::vector<CAssetCacheUndoAssetAmount> vUndoAssetAmount;
    std::vector<CAssetCacheSpendAsset> vSpentAssets;

    //! New Assets Caches
    std::set<CAssetCacheNewAsset> setNewAssetsToRemove;
    std::set<CAssetCacheNewAsset> setNewAssetsToAdd;

    //! New Reissue Caches
    std::set<CAssetCacheReissueAsset> setNewReissueToRemove;
    std::set<CAssetCacheReissueAsset> setNewReissueToAdd;

    //! Ownership Assets Caches
    std::set<CAssetCacheNewOwner> setNewOwnerAssetsToAdd;
    std::set<CAssetCacheNewOwner> setNewOwnerAssetsToRemove;

    //! Transfer Assets Caches
    std::set<CAssetCacheNewTransfer> setNewTransferAssetsToAdd;
    std::set<CAssetCacheNewTransfer> setNewTransferAssetsToRemove;

    //! Qualfier Address Asset Caches
    std::set<CAssetCacheQualifierAddress> setNewQualifierAddressToAdd;
    std::set<CAssetCacheQualifierAddress> setNewQualifierAddressToRemove;

    //! Restricted Address Asset Caches
    std::set<CAssetCacheRestrictedAddress> setNewRestrictedAddressToAdd;
    std::set<CAssetCacheRestrictedAddress> setNewRestrictedAddressToRemove;

    //! Restricted Global Asset Caches
    std::set<CAssetCacheRestrictedGlobal> setNewRestrictedGlobalToAdd;
    std::set<CAssetCacheRestrictedGlobal> setNewRestrictedGlobalToRemove;

    //! Restricted Assets Verifier Caches
    std::set<CAssetCacheRestrictedVerifiers> setNewRestrictedVerifierToAdd;
    std::set<CAssetCacheRestrictedVerifiers> setNewRestrictedVerifierToRemove;

    //! Root Qualifier Address Map
    std::map<CAssetCacheRootQualifierChecker, std::set<std::string> > mapRootQualifierAddressesAdd;
    std::map<CAssetCacheRootQualifierChecker, std::set<std::string> > mapRootQualifierAddressesRemove;

    CAssetsCache() : CAssets()
    {
        SetNull();
        ClearDirtyCache();
    }

    CAssetsCache(const CAssetsCache& cache) : CAssets(cache)
    {
        //! Copy dirty cache also
        this->vSpentAssets = cache.vSpentAssets;
        this->vUndoAssetAmount = cache.vUndoAssetAmount;

        //! Transfer Caches
        this->setNewTransferAssetsToAdd = cache.setNewTransferAssetsToAdd;
        this->setNewTransferAssetsToRemove = cache.setNewTransferAssetsToRemove;

        //! Issue Caches
        this->setNewAssetsToRemove = cache.setNewAssetsToRemove;
        this->setNewAssetsToAdd = cache.setNewAssetsToAdd;

        //! Reissue Caches
        this->setNewReissueToRemove = cache.setNewReissueToRemove;
        this->setNewReissueToAdd = cache.setNewReissueToAdd;

        //! Owner Caches
        this->setNewOwnerAssetsToAdd = cache.setNewOwnerAssetsToAdd;
        this->setNewOwnerAssetsToRemove = cache.setNewOwnerAssetsToRemove;

        //! Qualifier Caches
        this->setNewQualifierAddressToAdd = cache.setNewQualifierAddressToAdd;
        this->setNewQualifierAddressToRemove = cache.setNewQualifierAddressToRemove;

        //! Restricted Address Caches
        this->setNewRestrictedAddressToAdd = cache.setNewRestrictedAddressToAdd;
        this->setNewRestrictedAddressToRemove = cache.setNewRestrictedAddressToRemove;

        //! Restricted Global Caches
        this->setNewRestrictedGlobalToAdd = cache.setNewRestrictedGlobalToAdd;
        this->setNewRestrictedGlobalToRemove = cache.setNewRestrictedGlobalToRemove;

        //! Restricted Verifier Caches
        this->setNewRestrictedVerifierToAdd = cache.setNewRestrictedVerifierToAdd;
        this->setNewRestrictedVerifierToRemove = cache.setNewRestrictedVerifierToRemove;

        //! Root Qualifier Address Map
        this->mapRootQualifierAddressesAdd = cache.mapRootQualifierAddressesAdd;
        this->mapRootQualifierAddressesRemove = cache.mapRootQualifierAddressesRemove;
    }

    CAssetsCache& operator=(const CAssetsCache& cache)
    {
        this->mapAssetsAddressAmount = cache.mapAssetsAddressAmount;
        this->mapReissuedAssetData = cache.mapReissuedAssetData;

        //! Copy dirty cache also
        this->vSpentAssets = cache.vSpentAssets;
        this->vUndoAssetAmount = cache.vUndoAssetAmount;

        //! Transfer Caches
        this->setNewTransferAssetsToAdd = cache.setNewTransferAssetsToAdd;
        this->setNewTransferAssetsToRemove = cache.setNewTransferAssetsToRemove;

        //! Issue Caches
        this->setNewAssetsToRemove = cache.setNewAssetsToRemove;
        this->setNewAssetsToAdd = cache.setNewAssetsToAdd;

        //! Reissue Caches
        this->setNewReissueToRemove = cache.setNewReissueToRemove;
        this->setNewReissueToAdd = cache.setNewReissueToAdd;

        //! Owner Caches
        this->setNewOwnerAssetsToAdd = cache.setNewOwnerAssetsToAdd;
        this->setNewOwnerAssetsToRemove = cache.setNewOwnerAssetsToRemove;

        //! Qualifier Caches
        this->setNewQualifierAddressToAdd = cache.setNewQualifierAddressToAdd;
        this->setNewQualifierAddressToRemove = cache.setNewQualifierAddressToRemove;

        //! Restricted Address Caches
        this->setNewRestrictedAddressToAdd = cache.setNewRestrictedAddressToAdd;
        this->setNewRestrictedAddressToRemove = cache.setNewRestrictedAddressToRemove;

        //! Restricted Global Caches
        this->setNewRestrictedGlobalToAdd = cache.setNewRestrictedGlobalToAdd;
        this->setNewRestrictedGlobalToRemove = cache.setNewRestrictedGlobalToRemove;

        //! Restricted Verifier Caches
        this->setNewRestrictedVerifierToAdd = cache.setNewRestrictedVerifierToAdd;
        this->setNewRestrictedVerifierToRemove = cache.setNewRestrictedVerifierToRemove;

        //! Root Qualifier Address Map
        this->mapRootQualifierAddressesAdd = cache.mapRootQualifierAddressesAdd;
        this->mapRootQualifierAddressesRemove = cache.mapRootQualifierAddressesRemove;

        return *this;
    }

    //! Cache only undo functions
    bool RemoveNewAsset(const CNewAsset& asset, const std::string address);
    bool RemoveTransfer(const CAssetTransfer& transfer, const std::string& address, const COutPoint& out);
    bool RemoveOwnerAsset(const std::string& assetsName, const std::string address);
    bool RemoveReissueAsset(const CReissueAsset& reissue, const std::string address, const COutPoint& out, const std::vector<std::pair<std::string, CBlockAssetUndo> >& vUndoIPFS);
    //! Undo a version 2 update, or a legacy reissue that has an undo record: the asset is undo.prior again
    bool RemoveAssetUpdate(const CReissueAsset& reissue, const std::string address, const COutPoint& out, const CAssetRecordUndo& undo);
    //! Undo a burn (assets_v2)
    bool RemoveAssetBurn(const CAssetRecordUndo& undo);
    bool UndoAssetCoin(const Coin& coin, const COutPoint& out, bool fAssetsV2 = false);
    bool RemoveQualifierAddress(const std::string& assetName, const std::string& address, const QualifierType type);
    bool RemoveRestrictedAddress(const std::string& assetName, const std::string& address, const RestrictedType type);
    bool RemoveGlobalRestricted(const std::string& assetName, const RestrictedType type);
    bool RemoveRestrictedVerifier(const std::string& assetName, const std::string& verifier, const bool fUndoingReissue = false, const bool fReplace = false);

    //! Cache only add asset functions
    bool AddNewAsset(const CNewAsset& asset, const std::string address, const int& nHeight, const uint256& blockHash);
    bool AddTransferAsset(const CAssetTransfer& transferAsset, const std::string& address, const COutPoint& out, const CTxOut& txOut);
    //! Count units sent to the burn-mint address (assets_v2). undo.prior becomes the record before
    bool AddAssetBurn(const std::string& assetName, const CAmount& nAmount, CAssetRecordUndo& undo);
    //! assets_v3 CS-6: units sent to the consume address of a consumable asset; undone with RemoveAssetBurn (the prior record)
    bool AddAssetConsume(const std::string& assetName, const CAmount& nAmount, CAssetRecordUndo& undo);
    //! assets_v3 RN-5: a renewal of an expiring unique; undone with RemoveAssetBurn (the prior record)
    bool AddAssetRenew(const std::string& assetName, int nHeight, int32_t nBlocks, CAssetRecordUndo& undo);
    //! assets_v3 RI-2: the name of an expired unique issued again; undone with RemoveReplacedUnique
    bool ReplaceExpiredUnique(const CNewAsset& asset, const std::string& address, int nHeight, CAssetRecordUndo& undo);
    bool RemoveReplacedUnique(const CAssetRecordUndo& undo, const std::string& address, CAmount nAmount);
    bool AddOwnerAsset(const std::string& assetsName, const std::string address);
    bool AddReissueAsset(const CReissueAsset& reissue, const std::string address, const COutPoint& out);
    bool AddQualifierAddress(const std::string& assetName, const std::string& address, const QualifierType type);
    bool AddRestrictedAddress(const std::string& assetName, const std::string& address, const RestrictedType type);
    bool AddGlobalRestricted(const std::string& assetName, const RestrictedType type);
    //! fReplace (assets_v2): the last change in a block counts, not the first
    bool AddRestrictedVerifier(const std::string& assetName, const std::string& verifier, const bool fReplace = false);

    //! Cache only validation functions
    bool TrySpendCoin(const COutPoint& out, const CTxOut& coin, bool fAssetsV2 = false);

    //! Help functions
    bool ContainsAsset(const CNewAsset& asset);
    bool ContainsAsset(const std::string& assetName);

    //! Returns true if an asset with this name already exists
    bool CheckIfAssetExists(const std::string& name, bool fForceDuplicateCheck = true);

    //! Returns true if an asset with the name exists, and it was able to get the asset metadata from database
    bool GetAssetMetaDataIfExists(const std::string &name, CNewAsset &asset);
    bool GetAssetMetaDataIfExists(const std::string &name, CNewAsset &asset, int& nHeight, uint256& blockHash);

    //! One cache layer of the metadata lookup: 1 found, 0 removed here, -1 not known to this layer. nHeight and blockHash
    //! are set if the asset was issued in this layer
    int FindAssetInLayer(const std::string& name, CNewAsset& asset, int& nHeight, uint256& blockHash) const;

    //! Returns true if the Asset Verifier String was found for an asset_name, if fSkipTempCache is true, it will only search passets pointer and databases
    bool GetAssetVerifierStringIfExists(const std::string &name, CNullAssetTxVerifierString& verifier, bool fSkipTempCache = false);

    //! Return true if the address has the given qualifier assigned to it
    bool CheckForAddressQualifier(const std::string &qualifier_name, const std::string& address, bool fSkipTempCache = false);

    //! Return true if the address is marked as frozen
    bool CheckForAddressRestriction(const std::string &restricted_name, const std::string& address, bool fSkipTempCache = false);

    //! Return true if the restricted asset is globally freezing trading
    bool CheckForGlobalRestriction(const std::string &restricted_name, bool fSkipTempCache = false);

    //! Calculate the size of the CAssets (in bytes)
    size_t DynamicMemoryUsage() const;

    //! Get the size of the none databased cache
    size_t GetCacheSize() const;
    size_t GetCacheSizeV2() const;

    //! Flush all new cache entries into the passets global cache
    bool Flush();

    //! Write asset cache data to database
    bool DumpCacheToDatabase();

    //! Clear all dirty cache sets, vetors, and maps
    void ClearDirtyCache() {

        vUndoAssetAmount.clear();
        vSpentAssets.clear();

        setNewAssetsToRemove.clear();
        setNewAssetsToAdd.clear();

        setNewReissueToAdd.clear();
        setNewReissueToRemove.clear();

        setNewTransferAssetsToAdd.clear();
        setNewTransferAssetsToRemove.clear();

        setNewOwnerAssetsToAdd.clear();
        setNewOwnerAssetsToRemove.clear();

        mapReissuedAssetData.clear();
        mapAssetsAddressAmount.clear();

        setNewQualifierAddressToAdd.clear();
        setNewQualifierAddressToRemove.clear();

        setNewRestrictedAddressToAdd.clear();
        setNewRestrictedAddressToRemove.clear();

        setNewRestrictedGlobalToAdd.clear();
        setNewRestrictedGlobalToRemove.clear();

        setNewRestrictedVerifierToAdd.clear();
        setNewRestrictedVerifierToRemove.clear();

        mapRootQualifierAddressesAdd.clear();
        mapRootQualifierAddressesRemove.clear();
    }

   std::string CacheToString() const {

       return strprintf(
               "vNewAssetsToRemove size : %d, vNewAssetsToAdd size : %d, vNewTransfer size : %d, vSpentAssets : %d\n"
               "setNewQualifierAddressToAdd size : %d, setNewQualifierAddressToRemove size : %d, setNewRestrictedAddressToAdd size : %d\n"
               "setNewRestrictedAddressToRemove size : %d, setNewRestrictedGlobalToAdd size : %d, setNewRestrictedGlobalToRemove : %d",
               setNewAssetsToRemove.size(), setNewAssetsToAdd.size(), setNewTransferAssetsToAdd.size(),
               vSpentAssets.size(), setNewQualifierAddressToAdd.size(), setNewQualifierAddressToRemove.size(), setNewRestrictedAddressToAdd.size(),
               setNewRestrictedAddressToRemove.size(), setNewRestrictedGlobalToAdd.size(), setNewRestrictedGlobalToRemove.size());
   }
};

//! Functions to be used to get access to the current burn amount required for specific asset issuance transactions
CAmount GetIssueAssetBurnAmount();
CAmount GetReissueAssetBurnAmount();
CAmount GetIssueSubAssetBurnAmount();
CAmount GetIssueUniqueAssetBurnAmount();
CAmount GetIssueMsgChannelAssetBurnAmount();
CAmount GetIssueQualifierAssetBurnAmount();
CAmount GetIssueSubQualifierAssetBurnAmount();
CAmount GetIssueRestrictedAssetBurnAmount();
CAmount GetAddNullQualifierTagBurnAmount();
CAmount GetBurnAmount(const AssetType type);
CAmount GetBurnAmount(const int nType);

//! Functions to be used to get access to the burn address for a given asset type issuance
std::string GetBurnAddress(const AssetType type);
std::string GetBurnAddress(const int nType);

void GetTxOutAssetTypes(const std::vector<CTxOut>& vout, int& issues, int& reissues, int& transfers, int& owners, bool fAssetsV2 = false);

//! Check is an asset name is valid, and being able to return the asset type if needed
bool IsAssetNameValid(const std::string& name);
//! Is the name a valid qualifier name (#NAME)? In assetnames.cpp
bool IsQualifierNameValid(const std::string& name);
bool IsAssetNameValid(const std::string& name, AssetType& assetType);
bool IsAssetNameValid(const std::string& name, AssetType& assetType, std::string& error);

//! Check if an unique tagname is valid
bool IsUniqueTagValid(const std::string& tag);

//! Check if an asset is an owner
bool IsAssetNameAnOwner(const std::string& name);

//! Check if an asset is a restricted asset
bool IsAssetNameAnRestricted(const std::string& name);

//! Check if an asset is a qualifier asset or sub qualifier
bool IsAssetNameAQualifier(const std::string& name, bool fOnlyQualifiers = false);

//! Check if an asset is a sub qualifier
bool IsAssetNameASubQualifier(const std::string& name);

//! Check if an asset is a message channel
bool IsAssetNameAnMsgChannel(const std::string& name);

bool IsAssetNameARoot(const std::string& name);

//! Get the root name of an asset
std::string GetParentName(const std::string& name); // Gets the parent name of a subasset TEST/TESTSUB would return TEST

//! Get the owner token name belonging to a restricted asset
std::string RestrictedNameToOwnerName(const std::string& name);

//! Get the owner token name belonging to an asset balance
std::string GetAssetOwnerName(const std::string& name);

//! Build a unique asset buy giving the root name, and the tag name (ROOT, TAG) => ROOT#TAG
std::string GetUniqueAssetName(const std::string& parent, const std::string& tag);

//! Given a type, and an asset name, return if that name is valid based on the type
bool IsTypeCheckNameValid(const AssetType type, const std::string& name, std::string& error);

//! These types of asset tx, have specific metadata at certain indexes in the transaction.
//! These functions pull data from the scripts at those indexes
bool AssetFromTransaction(const CTransaction& tx, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool OwnerFromTransaction(const CTransaction& tx, std::string& ownerName, std::string& strAddress, bool fAssetsV2 = false);
bool ReissueAssetFromTransaction(const CTransaction& tx, CReissueAsset& reissue, std::string& strAddress, bool fAssetsV2 = false);
bool UniqueAssetFromTransaction(const CTransaction& tx, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool MsgChannelAssetFromTransaction(const CTransaction& tx, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool QualifierAssetFromTransaction(const CTransaction& tx, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool RestrictedAssetFromTransaction(const CTransaction& tx, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);

//! Get specific asset type metadata from the given scripts
//! fAssetsV2 in the functions below: may the output be P2AH, i.e. was it created when assets_v2 was active
//! (IsAssetsV2Coin)? When false, strAddress is what it was before assets_v2 (see ExtractDestination). It only
//! affects the address, never the asset data.
bool TransferAssetFromScript(const CScript& scriptPubKey, CAssetTransfer& assetTransfer, std::string& strAddress, bool fAssetsV2 = false);
bool AssetFromScript(const CScript& scriptPubKey, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool OwnerAssetFromScript(const CScript& scriptPubKey, std::string& assetName, std::string& strAddress, bool fAssetsV2 = false);
bool ReissueAssetFromScript(const CScript& scriptPubKey, CReissueAsset& reissue, std::string& strAddress, bool fAssetsV2 = false);
bool MsgChannelAssetFromScript(const CScript& scriptPubKey, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool QualifierAssetFromScript(const CScript& scriptPubKey, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool RestrictedAssetFromScript(const CScript& scriptPubKey, CNewAsset& asset, std::string& strAddress, bool fAssetsV2 = false);
bool AssetNullDataFromScript(const CScript& scriptPubKey, CNullAssetTxData& assetData, std::string& strAddress);
//! With fAssetsV2 the verifier is the data of the first push, and nothing may follow it (V-1)
bool AssetNullVerifierDataFromScript(const CScript& scriptPubKey, CNullAssetTxVerifierString& verifierData, bool fAssetsV2 = false);
//! Typed null asset data (P2SH and P2AH holders). Strict: exactly one encoding. Not active before assets_v2
bool AssetTypedNullDataFromScript(const CScript& scriptPubKey, CNullAssetTxData& assetData, std::string& strAddress);
//! Untyped, or with fAssetsV2 also typed, null asset data
bool AnyAssetNullDataFromScript(const CScript& scriptPubKey, CNullAssetTxData& assetData, std::string& strAddress, bool fAssetsV2);
bool GlobalAssetNullDataFromScript(const CScript& scriptPubKey, CNullAssetTxData& assetData);

//! Pay-to-asset-hash (P2AH) helpers
//! Can this asset be named in a P2AH preimage? Owner tokens (NAME!) and unique assets (ROOT#TAG) can
bool IsAssetAuthName(const std::string& name);
//! Does the P2AH spending rule apply to this coin (its form, its height, the chain's rule for early coins)?
//! nAssetsV2Height: see GetAssetsV2Height(). Whose the coin is (address, holder records) is IsAssetsV2Coin() alone.
bool IsAssetAuthInput(const Coin& coin, int nAssetsV2Height);
//! Does the transaction spend a P2AH output?
bool SpendsAssetAuth(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height);
//! The data of a scriptSig that is exactly one minimal push
bool AssetAuthPushFromScriptSig(const CScript& scriptSig, std::vector<unsigned char>& vchPreimage);
//! Does the script have the asset opcode right after a P2AH base? And is what follows the one valid encoding?
bool HasAssetAuthEnvelope(const CScript& scriptPubKey);
bool IsStrictAssetAuthEnvelope(const CScript& scriptPubKey);
//! Parse the preimage revealed in a P2AH input's scriptSig (must be a single push)
bool AssetAuthPreimageFromScriptSig(const CScript& scriptSig, CAssetAuthPreimage& preimage);
/** Bounded structural pre-scan of a serialized preimage payload (no allocations) */
bool AssetAuthPreimageFramingValid(const std::vector<unsigned char>& vchPreimage, std::string& strError);
/** Strict (framing + semantic + canonical-form) preimage decoder shared by all ingress paths */
bool AssetAuthPreimageStrictFromRaw(const std::vector<unsigned char>& vchPreimage, CAssetAuthPreimage& preimage, std::string& strError);
//! Extract the committed preimage hash from a P2AH scriptPubKey
bool AssetAuthHashFromScript(const CScript& scriptPubKey, uint160& hashRet);

//! Per-input result details from CheckTxAssetAuthInputs, used by RPC to report why a
//! P2AH spend is or isn't authorized
struct CAssetAuthInputInfo {
    size_t nIndex;                              // index into tx.vin
    CAssetAuthPreimage preimage;                // preimage revealed in the scriptSig
    bool fAuthorized;                           // whether enough committed owner assets move in this tx
    std::vector<std::string> vAuthorizingAssets; // the committed owner assets that do move
};

//! Consensus check for P2AH inputs: every P2AH input being spent must reveal a preimage
//! matching its committed hash, and at least preimage.nRequired of the committed owner
//! assets must move through the transaction (be present in inputs, from key-protected
//! inputs or from already-authorized P2AH inputs). Used by both consensus validation
//! (Consensus::CheckTxAssets) and the verifyassetauth RPC so they can never disagree
bool CheckTxAssetAuthInputs(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, std::string& strError, std::vector<CAssetAuthInputInfo>* vInfoRet = nullptr);

//! Check to make sure the script contains the burn transaction
bool CheckIssueBurnTx(const CTxOut& txOut, const AssetType& type, const int numberIssued);
bool CheckIssueBurnTx(const CTxOut& txOut, const AssetType& type);
//! An output of exactly nBurnAmount to the burn address of the type (assets_v3 EX-3: expiring uniques)
bool CheckIssueBurnTxAmount(const CTxOut& txOut, const AssetType& type, CAmount nBurnAmount);

// TODO, maybe remove this function and input that check into the CheckIssueBurnTx.
//! Check to make sure the script contains the reissue burn data
bool CheckReissueBurnTx(const CTxOut& txOut);
bool CheckReissueBurnTx(const CTxOut& txOut, CAmount nBurnAmount);

//! issue asset scripts to make sure script meets the standards
bool CheckIssueDataTx(const CTxOut& txOut, bool fAssetsV2 = false); // OP_RAVEN_ASSET RVNQ (That is a Q as in Que not an O)
bool CheckOwnerDataTx(const CTxOut& txOut, bool fAssetsV2 = false);// OP_RAVEN_ASSET RVNO
bool CheckReissueDataTx(const CTxOut& txOut, bool fAssetsV2 = false);// OP_RAVEN_ASSET RVNR
bool CheckTransferOwnerTx(const CTxOut& txOut, bool fAssetsV2 = false);// OP_RAVEN_ASSET RVNT

//! Check the Encoded hash and make sure it is either an IPFS hash or a OIP hash
bool CheckEncoded(const std::string& hash, std::string& strError);

//! Checks the amount and units, and makes sure that the amount uses the correct decimals
bool CheckAmountWithUnits(const CAmount& nAmount, const int8_t nUnits);

//! Check script and see if it matches the asset issuance template
bool IsScriptNewAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptNewAsset(const CScript& scriptPubKey, int& nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the unquie issuance template
bool IsScriptNewUniqueAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptNewUniqueAsset(const CScript &scriptPubKey, int &nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the owner issuance template
bool IsScriptOwnerAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptOwnerAsset(const CScript& scriptPubKey, int& nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the reissue template
bool IsScriptReissueAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptReissueAsset(const CScript& scriptPubKey, int& nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the transfer asset template
bool IsScriptTransferAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptTransferAsset(const CScript& scriptPubKey, int& nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the message channel issuance template
bool IsScriptNewMsgChannelAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptNewMsgChannelAsset(const CScript& scriptPubKey, int& nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the qualifier issuance template
bool IsScriptNewQualifierAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptNewQualifierAsset(const CScript &scriptPubKey, int &nStartingIndex, bool fAssetsV2 = false);

//! Check script and see if it matches the restricted issueance template
bool IsScriptNewRestrictedAsset(const CScript& scriptPubKey, bool fAssetsV2 = false);
bool IsScriptNewRestrictedAsset(const CScript &scriptPubKey, int &nStartingIndex, bool fAssetsV2 = false);

bool IsNewOwnerTxValid(const CTransaction& tx, const std::string& assetName, const std::string& address, std::string& errorMsg, bool fAssetsV2 = false);

void GetAllAdministrativeAssets(CWallet *pwallet, std::vector<std::string> &names, int nMinConf = 1);
void GetAllMyAssets(CWallet* pwallet, std::vector<std::string>& names, int nMinConf = 1, bool fIncludeAdministrator = false, bool fOnlyAdministrator = false);

//! Validation says what the coin is (IsAssetsV2Coin); the default is for wallet and display
bool GetAssetInfoFromScript(const CScript& scriptPubKey, std::string& strName, CAmount& nAmount, bool fAssetsV2 = true);

bool GetAssetData(const CScript& script, CAssetOutputEntry& data, bool fAssetsV2 = false);

bool GetBestAssetAddressAmount(CAssetsCache& cache, const std::string& assetName, const std::string& address);


//! Decode and Encode IPFS hashes, or OIP hashes
std::string DecodeAssetData(std::string encoded);
std::string EncodeAssetData(std::string decoded);
std::string DecodeIPFS(std::string encoded);
std::string EncodeIPFS(std::string decoded);

#ifdef ENABLE_WALLET

//! The asset balances of one wallet (false without a wallet)
bool GetAllMyAssetBalances(CWallet* pwallet, std::map<std::string, std::vector<COutput> >& outputs, std::map<std::string, CAmount>& amounts, const int confirmations = 0, const std::string& prefix = "");
bool GetMyAssetBalance(CWallet* pwallet, const std::string& name, CAmount& balance, const int& confirmations);

//! Creates new asset issuance transaction
bool CreateAssetTransaction(CWallet* pwallet, CCoinControl& coinControl, const CNewAsset& asset, const std::string& address, std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey, CAmount& nFeeRequired, std::string* verifier_string = nullptr);
bool CreateAssetTransaction(CWallet* pwallet, CCoinControl& coinControl, const std::vector<CNewAsset> assets, const std::string& address, std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey, CAmount& nFeeRequired, std::string* verifier_string = nullptr);

//! Create a reissue asset transaction
bool CreateReissueAssetTransaction(CWallet* pwallet, CCoinControl& coinControl, const CReissueAsset& asset, const std::string& address, std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey, CAmount& nFeeRequired, std::string* verifier_string = nullptr);


//! Create a transfer asset transaction
bool CreateTransferAssetTransaction(CWallet* pwallet, const CCoinControl& coinControl, const std::vector< std::pair<CAssetTransfer, std::string> >vTransfers, const std::string& changeAddress, std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey, CAmount& nFeeRequired, std::vector<std::pair<CNullAssetTxData, std::string> >* nullAssetTxData = nullptr, std::vector<CNullAssetTxData>* nullGlobalRestrictionData = nullptr);

//! Send any type of asset transaction to the network
bool SendAssetTransaction(CWallet* pwallet, CWalletTx& transaction, CReserveKey& reserveKey, std::pair<int, std::string>& error, std::string& txid);
std::string GetAssetTransactionErrorMessage(const CValidationState& state);

/** Verifies that this wallet owns the give asset */
//! Whether a wallet can send an asset
bool VerifyWalletHasAsset(CWallet* pwallet, const std::string& asset_name, std::pair<int, std::string>& pairError);
#endif

/**
 * The address index entry of an output that is not P2PKH, P2SH or P2PK: the address type (1 key hash, 2 script
 * hash, 3 P2AH), or 0 for none. For an asset output nameRet and amountRet are the asset's, for a bare P2AH
 * output they are RVN and the value. fAssetsV2: see ExtractDestination.
 */
int GetAssetAddressIndexType(const CTxOut& out, bool fAssetsV2, uint160& hashRet, std::string& nameRet, CAmount& amountRet);

/** Helper method for extracting address bytes, asset name and amount from an asset script */
bool ParseAssetScript(CScript scriptPubKey, uint160 &hashBytes, int& nScriptType, std::string &assetName, CAmount &assetAmount, bool fAssetsV2);

/** Helper method for extracting #TAGS from a verifier string */
void ExtractVerifierStringQualifiers(const std::string& verifier, std::set<std::string>& qualifiers);
bool CheckVerifierString(const std::string& verifier, std::set<std::string>& setFoundQualifiers, std::string& strError, ErrorReport* errorReport = nullptr);
std::string GetStrippedVerifierString(const std::string& verifier);

/** Helper methods that validate changes to null asset data transaction databases */
bool VerifyNullAssetDataFlag(const int& flag, std::string& strError);
bool VerifyQualifierChange(CAssetsCache& cache, const CNullAssetTxData& data, const std::string& address, std::string& strError);
bool VerifyRestrictedAddressChange(CAssetsCache& cache, const CNullAssetTxData& data, const std::string& address, std::string& strError);
bool VerifyGlobalRestrictedChange(CAssetsCache& cache, const CNullAssetTxData& data, std::string& strError);

//// Non Contextual Check functions
bool CheckVerifierAssetTxOut(const CTxOut& txout, std::string& strError, bool fAssetsV2 = false);
bool CheckNewAsset(const CNewAsset& asset, std::string& strError);
bool CheckReissueAsset(const CReissueAsset& asset, std::string& strError);

//// Contextual Check functions
bool ContextualCheckNullAssetTxOut(const CTxOut& txout, CAssetsCache* assetCache, std::string& strError, std::vector<std::pair<std::string, CNullAssetTxData>>* myNullAssetData = nullptr);
bool ContextualCheckGlobalAssetTxOut(const CTxOut& txout, CAssetsCache* assetCache, std::string& strError);
bool ContextualCheckVerifierAssetTxOut(const CTxOut& txout, CAssetsCache* assetCache, std::string& strError, bool fAssetsV2 = false);
bool ContextualCheckVerifierString(CAssetsCache* cache, const std::string& verifier, const std::string& check_address, std::string& strError, ErrorReport* errorReport = nullptr);
bool ContextualCheckNewAsset(CAssetsCache* assetCache, const CNewAsset& asset, std::string& strError, bool fCheckMempool = false);
bool ContextualCheckTransferAsset(CAssetsCache* assetCache, const CAssetTransfer& transfer, const std::string& address, std::string& strError);
bool ContextualCheckReissueAsset(CAssetsCache* assetCache, const CReissueAsset& reissue_asset, std::string& strError, const CTransaction& tx, bool fAssetsV2);
bool ContextualCheckReissueAsset(CAssetsCache* assetCache, const CReissueAsset& reissue_asset, std::string& strError);
bool ContextualCheckUniqueAssetTx(CAssetsCache* assetCache, std::string& strError, const CTransaction& tx, bool fAssetsV2 = false);
bool ContextualCheckUniqueAsset(CAssetsCache* assetCache, const CNewAsset& unique_asset, std::string& strError);

#endif //RAVENCOIN_ASSET_PROTOCOL_H
