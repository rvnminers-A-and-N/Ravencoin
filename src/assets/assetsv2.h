// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVENCOIN_ASSETS_V2_H
#define RAVENCOIN_ASSETS_V2_H

#include "amount.h"
#include "assets/assettypes.h"

#include <string>
#include <vector>

class CAssetsCache;
class CScript;
class CTransaction;
class CTxOut;

/**
 * Version 2 asset records (assets_v2): issue data with letter Q, update data with letter R, the record rules, and the
 * burn and remint counters. docs/proposals/assets-v2-metadata.md has the rules by number (F, M, R, H).
 *
 * Nothing here looks at the chain or at a deployment. The callers do, with the state of the parent of the block.
 * Versioned formats, the permanent hash, the metadata update and burn + remint were first written by Evrmore's
 * developers (2.0.0test); the formats and rules here are those of the joint text.
 */

static const unsigned char ASSET_V2_VERSION = 2;

//! Flag bits of Q and R data
static const unsigned char ASSET_V2_REISSUABLE = 1;
static const unsigned char ASSET_V2_METADATA_MUTABLE = 2;
static const unsigned char ASSET_V2_REMINTABLE = 4;
static const unsigned char ASSET_V2_HAS_METADATA = 8;
static const unsigned char ASSET_V2_HAS_PERMANENT = 16;

//! CIDv1 as kept in memory: 01, codec, multihash code, 20, digest
static const size_t ASSET_HASH_CIDV1_SIZE = 36;

/**
 * Hash fields (H-1). In memory a hash is the 34 byte CIDv0 multihash, the 32 byte transaction id or the 36 byte CIDv1,
 * told apart by the length.
 */
bool IsAssetHashV2(const std::string& hash);
//! The field: type byte, length byte, value. Empty if the hash is none of the three
std::string EncodeAssetHashField(const std::string& hash);
//! Text of a hash: "Qm...", "b..." (base32 lower case) or hex. DecodeAssetHashText returns "" for anything else
std::string EncodeAssetHashText(const std::string& hash);
std::string DecodeAssetHashText(const std::string& text);

//! Issue data (what follows the letter Q). Decode gives the reject reason (F-1, F-2) in strReject when it fails
std::vector<unsigned char> EncodeIssueV2(const CNewAsset& asset);
bool DecodeIssueV2(const std::vector<unsigned char>& data, CNewAsset& asset, std::string& strReject);

//! Update data (what follows the letter R), F-1 and F-4
std::vector<unsigned char> EncodeUpdateV2(const CReissueAsset& update);
bool DecodeUpdateV2(const std::vector<unsigned char>& data, CReissueAsset& update, std::string& strReject);

//! The data of an output in the envelope of CScript::IsAssetV2Script(). False if it isn't, or the letter is another
bool IssueV2FromScript(const CScript& script, CNewAsset& asset, std::string& strReject);
bool UpdateV2FromScript(const CScript& script, CReissueAsset& update, std::string& strReject);

/** Output with letter Q or R: the envelope (S-1) and the data (F-1, F-2, F-4). Other outputs pass. */
bool CheckAssetV2Output(const CTxOut& out, std::string& strReject);

//! Is it an update output with amount 0? Such an output is never a coin (F-6)
bool IsUnspendableAssetUpdate(const CScript& script);

//! The asset's owner token: NAME! for NAME and $NAME, ROOT! for ROOT#TAG
std::string AssetUpdateOwnerToken(const std::string& name);

//! What an update burns, exactly, to the reissue burn address (6.2)
CAmount AssetUpdateBurnAmount(int8_t nOperation);

/**
 * The record after an update, or the reject reason (M-1 to M-7, R-2). The caller checks owner token, burn and verifier.
 */
bool ApplyAssetUpdate(const CNewAsset& record, const CReissueAsset& update, CNewAsset& result, std::string& strReject);

/** The record after amount units went to the burn-mint address (R-1). The record version doesn't change. */
void ApplyAssetBurn(CNewAsset& record, CAmount amount);

/** Output that counts as a burn: a transfer of a root, sub or restricted asset to the burn-mint holder (R-1) */
bool AssetBurnFromOutput(const CTxOut& out, std::string& name, CAmount& amount);

/** Update against the state before the transaction: record rules, and for restricted assets verifier and freeze (R-5) */
bool ContextualCheckAssetUpdate(CAssetsCache* assetCache, const CReissueAsset& update, const CTransaction& tx, std::string& strReject);

/** A line of the state digest (U-6), and the digest of lines */
std::string AssetDigestLine(const CNewAsset& asset);
std::string AssetStateDigest(std::vector<std::string> lines);

#endif // RAVENCOIN_ASSETS_V2_H
