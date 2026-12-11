// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_ASSETDB_H
#define RAVEN_ASSETDB_H

#include "amount.h"
#include "fs.h"
#include "serialize.h"

#include <string>
#include <map>
#include <dbwrapper.h>

#include "assettypes.h"

const int8_t ASSET_UNDO_INCLUDES_VERIFIER_STRING = -1;

class uint256;
class COutPoint;

struct CBlockAssetUndo
{
    bool fChangedIPFS;
    bool fChangedUnits;
    std::string strIPFS;
    int32_t nUnits;
    int8_t version;
    bool fChangedVerifierString;
    std::string verifierString;

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action) {
        READWRITE(fChangedUnits);
        READWRITE(fChangedIPFS);
        READWRITE(strIPFS);
        READWRITE(nUnits);
        if (ser_action.ForRead()) {
            if (!s.empty() and s.size() >= 1) {
                int8_t nVersionCheck;
                ::Unserialize(s, nVersionCheck);

                if (nVersionCheck == ASSET_UNDO_INCLUDES_VERIFIER_STRING) {
                    ::Unserialize(s, fChangedVerifierString);
                    ::Unserialize(s, verifierString);
                }
                version = nVersionCheck;
            }
        } else {
            ::Serialize(s, ASSET_UNDO_INCLUDES_VERIFIER_STRING);
            ::Serialize(s, fChangedVerifierString);
            ::Serialize(s, verifierString);
        }
    }
};

/**
 * assets_v2: what one transaction changed, to undo it. The complete record as it was, never a difference. A block has
 * one entry per changed record and event, in the order of the events; they are undone from the back. (The schedules of
 * mineable assets are complete prior entries too, see CMineableBlockUndo.)
 */
struct CAssetRecordUndo
{
    enum Event : int8_t {
        UPDATE = 1, //!< version 2 update, or a legacy reissue while assets_v2 is active
        BURN = 2,   //!< output to the burn-mint address
        TAG = 3,    //!< qualifier added to or removed from an address, in either form
        FREEZE = 4, //!< address frozen or unfrozen, in either form
        GLOBAL = 5, //!< global freeze or unfreeze
        VAULT = 6,   //!< a vault operation that changed the vault's asset record (vault_assets)
        CONSUME = 7, //!< assets_v3: consumption of a consumable asset (CS-6, CS-13)
        RENEW = 8,   //!< assets_v3: renewal of an expiring unique (RN-5)
        REISSUE = 9  //!< assets_v3: the name of an expired unique issued again (RI-2)
    };

    int8_t nEvent = 0;
    uint32_t nTx = 0; //!< index of the transaction in the block
    CNewAsset prior;             //!< for TAG, FREEZE and GLOBAL only the name
    bool fVerifierChanged = false;
    std::string strPriorVerifier;
    std::string strAddress;      //!< TAG, FREEZE: the holder
    bool fPriorSet = false;      //!< TAG, FREEZE, GLOBAL: was it tagged or frozen before?

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action) {
        int8_t nFormat = 2;
        READWRITE(nFormat);
        if (nFormat != 2)
            throw std::ios_base::failure("asset record undo: unknown format");
        READWRITE(nEvent);
        READWRITE(nTx);
        ReadWriteFullAssetRecord(s, ser_action, prior);
        READWRITE(fVerifierChanged);
        READWRITE(strPriorVerifier);
        READWRITE(strAddress);
        READWRITE(fPriorSet);
    }
};

/** Access to the block database (blocks/index/) */
class CAssetsDB : public CDBWrapper
{
public:
    explicit CAssetsDB(size_t nCacheSize, bool fMemory = false, bool fWipe = false);

    CAssetsDB(const CAssetsDB&) = delete;
    CAssetsDB& operator=(const CAssetsDB&) = delete;

    // Write to database functions
    bool WriteAssetData(const CNewAsset& asset, const int nHeight, const uint256& blockHash);
    bool WriteAssetAddressQuantity(const std::string& assetName, const std::string& address, const CAmount& quantity);
    bool WriteAddressAssetQuantity( const std::string& address, const std::string& assetName, const CAmount& quantity);
    bool WriteBlockUndoAssetData(const uint256& blockhash, const std::vector<std::pair<std::string, CBlockAssetUndo> >& assetUndoData);
    bool WriteReissuedMempoolState();
    bool WriteBlockRecordUndo(const uint256& blockhash, const std::vector<CAssetRecordUndo>& vUndo);
    //! assets_v2: set while the chain state and the asset databases are being written. It stays behind when that is
    //! interrupted, and then they may not belong to the same block.
    bool WriteFlushMarker(const uint256& blockhash);
    bool EraseFlushMarker();
    //! assets_v2: the first block that was connected with its rules. Not there if a release without them connected it
    bool WriteAssetsV2Start(const uint256& blockhash);
    bool ReadAssetsV2Start(uint256& blockhash);
    //! assets_v2: the best block of the last flush by a release with its rules. Another one if a release without them went on
    bool WriteAssetsV2Best(const uint256& blockhash);
    bool ReadAssetsV2Best(uint256& blockhash);

    // Read from database functions
    bool ReadAssetData(const std::string& strName, CNewAsset& asset, int& nHeight, uint256& blockHash);
    bool ReadAssetAddressQuantity(const std::string& assetName, const std::string& address, CAmount& quantity);
    bool ReadAddressAssetQuantity(const std::string& address, const std::string& assetName, CAmount& quantity);
    bool ReadBlockUndoAssetData(const uint256& blockhash, std::vector<std::pair<std::string, CBlockAssetUndo> >& assetUndoData);
    bool ReadReissuedMempoolState();
    //! False only if there is an entry that can't be read; vUndo is empty if there is none
    bool ReadBlockRecordUndo(const uint256& blockhash, std::vector<CAssetRecordUndo>& vUndo);
    bool HasFlushMarker();
    bool ReadFlushMarker(uint256& blockhash);

    // Erase from database functions
    bool EraseAssetData(const std::string& assetName);
    //! Names of the records of mineable ("&") assets
    bool MineableAssetNames(std::vector<std::string>& vNames);
    //! Erase every balance of an asset in the address index (-assetindex), both directions
    bool EraseAssetAddressEntries(const std::string& assetName);
    bool EraseMyAssetData(const std::string& assetName);
    bool EraseAssetAddressQuantity(const std::string &assetName, const std::string &address);
    bool EraseAddressAssetQuantity(const std::string &address, const std::string &assetName);

    // Helper functions
    bool LoadAssets();
    bool AssetDir(std::vector<CDatabasedAssetData>& assets, const std::string filter, const size_t count, const long start);
    bool AssetDir(std::vector<CDatabasedAssetData>& assets);

    bool AddressDir(std::vector<std::pair<std::string, CAmount> >& vecAssetAmount, int& totalEntries, const bool& fGetTotal, const std::string& address, const size_t count, const long start);
    bool AssetAddressDir(std::vector<std::pair<std::string, CAmount> >& vecAddressAmount, int& totalEntries, const bool& fGetTotal, const std::string& assetName, const size_t count, const long start);
    //! All holders of an asset that still hold something, the first nMax of them in the list. Needs -assetindex.
    bool GetHolders(const std::string& assetName, size_t nMax, std::vector<std::pair<std::string, CAmount> >& vHolders, size_t& nHolders, CAmount& nTotal);
};


#endif //RAVEN_ASSETDB_H
