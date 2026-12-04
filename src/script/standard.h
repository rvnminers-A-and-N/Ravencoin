// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_SCRIPT_STANDARD_H
#define RAVEN_SCRIPT_STANDARD_H

#include "script/interpreter.h"
#include "uint256.h"

#include <boost/variant.hpp>

#include <stdint.h>

static const bool DEFAULT_ACCEPT_DATACARRIER = true;

class CKeyID;
class CScript;

/** A reference to a CScript: the Hash160 of its serialization (see script.h) */
class CScriptID : public uint160
{
public:
    CScriptID() : uint160() {}
    CScriptID(const CScript& in);
    CScriptID(const uint160& in) : uint160(in) {}
};

/** RVN START */
/** A reference to a P2AH asset authorization set: the Hash160 of the serialized CAssetAuthPreimage */
class CAssetAuthID : public uint160
{
public:
    CAssetAuthID() : uint160() {}
    CAssetAuthID(const uint160& in) : uint160(in) {}
};
/** RVN END */

/**
 * Default setting for nMaxDatacarrierBytes. 80 bytes of data, +1 for OP_RETURN,
 * +2 for the pushdata opcodes.
 */
static const unsigned int MAX_OP_RETURN_RELAY = 83;
//! The longest verifier output once assets_v2 is active: 80 characters (L-4)
static const unsigned int MAX_VERIFIER_RELAY = 85;

/**
 * A data carrying output is an unspendable output containing data. The script
 * type is designated as TX_NULL_DATA.
 */
extern bool fAcceptDatacarrier;

/** Maximum size of TX_NULL_DATA scripts that this node considers standard. */
extern unsigned nMaxDatacarrierBytes;

/**
 * Mandatory script verification flags that all new blocks must comply with for
 * them to be valid. (but old blocks may not comply with) Currently just P2SH,
 * but in the future other flags may be added, such as a soft-fork to enforce
 * strict DER encoding.
 *
 * Failing one of these tests may trigger a DoS ban - see CheckInputs() for
 * details.
 */
static const unsigned int MANDATORY_SCRIPT_VERIFY_FLAGS = SCRIPT_VERIFY_P2SH;

enum txnouttype
{
    TX_NONSTANDARD = 0,
    // 'standard' transaction types:
    TX_PUBKEY = 1,
    TX_PUBKEYHASH = 2,
    TX_SCRIPTHASH = 3,
    TX_MULTISIG = 4,
    TX_NULL_DATA = 5, //!< unspendable OP_RETURN script that carries data
    TX_WITNESS_V0_SCRIPTHASH = 6,
    TX_WITNESS_V0_KEYHASH = 7,
    /** RVN START */
    TX_WITNESS_V2_PQ_KEYHASH = 13, // RIP-25: Witness v2 PQ hybrid key hash (12 is TX_ASSET_AUTH)
    TX_NEW_ASSET = 8,
    TX_REISSUE_ASSET = 9,
    TX_TRANSFER_ASSET = 10,
    TX_RESTRICTED_ASSET_DATA = 11, //!< unspendable OP_RAVEN_ASSET script that carries data
    TX_ASSET_AUTH = 12, //!< pay-to-asset-hash (P2AH): spendable by moving committed owner assets
    /** RVN END */
};

class CNoDestination {
public:
    friend bool operator==(const CNoDestination &a, const CNoDestination &b) { return true; }
    friend bool operator<(const CNoDestination &a, const CNoDestination &b) { return true; }
};

/** RIP-25: Witness v2 PQ destination: holds the 32-byte witness program (SHA256 of ML-DSA pubkey) */
class WitnessV2PQDestination {
public:
    uint256 witnessProgram;

    WitnessV2PQDestination() : witnessProgram() {}
    WitnessV2PQDestination(const uint256& wp) : witnessProgram(wp) {}

    friend bool operator==(const WitnessV2PQDestination& a, const WitnessV2PQDestination& b) { return a.witnessProgram == b.witnessProgram; }
    friend bool operator<(const WitnessV2PQDestination& a, const WitnessV2PQDestination& b) { return a.witnessProgram < b.witnessProgram; }
};

/**
 * A txout script template with a specific destination. It is either:
 *  * CNoDestination: no destination set
 *  * CKeyID: TX_PUBKEYHASH destination
 *  * CScriptID: TX_SCRIPTHASH destination
 *  * CAssetAuthID: TX_ASSET_AUTH (P2AH) destination
 *  A CTxDestination is the internal data type encoded in a ravencoin address
 */
typedef boost::variant<CNoDestination, CKeyID, CScriptID, CAssetAuthID, WitnessV2PQDestination> CTxDestination;

/** Check whether a CTxDestination is a CNoDestination. */
bool IsValidDestination(const CTxDestination& dest);

/** Address index type of pq_v2 outputs (1: key hash, 2: script hash, 4: PQ program). The index keys are 20 bytes,
 *  so a PQ program (OP_2 <32 bytes>) is indexed under HASH160(program); getaddress* RPCs map the address to it. */
static const int ADDRESS_INDEX_TYPE_PQ = 4;
bool ExtractPQIndexHash(const CScript& scriptPubKey, uint160& hashOut);
uint160 PQIndexHash(const uint256& program);

/** Get the name of a txnouttype as a C string, or nullptr if unknown. */
const char* GetTxnOutputType(txnouttype t);

/**
 * Parse a scriptPubKey and identify script type for standard scripts. If
 * successful, returns script type and parsed pubkeys or hashes, depending on
 * the type. For example, for a P2SH script, vSolutionsRet will contain the
 * script hash, for P2PKH it will contain the key hash, etc.
 *
 * @param[in]   scriptPubKey   Script to parse
 * @param[out]  typeRet        The script type
 * @param[out]  vSolutionsRet  Vector of parsed pubkeys and hashes
 * @return                     True if script matches standard template
 */
bool Solver(const CScript& scriptPubKey, txnouttype& typeRet, txnouttype& scriptTypeRet, std::vector<std::vector<unsigned char> >& vSolutionsRet);

/**
 * Parse a standard scriptPubKey for the destination address. Assigns result to
 * the addressRet parameter and returns true if successful. For multisig
 * scripts, instead use ExtractDestinations. Currently only works for P2PK,
 * P2PKH, and P2SH scripts.
 */
bool ExtractDestination(const CScript& scriptPubKey, CTxDestination& addressRet);

/**
 * The same, for code whose result depends on when the output was created (consensus, asset database,
 * address index): with fAssetsV2 false the script is read the way it was before assets_v2, where a P2AH
 * base is a nonstandard hash lock (no destination), asset data after it is credited to bytes 3-22 as a key
 * hash, and typed null asset data is not recognised. The two argument form reads the script by its shape and
 * is for display, wallet and policy code.
 */
bool ExtractDestination(const CScript& scriptPubKey, CTxDestination& addressRet, bool fAssetsV2);

/**
 * Parse a standard scriptPubKey with one or more destination addresses. For
 * multisig scripts, this populates the addressRet vector with the pubkey IDs
 * and nRequiredRet with the n required to spend. For other destinations,
 * addressRet is populated with a single value and nRequiredRet is set to 1.
 * Returns true if successful. Currently does not extract address from
 * pay-to-witness scripts.
 */
bool ExtractDestinations(const CScript& scriptPubKey, txnouttype& typeRet, txnouttype& scriptType, std::vector<CTxDestination>& addressRet, int& nRequiredRet);

/**
 * Generate a Raven scriptPubKey for the given CTxDestination. Returns a P2PKH
 * script for a CKeyID destination, a P2SH script for a CScriptID, and an empty
 * script for CNoDestination.
 */
CScript GetScriptForDestination(const CTxDestination& dest);

/** Generate a P2PK script for the given pubkey. */
CScript GetScriptForRawPubKey(const CPubKey& pubkey);

/** Generate a multisig script. */
CScript GetScriptForMultisig(int nRequired, const std::vector<CPubKey>& keys);

/** Generate a script that contains an address used for qualifier, and restricted assets data transactions */
//! fTyped: is typed null asset data active (AreAssetsV2Deployed)? Script hashes and P2AH addresses only have the
//! typed form and give an empty script without it.
CScript GetScriptForNullAssetDataDestination(const CTxDestination &dest, bool fTyped = true);

/**
 * Typed null asset data: OP_RVN_ASSET <push: type (1 byte) || program> <push: CNullAssetTxData>.
 * Exactly one encoding exists per holder: key hashes keep the untyped form (type 1 is refused), and type 4 with a
 * 32 byte program is reserved for witness v2 (post-quantum) holders.
 */
enum class NullAssetDataDestType : uint8_t {
    P2SH = 2,
    P2AH = 3,
};

static const size_t NULL_ASSET_DATA_PAYLOAD_OFFSET_TYPED = 24;

/** Decode the holder from a typed null asset data script. False for any type that isn't in use. */
bool TypedNullAssetDataDestination(const CScript& scriptPubKey, CTxDestination& dest);

/**
 * Generate a pay-to-witness script for the given redeem script. If the redeem
 * script is P2PK or P2PKH, this returns a P2WPKH script, otherwise it returns a
 * P2WSH script.
 */
CScript GetScriptForWitness(const CScript& redeemscript);

/** RIP-25: Generate a witness v2 scriptPubKey for a PQ witness program (32 bytes) */
CScript GetScriptForWitnessV2PQ(const uint256& witnessProgram);

#endif // RAVEN_SCRIPT_STANDARD_H
