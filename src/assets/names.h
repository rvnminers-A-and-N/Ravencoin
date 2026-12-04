// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Names, phase 1 (no fork). A name is an ordinary asset LABEL.RVN (or a sub-asset LABEL.RVN/PART); it resolves to the
// address that holds its owner token LABEL.RVN!, or to the address in a name record carried by the transaction that
// created that owner-token output. The idea follows Avian's AIP-9 (MIT code, Avian Network developers); formats and rules
// here are our own, see docs/proposals/names.md.

#ifndef RAVENCOIN_ASSETS_NAMES_H
#define RAVENCOIN_ASSETS_NAMES_H

#include <amount.h>
#include <primitives/transaction.h>
#include <script/script.h>

#include <map>
#include <string>
#include <vector>

class CWallet;
class CBlockUndo;

namespace names {

/** Longest asset name, the suffix included (assets-v2-spec section 4). */
static const size_t MAX_NAME_ROOT_LENGTH = 30;
/** Bytes a record may use after OP_RETURN and its push (the relay limit of 83 minus OP_RETURN and a two-byte push). */
static const size_t MAX_RECORD_BYTES = 80;
/** Magic at the start of a record: "NMR" and the version. */
static const unsigned char RECORD_MAGIC[3] = {'N', 'M', 'R'};
static const unsigned char RECORD_VERSION = 1;
/** Record entry types. */
static const unsigned char RECORD_ADDR = 0x01;
static const unsigned char RECORD_XADDR = 0x02;
static const unsigned char RECORD_HASH = 0x03;
/** Most variants looked up when searching the chain for names that look alike. */
static const size_t MAX_CONFUSABLE_LOOKUPS = 512;
/** An owner token that moved fewer blocks ago than this gets a warning (the recommended confirmations, #1306). */
static const int RECENT_MOVE_BLOCKS = 60;

/** ".RVN" on Ravencoin, ".EVR" on Evrmore. */
std::string NameSuffix();

/** True if the text has the form of a name of this chain (any case), whether or not it is registered. */
bool LooksLikeName(const std::string& text);

/** Turns user input into the canonical name (upper case, no spaces around it). Accepts LABEL.RVN and
 *  LABEL.RVN/PART[/PART...]; the label and parts are A-Z 0-9 _ only (no "." inside, so PAY.BOB.RVN is not a name).
 *  On failure strError says why; text with characters from other scripts gets a hint of what it looks like. */
bool ParseName(const std::string& input, std::string& canonical, std::string& strError);

/** The root part, LABEL.RVN for LABEL.RVN/PART. */
std::string NameRoot(const std::string& canonical);

/** Owner token of a name (NAME!). */
std::string OwnerTokenOf(const std::string& canonical);

/** True if this owner-token asset name (ending in "!") belongs to a name. */
bool IsNameOwnerToken(const std::string& assetName);

/** If the text holds characters outside ASCII that look like ASCII letters or digits (Cyrillic, Greek, full width),
 *  returns the ASCII text it looks like and sets nForeign; otherwise returns "" . */
std::string AsciiLookalike(const std::string& utf8, int& nForeign);

/** Skeleton for comparing names that look alike: 0->O, 1 and L->I, 5->S, 2->Z, 8->B, 6->G, RN->M, VV->W. */
std::string Skeleton(const std::string& text);

/** All other labels with the same skeleton as `label` that are valid name labels, at most nMax. */
std::vector<std::string> ConfusableVariants(const std::string& label, size_t nMax, bool& fTruncated);

/** True if the two canonical names are different but look alike. */
bool AreConfusable(const std::string& a, const std::string& b);

struct NameRecord {
    bool fHasAddress = false;
    std::string address;                        // an address of this chain
    std::map<std::string, std::string> xaddr;   // CHAIN -> address on that chain (BTC, SIS, ...)
    std::string hash;                           // IPFS CIDv0 (Qm...) of a longer record, or a txid
    bool fHashIsTxid = false;
    std::vector<int> unknownTypes;              // entry types this version does not know (ignored)

    bool IsEmpty() const { return !fHasAddress && xaddr.empty() && hash.empty(); }
};

/** Record bytes (magic, version, entries), at most MAX_RECORD_BYTES. */
bool EncodeRecord(const NameRecord& record, std::vector<unsigned char>& data, std::string& strError);
bool DecodeRecord(const std::vector<unsigned char>& data, NameRecord& record, std::string& strError);
/** OP_RETURN <record> */
bool RecordScript(const NameRecord& record, CScript& script, std::string& strError);
/** True and the payload if the script is an OP_RETURN whose single push starts with the record magic. */
bool IsRecordScript(const CScript& script, std::vector<unsigned char>& data);

/** Record states, as the RPCs show them. */
enum class RecordStatus {
    NONE,              // the transaction that made the owner-token output has no record
    VALID,             // record counted
    NOT_SELF_MOVE,     // the owner token came from another address (or was issued): a record there doesn't count
    AMBIGUOUS,         // several records or several name owner tokens in that transaction
    BAD_FORMAT,        // record does not decode
    UNVERIFIABLE,      // block or undo data not on disk (pruned)
    NEEDS_INDEX,       // the owner-token output is not known here: needs -addressindex (or the wallet holding it)
};
std::string RecordStatusString(RecordStatus status);

/** Reads the record carried by transaction `tx` (index nTx in its block, undo data of the block given) for the
 *  owner-token output nOut of `ownerToken`. Pure: used by the resolver and the unit tests. */
RecordStatus RecordFromTransaction(const CTransaction& tx, unsigned int nOut, const std::string& ownerToken,
                                   const std::vector<CTxOut>* pvPrevOuts, NameRecord& record, std::string& strDetail);

struct NameResolution {
    std::string name;            // canonical
    std::string ownerToken;      // NAME!
    bool fExists = false;        // asset and owner token registered
    std::string holder;          // address holding the owner token ("" if not found)
    std::string address;         // what the name resolves to
    std::string source;          // "record" or "owner"
    RecordStatus recordStatus = RecordStatus::NONE;
    std::string recordDetail;
    NameRecord record;
    COutPoint ownerOutpoint;
    int nOwnerHeight = -1;       // block of the owner-token output
    int nConfirmations = 0;
    bool fMempoolMove = false;   // an unconfirmed transaction spends the owner token
    bool fMine = false;          // the calling wallet holds the owner token
    bool fReissuable = false;
    bool fHasIpfs = false;
    std::string ipfsHash;        // the asset's own hash field
    std::vector<std::string> confusables;  // registered names that look alike
    bool fConfusablesTruncated = false;
    std::vector<std::string> warnings;
};

/** Resolves a name against the current chain state. Takes cs_main (and the wallet lock when pwallet is given).
 *  Errors: nCode is an RPC error code (-5 not a name / not registered, -1 an index is needed). */
bool ResolveName(const std::string& input, CWallet* pwallet, NameResolution& res, int& nCode, std::string& strError);

/** Registered names that look like `canonical` (checks the label and the last part). */
std::vector<std::string> FindConfusableNames(const std::string& canonical, bool& fTruncated);

/** For calls that send: if `to` is a name, resolve it; the send goes ahead only if `expected` is the address it resolves
 *  to now. `to` that is not a name is returned unchanged. On refusal nCode/strError say what the name resolves to. */
bool ResolveSendTarget(const std::string& to, const std::string& expected, CWallet* pwallet, std::string& addressOut,
                       std::string& nameOut, int& nCode, std::string& strError);

} // namespace names

#endif // RAVENCOIN_ASSETS_NAMES_H
