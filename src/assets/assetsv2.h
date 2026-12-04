// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVENCOIN_ASSETS_V2_H
#define RAVENCOIN_ASSETS_V2_H

#include "amount.h"
#include "assets/assettypes.h"

#include <map>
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

//! The data of an output with letter Q or R in its envelope. False if it isn't, or the letter is another
bool IssueV2FromScript(const CScript& script, CNewAsset& asset, std::string& strReject);
bool UpdateV2FromScript(const CScript& script, CReissueAsset& update, std::string& strReject);

/**
 * Is the script the one encoding (S-1) of an asset on its base: the strict envelope, and data that decodes and encodes
 * to the same bytes? strReject is the reason if it isn't. Only for scripts on a P2SH or P2AH base, or with letter Q or R.
 */
bool IsStrictAssetScript(const CScript& script, std::string& strReject);

/**
 * What an output of a transaction must be once assets_v2 is active: the envelope on P2SH and P2AH bases and with letters
 * Q and R (S-1, F-1, F-2, F-4), asset opcode and marker at byte 25 only after P2PKH or P2AH (S-5), no value on updates
 * (S-7), typed null asset data in its two forms (N-1), a verifier that is one push (V-1). Other outputs pass.
 */
bool CheckAssetV2Output(const CTxOut& out, std::string& strReject);

//! Does the output need assets_v2 to be what it says (L-1)? Such outputs are not relayed before activation: letters Q
//! and R, assets on P2SH, any P2AH output, typed null asset data. (Registrations of mineable assets are checked apart.)
bool OutputNeedsAssetsV2(const CTxOut& out);
//! The same for a transaction, registrations included
bool TransactionNeedsAssetsV2(const CTransaction& tx);

//! Is it an output with amount 0 of a form that only assets_v2 has? Such an output is never a coin (F-6). For the other
//! forms CScript::IsUnspendable() says the same.
bool IsUnspendableAssetV2(const CScript& script);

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

/** A balance line of the asset set (getassetsetinfo): the units of an asset on outputs with one base (hex) */
std::string AssetBalanceLine(const std::string& name, const std::string& baseHex, CAmount amount);
/** How many lines there are of each kind; the kind is what stands before the first '|' */
std::map<std::string, uint64_t> CountAssetStateLines(const std::vector<std::string>& lines);

#endif // RAVENCOIN_ASSETS_V2_H
