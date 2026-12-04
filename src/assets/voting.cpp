// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/voting.h"

#include "arith_uint256.h"
#include "assets/assets.h"
#include "assets/restricteddb.h"
#include "base58.h"
#include "chain.h"
#include "chainparams.h"
#include "coins.h"
#include "crypto/common.h"
#include "crypto/sha256.h"
#include "hash.h"
#include "pubkey.h"
#include "txdb.h"
#include "undo.h"
#include "util.h"
#include "utilstrencodings.h"
#include "validation.h"

#include <list>

#include <boost/thread.hpp>

namespace voting {

const std::string VOTE_CANCELLED = "Cancelled";

namespace {

const unsigned char PAYLOAD_MAGIC[2] = {'A', 'V'};

/** The asset marker and opcode of this chain */
const unsigned char ASSET_MARKER[3] = {RVN_R, RVN_V, RVN_N};
const unsigned char ASSET_OPCODE = OP_RVN_ASSET;
/** Whether an asset may sit on a 23 byte pay-to-script-hash script in a block without assets_v2 */
const bool ASSETS_ON_SCRIPT_HASH = false;
/** The records of assets_v2: issue and update, with a version byte */
const unsigned char ASSET_ISSUE_V2 = 0x51;  // Q
const unsigned char ASSET_UPDATE_V2 = 0x52; // R
const unsigned char ASSET_RECORD_VERSION = 2;

bool IsKeyHashBase(const CScript& script)
{
    return script.size() >= 25 && script[0] == OP_DUP && script[1] == OP_HASH160 && script[2] == 0x14 &&
           script[23] == OP_EQUALVERIFY && script[24] == OP_CHECKSIG;
}

/** The 25 bytes of a token-controlled (P2AH) script: OP_DUP OP_HASH160 <20> OP_EQUAL OP_NIP */
bool IsAuthBase(const CScript& script)
{
    return script.size() >= 25 && script[0] == OP_DUP && script[1] == OP_HASH160 && script[2] == 0x14 &&
           script[23] == OP_EQUAL && script[24] == OP_NIP;
}

bool IsScriptHashBase(const CScript& script)
{
    return script.size() >= 23 && script[0] == OP_HASH160 && script[1] == 0x14 && script[22] == OP_EQUAL;
}

uint160 HashAt(const CScript& script, int nOffset)
{
    return uint160(std::vector<unsigned char>(script.begin() + nOffset, script.begin() + nOffset + 20));
}

/** Where the marker starts, 0 if the script has no asset after nBase bytes. */
size_t FindAssetMarker(const CScript& script, size_t nBase)
{
    if (script.size() < nBase + 7 || script[nBase] != ASSET_OPCODE)
        return 0;
    // One byte of push opcode, or two once the data is longer than 75 bytes
    for (size_t nStart : {nBase + 2, nBase + 3}) {
        if (std::equal(ASSET_MARKER, ASSET_MARKER + 3, script.begin() + nStart))
            return nStart;
    }
    return 0;
}

/** A DER signature followed by one byte of hash type, see BIP66 */
bool LooksLikeSignature(const std::vector<unsigned char>& sig)
{
    if (sig.size() < 9 || sig.size() > 73) return false;
    if (sig[0] != 0x30 || sig[1] != sig.size() - 3) return false;
    unsigned int lenR = sig[3];
    if (5 + lenR >= sig.size()) return false;
    unsigned int lenS = sig[5 + lenR];
    if ((size_t)(lenR + lenS + 7) != sig.size()) return false;
    if (sig[2] != 0x02 || lenR == 0 || (sig[4] & 0x80)) return false;
    if (lenR > 1 && sig[4] == 0x00 && !(sig[5] & 0x80)) return false;
    if (sig[lenR + 4] != 0x02 || lenS == 0 || (sig[lenR + 6] & 0x80)) return false;
    if (lenS > 1 && sig[lenR + 6] == 0x00 && !(sig[lenR + 7] & 0x80)) return false;
    return true;
}

bool PayloadStart(const std::vector<unsigned char>& payload, unsigned char nType, std::string& strError)
{
    if (payload.size() < 4 || payload[0] != PAYLOAD_MAGIC[0] || payload[1] != PAYLOAD_MAGIC[1]) {
        strError = "not-a-vote-payload";
        return false;
    }
    if (payload[2] < PAYLOAD_VERSION || payload[2] > MAX_PAYLOAD_VERSION) {
        strError = "unknown-version";
        return false;
    }
    if (payload[3] != nType) {
        strError = "wrong-type";
        return false;
    }
    return true;
}

/** nPart / nWhole >= nBasisPoints / 10000, without rounding or overflow */
bool ReachesShare(CAmount nPart, CAmount nWhole, uint16_t nBasisPoints)
{
    return arith_uint256((uint64_t)nPart) * (uint32_t)BASIS_POINTS >= arith_uint256((uint64_t)nWhole) * (uint32_t)nBasisPoints;
}

} // namespace

std::string Holder::ToString() const
{
    if (type == KEY)
        return EncodeDestination(CKeyID(hash));
    if (type == SCRIPT)
        return EncodeDestination(CScriptID(hash));
    if (type == AUTH)
        return EncodeDestination(CAssetAuthID(hash));
    return "unknown";
}

bool Holder::FromAddress(const std::string& strAddress, Holder& holder)
{
    CTxDestination dest = DecodeDestination(strAddress);
    if (const CKeyID* keyid = boost::get<CKeyID>(&dest)) {
        holder = Holder(KEY, *keyid);
        return true;
    }
    if (const CScriptID* scriptid = boost::get<CScriptID>(&dest)) {
        holder = Holder(SCRIPT, *scriptid);
        return true;
    }
    if (const CAssetAuthID* authid = boost::get<CAssetAuthID>(&dest)) {
        holder = Holder(AUTH, *authid);
        return true;
    }
    return false;
}

bool IsVotableAsset(const std::string& strAsset)
{
    AssetType type;
    if (!strAsset.empty() && strAsset.back() == '#') {
        // Every unique asset of one root or sub asset
        return IsAssetNameValid(strAsset.substr(0, strAsset.size() - 1), type) && (type == AssetType::ROOT || type == AssetType::SUB);
    }
    if (!IsAssetNameValid(strAsset, type))
        return false;
    return type == AssetType::ROOT || type == AssetType::SUB || type == AssetType::RESTRICTED ||
           type == AssetType::QUALIFIER || type == AssetType::SUB_QUALIFIER;
}

bool MatchesAsset(const std::string& strVoteAsset, const std::string& strName)
{
    if (!strVoteAsset.empty() && strVoteAsset.back() == '#')
        return strName.size() > strVoteAsset.size() && strName.compare(0, strVoteAsset.size(), strVoteAsset) == 0;
    return strVoteAsset == strName;
}

std::string GetOwnerToken(const std::string& strAsset)
{
    if (strAsset.empty() || strAsset[0] == '#')
        return std::string(); // qualifiers have no owner token
    std::string strOwner = strAsset;
    if (strOwner.back() == '#')
        strOwner.pop_back();
    if (strOwner[0] == '$')
        strOwner = strOwner.substr(1);
    return strOwner + OWNER_TAG;
}

bool Proposal::IsValid(std::string& strError) const
{
    if (nOptions < 2 || nOptions > 16)
        strError = "bad-option-count";
    else if (nSnapshotHeight < 1 || nSnapshotHeight > 0x7fffffff || nEndHeight > 0x7fffffff || nEndHeight <= nSnapshotHeight)
        strError = "bad-heights";
    else if (nQuorum > BASIS_POINTS || nThreshold > BASIS_POINTS)
        strError = "bad-share";
    else if (vchDocHash.size() != 32)
        strError = "bad-document-hash";
    else if (!IsVotableAsset(strAsset) || PROPOSAL_HEADER_SIZE + strAsset.size() > MAX_PAYLOAD_SIZE)
        strError = "bad-asset-name";
    else
        return true;
    return false;
}

bool Proposal::IsChoiceValid(uint16_t nChoice) const
{
    if (IsAbstain(nChoice))
        return true;
    if (fApproval)
        return ((uint32_t)nChoice >> nOptions) == 0;
    return nChoice < nOptions;
}

bool Proposal::Approves(uint16_t nChoice, int nOption) const
{
    if (IsAbstain(nChoice))
        return false;
    return fApproval ? ((nChoice >> nOption) & 1) != 0 : nChoice == nOption;
}

std::vector<unsigned char> EncodeProposal(const Proposal& proposal)
{
    std::vector<unsigned char> payload(PROPOSAL_HEADER_SIZE);
    payload[0] = PAYLOAD_MAGIC[0];
    payload[1] = PAYLOAD_MAGIC[1];
    payload[2] = proposal.nVersion;
    payload[3] = TYPE_PROPOSAL;
    payload[4] = ((proposal.nOptions - 1) & 0x0f) | (proposal.fApproval ? 0x10 : 0) | (proposal.fSignedBallots ? 0x20 : 0);
    WriteLE32(&payload[5], proposal.nSnapshotHeight);
    WriteLE32(&payload[9], proposal.nEndHeight);
    WriteLE16(&payload[13], proposal.nQuorum);
    WriteLE16(&payload[15], proposal.nThreshold);
    std::copy(proposal.vchDocHash.begin(), proposal.vchDocHash.end(), payload.begin() + 17);
    payload.insert(payload.end(), proposal.strAsset.begin(), proposal.strAsset.end());
    return payload;
}

std::vector<unsigned char> EncodeBallot(const Ballot& ballot)
{
    std::vector<unsigned char> payload(BALLOT_SIZE);
    payload[0] = PAYLOAD_MAGIC[0];
    payload[1] = PAYLOAD_MAGIC[1];
    payload[2] = ballot.nVersion;
    payload[3] = TYPE_BALLOT;
    std::copy(ballot.proposal.begin(), ballot.proposal.end(), payload.begin() + 4);
    std::copy(ballot.vchSnapshot.begin(), ballot.vchSnapshot.end(), payload.begin() + 36);
    WriteLE16(&payload[44], ballot.nChoice);
    return payload;
}

bool DecodeProposal(const std::vector<unsigned char>& payload, Proposal& proposal, std::string& strError)
{
    if (!PayloadStart(payload, TYPE_PROPOSAL, strError))
        return false;
    if (payload.size() <= PROPOSAL_HEADER_SIZE || payload.size() > MAX_PAYLOAD_SIZE) {
        strError = "bad-size";
        return false;
    }
    if (payload[4] & 0xc0) {
        strError = "unknown-flags";
        return false;
    }
    proposal.nVersion = payload[2];
    proposal.nOptions = (payload[4] & 0x0f) + 1;
    proposal.fApproval = (payload[4] & 0x10) != 0;
    proposal.fSignedBallots = (payload[4] & 0x20) != 0;
    proposal.nSnapshotHeight = ReadLE32(&payload[5]);
    proposal.nEndHeight = ReadLE32(&payload[9]);
    proposal.nQuorum = ReadLE16(&payload[13]);
    proposal.nThreshold = ReadLE16(&payload[15]);
    proposal.vchDocHash.assign(payload.begin() + 17, payload.begin() + 49);
    proposal.strAsset.assign(payload.begin() + PROPOSAL_HEADER_SIZE, payload.end());
    return proposal.IsValid(strError);
}

bool DecodeBallot(const std::vector<unsigned char>& payload, Ballot& ballot, std::string& strError)
{
    if (!PayloadStart(payload, TYPE_BALLOT, strError))
        return false;
    if (payload.size() != BALLOT_SIZE) {
        strError = "bad-size";
        return false;
    }
    ballot.nVersion = payload[2];
    std::copy(payload.begin() + 4, payload.begin() + 36, ballot.proposal.begin());
    ballot.vchSnapshot.assign(payload.begin() + 36, payload.begin() + 44);
    ballot.nChoice = ReadLE16(&payload[44]);
    return true;
}

CScript GetVoteScript(const std::vector<unsigned char>& payload)
{
    return CScript() << OP_RETURN << payload;
}

bool GetVotePayload(const CScript& script, std::vector<unsigned char>& payload)
{
    if (script.size() < 6 || script[0] != OP_RETURN)
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype opcode;
    if (!script.GetOp(pc, opcode, payload) || pc != script.end())
        return false;
    if (payload.size() < 4 || payload.size() > MAX_PAYLOAD_SIZE || payload[0] != PAYLOAD_MAGIC[0] || payload[1] != PAYLOAD_MAGIC[1])
        return false;
    return GetVoteScript(payload) == script;
}

std::vector<unsigned char> SnapshotTag(const uint256& hashBlock)
{
    return std::vector<unsigned char>(hashBlock.begin(), hashBlock.begin() + 8);
}

Holder GetScriptHolder(const CScript& script, bool fAssetsV2, unsigned char nVersion)
{
    // Token-controlled: only an output made with assets_v2 is one, and only a vote of version 2 knows the holder
    if (nVersion >= PAYLOAD_VERSION_TOKEN_CONTROLLED && fAssetsV2 && IsAuthBase(script) && (script.size() == 25 || FindAssetMarker(script, 25)))
        return Holder(Holder::AUTH, HashAt(script, 3));
    if (IsKeyHashBase(script) && (script.size() == 25 || FindAssetMarker(script, 25)))
        return Holder(Holder::KEY, HashAt(script, 3));
    if (IsScriptHashBase(script) && (script.size() == 23 || ((ASSETS_ON_SCRIPT_HASH || fAssetsV2) && FindAssetMarker(script, 23))))
        return Holder(Holder::SCRIPT, HashAt(script, 2));
    return Holder();
}

bool GetAssetFromScript(const CScript& script, bool fAssetsV2, unsigned char nVersion, Holder& holder, std::string& strName, CAmount& nAmount)
{
    size_t nMarker = 0;
    if ((ASSETS_ON_SCRIPT_HASH || fAssetsV2) && IsScriptHashBase(script))
        nMarker = FindAssetMarker(script, 23);
    if (!nMarker)
        nMarker = FindAssetMarker(script, 25);
    if (!nMarker)
        return false;
    if (script.size() <= nMarker + 4)
        return false;

    // Issue, transfer, reissue and owner data all start with the name, and all but owner data go on with the amount
    const unsigned char chType = script[nMarker + 3];
    size_t nData = nMarker + 4;
    if (fAssetsV2 && (chType == ASSET_ISSUE_V2 || chType == ASSET_UPDATE_V2)) {
        // Version, the operation of an update, flags; then name and amount as in the other records
        const size_t nHeader = chType == ASSET_ISSUE_V2 ? 2 : 3;
        if (script.size() <= nData + nHeader || script[nData] != ASSET_RECORD_VERSION)
            return false;
        nData += nHeader;
    } else if (chType != RVN_Q && chType != RVN_T && chType != RVN_R && chType != RVN_O) {
        return false;
    }
    try {
        CDataStream ss(std::vector<unsigned char>(script.begin() + nData, script.end()), SER_NETWORK, PROTOCOL_VERSION);
        ss >> strName;
        if (chType == RVN_O)
            nAmount = OWNER_ASSET_AMOUNT;
        else
            ss >> nAmount;
    } catch (const std::exception&) {
        return false;
    }
    if (nAmount < 0 || nAmount > MAX_MONEY)
        return false;
    holder = GetScriptHolder(script, fAssetsV2, nVersion);
    return true;
}

bool IsInputSignedAll(const CTxIn& txin)
{
    std::vector<std::vector<unsigned char> > vPushes;
    CScript::const_iterator pc = txin.scriptSig.begin();
    while (pc < txin.scriptSig.end()) {
        opcodetype opcode;
        std::vector<unsigned char> vch;
        if (!txin.scriptSig.GetOp(pc, opcode, vch) || opcode > OP_16)
            return false;
        vPushes.push_back(vch);
    }
    vPushes.insert(vPushes.end(), txin.scriptWitness.stack.begin(), txin.scriptWitness.stack.end());

    bool fSigned = false;
    for (const auto& vch : vPushes) {
        if (!LooksLikeSignature(vch))
            continue;
        if (vch.back() != 0x01) // SIGHASH_ALL alone
            return false;
        fSigned = true;
    }
    return fSigned;
}

std::set<Holder> GetSigningHolders(const CTransaction& tx, const std::vector<SpentOutput>& prevouts, unsigned char nVersion)
{
    std::set<Holder> holders;
    for (size_t i = 0; i < tx.vin.size() && i < prevouts.size(); i++) {
        Holder holder = GetScriptHolder(prevouts[i].out.scriptPubKey, prevouts[i].fAssetsV2, nVersion);
        // A token-controlled input has no signature. It is in a block only if enough of its tokens move in the
        // transaction, and then every signature of the transaction is ALL.
        if (holder.type == Holder::AUTH || (holder.type != Holder::OTHER && IsInputSignedAll(tx.vin[i])))
            holders.insert(holder);
    }
    return holders;
}

std::string GetBallotMessage(const uint256& proposal, const uint256& hashSnapshot, const std::string& strAddress, uint16_t nChoice, uint32_t nSequence)
{
    return strprintf("AssetVote1 %s %s %s %u %u", proposal.GetHex(), hashSnapshot.GetHex(), strAddress, nChoice, nSequence);
}

uint256 GetMessageHash(const std::string& strMessage)
{
    CHashWriter ss(SER_GETHASH, 0);
    ss << strMessageMagic;
    ss << strMessage;
    return ss.GetHash();
}

bool RecoverSigner(const std::string& strMessage, const std::string& strSignature, CKeyID& keyid)
{
    bool fInvalid = false;
    std::vector<unsigned char> vchSig = DecodeBase64(strSignature.c_str(), &fInvalid);
    CPubKey pubkey;
    if (fInvalid || vchSig.size() != 65 || !pubkey.RecoverCompact(GetMessageHash(strMessage), vchSig))
        return false;
    keyid = pubkey.GetID();
    return true;
}

bool VerifySignedBallot(const SignedBallot& ballot, const uint256& proposal, const uint256& hashSnapshot, Holder& holder, std::string& strError)
{
    if (!Holder::FromAddress(ballot.strAddress, holder) || holder.type == Holder::AUTH) {
        // A token-controlled address has no key to sign a message with
        strError = "bad-address";
        return false;
    }
    if (ballot.vSignatures.empty() || ballot.vSignatures.size() > 64) {
        strError = "bad-signature-count";
        return false;
    }
    const std::string strMessage = GetBallotMessage(proposal, hashSnapshot, ballot.strAddress, ballot.nChoice, ballot.nSequence);

    // Signatures that don't recover to a needed key are passed over, so that
    // nobody can spoil a ballot by adding one to it
    std::set<CKeyID> signers;
    for (const std::string& strSignature : ballot.vSignatures) {
        CKeyID keyid;
        if (RecoverSigner(strMessage, strSignature, keyid))
            signers.insert(keyid);
    }

    if (holder.type == Holder::KEY) {
        if (!signers.count(CKeyID(holder.hash))) {
            strError = "bad-signature";
            return false;
        }
        return true;
    }

    CScript redeemScript(ballot.vchRedeemScript.begin(), ballot.vchRedeemScript.end());
    if (redeemScript.empty() || uint160(CScriptID(redeemScript)) != holder.hash) {
        strError = "bad-redeem-script";
        return false;
    }
    txnouttype type, scriptType;
    std::vector<std::vector<unsigned char> > vSolutions;
    if (!Solver(redeemScript, type, scriptType, vSolutions) || type != TX_MULTISIG) {
        strError = "redeem-script-not-multisig";
        return false;
    }
    int nRequired = vSolutions.front()[0];
    int nFound = 0;
    for (size_t i = 1; i + 1 < vSolutions.size(); i++) {
        if (signers.erase(CPubKey(vSolutions[i]).GetID()))
            nFound++;
    }
    if (nFound < nRequired) {
        strError = "not-enough-signatures";
        return false;
    }
    return true;
}

std::vector<SignedBallot> MergeSignedBallots(const std::vector<SignedBallot>& ballots)
{
    std::map<std::tuple<std::string, uint32_t, uint16_t>, SignedBallot> mapBallots;
    for (const SignedBallot& ballot : ballots) {
        auto key = std::make_tuple(ballot.strAddress, ballot.nSequence, ballot.nChoice);
        auto it = mapBallots.find(key);
        if (it == mapBallots.end()) {
            mapBallots.emplace(key, ballot);
            continue;
        }
        it->second.vSignatures.insert(it->second.vSignatures.end(), ballot.vSignatures.begin(), ballot.vSignatures.end());
        // Only a script that hashes to the address is of any use
        Holder holder;
        if (Holder::FromAddress(ballot.strAddress, holder) && Hash160(ballot.vchRedeemScript) == holder.hash)
            it->second.vchRedeemScript = ballot.vchRedeemScript;
    }
    std::vector<SignedBallot> result;
    for (auto& item : mapBallots) {
        auto& sigs = item.second.vSignatures;
        std::set<std::string> seen;
        std::vector<std::string> unique;
        for (const auto& sig : sigs) {
            if (seen.insert(sig).second)
                unique.push_back(sig);
        }
        sigs = unique;
        result.push_back(item.second);
    }
    return result;
}

bool GetFreezeFromScript(const CScript& script, bool fAssetsV2, FreezeChange& change)
{
    size_t nData;
    if (script.IsNullAssetTxDataScript()) {
        change.holder = Holder(Holder::KEY, HashAt(script, 2));
        nData = 23;
    } else if (fAssetsV2 && script.size() > 24 && script[0] == ASSET_OPCODE && script[1] == 0x15 && (script[2] == 0x02 || script[2] == 0x03)) {
        // The typed forms of assets_v2: a type byte in front of the hash, 02 script hash, 03 token-controlled
        change.holder = Holder(script[2] == 0x02 ? Holder::SCRIPT : Holder::AUTH, HashAt(script, 3));
        nData = 24;
    } else if (script.IsNullGlobalRestrictionAssetTxDataScript()) {
        change.holder = Holder();
        nData = 4;
    } else {
        return false;
    }
    int8_t nFlag;
    try {
        CDataStream ss(std::vector<unsigned char>(script.begin() + nData, script.end()), SER_NETWORK, PROTOCOL_VERSION);
        ss >> change.strAsset >> nFlag;
    } catch (const std::exception&) {
        return false;
    }
    if ((nFlag != 0 && nFlag != 1) || change.strAsset.compare(0, 1, "$") != 0)
        return false;
    change.fFreeze = nFlag == 1;
    return true;
}

bool FreezeState::UndoBlock(const std::vector<FreezeChange>& changes, std::string& strError)
{
    std::map<Holder, bool> mapChanges;
    for (const FreezeChange& change : changes) {
        const bool fState = change.holder.type == Holder::OTHER ? fGlobal : holders.count(change.holder) != 0;
        auto it = mapChanges.emplace(change.holder, change.fFreeze).first;
        if (it->second != change.fFreeze || fState != change.fFreeze) {
            strError = "Inconsistent chain data, a freeze does not fit the state after its block";
            return false;
        }
    }
    for (const auto& item : mapChanges) {
        if (item.first.type == Holder::OTHER)
            fGlobal = !item.second;
        else if (item.second)
            holders.erase(item.first);
        else
            holders.insert(item.first);
    }
    return true;
}

bool Snapshot::IsEligible(const Holder& holder) const
{
    return holder.type != Holder::OTHER && !IsFrozen(holder) && !GetParams().IsBurnAddress(holder.ToString());
}

bool Snapshot::HasFrozen(const Holder& holder) const
{
    return holder.type != Holder::OTHER && IsFrozen(holder) && holders.count(holder) && !GetParams().IsBurnAddress(holder.ToString());
}

void Snapshot::Finish()
{
    nTotal = 0;
    nEligible = 0;
    nFrozen = 0;
    for (auto it = holders.begin(); it != holders.end();) {
        if (it->second == 0) {
            it = holders.erase(it);
            continue;
        }
        nTotal += it->second;
        if (IsEligible(it->first))
            nEligible += it->second;
        else if (HasFrozen(it->first))
            nFrozen += it->second;
        ++it;
    }
}

CAmount Snapshot::GetWeight(const Holder& holder) const
{
    auto it = holders.find(holder);
    return it == holders.end() || !IsEligible(holder) ? 0 : it->second;
}

std::vector<unsigned char> Snapshot::GetHash() const
{
    std::map<std::string, CAmount> sorted;
    for (const auto& item : holders) {
        if (IsEligible(item.first))
            sorted[item.first.ToString()] = item.second;
    }
    CSHA256 sha;
    for (const auto& item : sorted) {
        std::string strLine = strprintf("%s %d\n", item.first, item.second);
        sha.Write((const unsigned char*)strLine.data(), strLine.size());
    }
    std::vector<unsigned char> hash(CSHA256::OUTPUT_SIZE);
    sha.Finalize(hash.data());
    return hash;
}

namespace {

/** One asset output that counts for the vote */
bool GetVotingOutput(const std::string& strAsset, const CTxOut& txout, int nHeight, bool fAssetsV2, unsigned char nVersion, Holder& holder, CAmount& nAmount)
{
    // Scripts from before assets existed are no assets, whatever they look like
    if (nHeight < GetParams().GetAssetActivationHeight())
        return false;
    std::string strName;
    return GetAssetFromScript(txout.scriptPubKey, fAssetsV2, nVersion, holder, strName, nAmount) && MatchesAsset(strAsset, strName);
}

bool ReadBlockAndUndo(const CBlockIndex* pindex, CBlock& block, CBlockUndo& undo, std::string& strError)
{
    if (!ReadBlockFromDisk(block, pindex, GetParams().GetConsensus()) || !ReadBlockUndoFromDisk(undo, pindex) ||
        (pindex->pprev && undo.vtxundo.size() + 1 != block.vtx.size())) {
        strError = strprintf("Block %d is not available (pruned, or a damaged file)", pindex->nHeight);
        return false;
    }
    return true;
}

bool HaveBlockAndUndo(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    return (pindex->nStatus & BLOCK_HAVE_DATA) && (pindex->pprev == nullptr || (pindex->nStatus & BLOCK_HAVE_UNDO));
}

/** The blocks of the active chain in a range of heights, all of them on disk */
bool GetActiveBlocks(int nFrom, int nTo, std::vector<const CBlockIndex*>& blocks, std::string& strError)
{
    LOCK(cs_main);
    for (int nHeight = std::max(nFrom, 0); nHeight <= nTo && nHeight <= chainActive.Height(); nHeight++) {
        if (!HaveBlockAndUndo(chainActive[nHeight])) {
            strError = strprintf("Block %d is not available (pruned)", nHeight);
            return false;
        }
        blocks.push_back(chainActive[nHeight]);
    }
    return true;
}

/** The outputs a transaction spent. nAssetsV2Height: GetAssetsV2Height() of the parent of its block. */
std::vector<SpentOutput> GetPrevouts(const CTxUndo& undo, int nAssetsV2Height)
{
    std::vector<SpentOutput> prevouts;
    for (const Coin& coin : undo.vprevout)
        prevouts.push_back(SpentOutput(coin.out, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height)));
    return prevouts;
}

/**
 * Whether a transaction moved the owner token of the asset, with signatures over all of it. In version 2 also from
 * a token-controlled address: that input is spent only with its tokens.
 */
bool IsOfficial(const std::string& strAsset, unsigned char nVersion, const CTransaction& tx, const std::vector<SpentOutput>& prevouts)
{
    const std::string strOwner = GetOwnerToken(strAsset);
    if (strOwner.empty())
        return false;
    for (size_t i = 0; i < tx.vin.size() && i < prevouts.size(); i++) {
        Holder holder;
        std::string strName;
        CAmount nAmount;
        if (GetAssetFromScript(prevouts[i].out.scriptPubKey, prevouts[i].fAssetsV2, nVersion, holder, strName, nAmount) && strName == strOwner &&
            (holder.type == Holder::AUTH || IsInputSignedAll(tx.vin[i])))
            return true;
    }
    return false;
}

/** The proposal a transaction makes: its first valid proposal output of a version that counts in its block */
bool GetProposalFromTx(const CTransaction& tx, const CBlockIndex* pindexPrev, Proposal& proposal)
{
    for (const CTxOut& txout : tx.vout) {
        std::vector<unsigned char> payload;
        std::string strError;
        if (GetVotePayload(txout.scriptPubKey, payload) && DecodeProposal(payload, proposal, strError) && IsVersionActive(proposal.nVersion, pindexPrev))
            return true;
    }
    return false;
}

/** Reports progress when it changes */
class Progress
{
public:
    explicit Progress(const VoteProgress& progressIn, std::string& strErrorIn) : progress(progressIn), strError(strErrorIn), nLast(-1) {}

    /** False, and an error, if the work has to stop */
    bool Report(int nPercent)
    {
        boost::this_thread::interruption_point();
        if (!progress)
            return true;
        const bool fGoOn = progress(std::max(nLast, nPercent));
        nLast = std::max(nLast, nPercent);
        if (!fGoOn)
            strError = VOTE_CANCELLED;
        return fGoOn;
    }
    bool Report(size_t nDone, size_t nAll, int nFrom, int nTo) { return Report(nFrom + (nAll ? (int)((uint64_t)(nTo - nFrom) * nDone / nAll) : 0)); }

private:
    const VoteProgress& progress;
    std::string& strError;
    int nLast;
};

void FindProposalsInBlock(const CBlockIndex* pindex, const CBlock& block, const CBlockUndo& undo, std::vector<ProposalRecord>& records)
{
    const int nAssetsV2Height = GetAssetsV2Height(pindex->pprev);
    for (size_t i = 1; i < block.vtx.size(); i++) {
        ProposalRecord record;
        if (!GetProposalFromTx(*block.vtx[i], pindex->pprev, record.proposal))
            continue;
        record.txid = block.vtx[i]->GetHash();
        record.nHeight = pindex->nHeight;
        record.hashBlock = pindex->GetBlockHash();
        record.fOfficial = IsOfficial(record.proposal.strAsset, record.proposal.nVersion, *block.vtx[i], GetPrevouts(undo.vtxundo[i - 1], nAssetsV2Height));
        records.push_back(record);
    }
}

} // namespace

unsigned char GetDefaultVersion()
{
    LOCK(cs_main);
    return IsVersionActive(PAYLOAD_VERSION_TOKEN_CONTROLLED, chainActive.Tip()) ? PAYLOAD_VERSION_TOKEN_CONTROLLED : PAYLOAD_VERSION;
}

bool IsVersionActive(unsigned char nVersion, const CBlockIndex* pindexPrev)
{
    if (nVersion < PAYLOAD_VERSION || nVersion > MAX_PAYLOAD_VERSION)
        return false;
    // Version 2 is about what assets_v2 brings
    return nVersion < PAYLOAD_VERSION_TOKEN_CONTROLLED || GetAssetsV2Height(pindexPrev) >= 0;
}

bool ComputeSnapshot(const std::string& strAsset, const CBlockIndex* pindex, unsigned char nVersion, Snapshot& snapshot, std::string& strError, const VoteProgress& progress)
{
    Progress report(progress, strError);
    snapshot = Snapshot();
    snapshot.nVersion = nVersion;
    snapshot.nHeight = pindex->nHeight;
    snapshot.hashBlock = pindex->GetBlockHash();

    // The cursor reads a fixed state of the database, so the chain may move on
    // once the list of blocks to undo is known
    std::unique_ptr<CCoinsViewCursor> pcursor;
    std::vector<const CBlockIndex*> undoBlocks;
    const bool fRestricted = strAsset[0] == '$';
    // What a coin is depends on whether its block had assets_v2. One height for the whole chain of the cursor.
    int nAssetsV2Height = -1;
    {
        LOCK(cs_main);
        FlushStateToDisk();
        pcursor.reset(pcoinsdbview->Cursor());
        auto it = mapBlockIndex.find(pcursor->GetBestBlock());
        if (it == mapBlockIndex.end() || it->second->GetAncestor(pindex->nHeight) != pindex) {
            strError = "The snapshot block is not in the active chain";
            return false;
        }
        nAssetsV2Height = GetAssetsV2Height(it->second);
        for (const CBlockIndex* p = it->second; p != pindex; p = p->pprev) {
            if (!HaveBlockAndUndo(p)) {
                strError = strprintf("Block %d is not available (pruned)", p->nHeight);
                return false;
            }
            undoBlocks.push_back(p);
        }
        if (fRestricted) {
            // Every node keeps the present freezes, and just flushed them with the rest
            std::set<std::string> addresses;
            if (!prestricteddb || !prestricteddb->GetRestrictedAddresses(strAsset, addresses)) {
                strError = "Unable to read the frozen addresses";
                return false;
            }
            for (const std::string& strAddress : addresses) {
                Holder frozen;
                if (Holder::FromAddress(strAddress, frozen))
                    snapshot.freezes.holders.insert(frozen);
            }
            snapshot.freezes.fGlobal = prestricteddb->ReadGlobalRestriction(strAsset);
        }
    }

    Holder holder;
    CAmount nAmount;
    const int nUndoFrom = undoBlocks.empty() ? 100 : 60;
    for (unsigned int n = 0; pcursor->Valid(); pcursor->Next(), n++) {
        boost::this_thread::interruption_point();
        COutPoint out;
        if (n % 8192 == 0 && pcursor->GetKey(out)) {
            // The coins are sorted by the bytes of the txid
            const unsigned int nPlace = 0x100 * *out.hash.begin() + *(out.hash.begin() + 1);
            if (!report.Report(nPlace, 0x10000, 0, nUndoFrom))
                return false;
        }
        Coin coin;
        if (!pcursor->GetValue(coin)) {
            strError = "Unable to read the chain state";
            return false;
        }
        if (GetVotingOutput(strAsset, coin.out, coin.nHeight, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height), nVersion, holder, nAmount))
            snapshot.holders[holder] += nAmount;
    }

    for (size_t n = 0; n < undoBlocks.size(); n++) {
        if (!report.Report(n, undoBlocks.size(), nUndoFrom, 100))
            return false;
        const CBlockIndex* p = undoBlocks[n];
        CBlock block;
        CBlockUndo undo;
        if (!ReadBlockAndUndo(p, block, undo, strError))
            return false;
        std::vector<FreezeChange> changes;
        for (const auto& tx : block.vtx) {
            for (const CTxOut& txout : tx->vout) {
                FreezeChange change;
                if (fRestricted && GetFreezeFromScript(txout.scriptPubKey, IsAssetsV2Coin(p->nHeight, nAssetsV2Height), change) && change.strAsset == strAsset)
                    changes.push_back(change);
                if (!txout.scriptPubKey.IsUnspendable() && GetVotingOutput(strAsset, txout, p->nHeight, IsAssetsV2Coin(p->nHeight, nAssetsV2Height), nVersion, holder, nAmount))
                    snapshot.holders[holder] -= nAmount;
            }
        }
        if (!snapshot.freezes.UndoBlock(changes, strError))
            return false;
        for (const CTxUndo& txundo : undo.vtxundo) {
            for (const Coin& coin : txundo.vprevout) {
                if (GetVotingOutput(strAsset, coin.out, coin.nHeight, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height), nVersion, holder, nAmount))
                    snapshot.holders[holder] += nAmount;
            }
        }
    }

    for (const auto& item : snapshot.holders) {
        if (item.second < 0) {
            strError = "Inconsistent chain data, a holder has a negative balance";
            return false;
        }
    }
    snapshot.Finish();
    return true;
}

std::shared_ptr<const Snapshot> GetSnapshot(const std::string& strAsset, const CBlockIndex* pindex, unsigned char nVersion, std::string& strError, const VoteProgress& progress, bool fAgain)
{
    // Snapshots are a pure function of the payload version, the asset name and a block hash
    static CCriticalSection cs_snapshots;
    static std::list<std::pair<std::pair<std::string, uint256>, std::shared_ptr<const Snapshot> > > listSnapshots;
    static const size_t MAX_CACHED_SNAPSHOTS = 4;

    // One computation at a time, it reads the whole chain state
    while (true) {
        {
            TRY_LOCK(cs_snapshots, lockSnapshots);
            if (lockSnapshots) {
                const auto key = std::make_pair(strprintf("%d %s", nVersion, strAsset), pindex->GetBlockHash());
                for (auto it = listSnapshots.begin(); it != listSnapshots.end(); ++it) {
                    if (it->first != key)
                        continue;
                    if (!fAgain)
                        return it->second;
                    listSnapshots.erase(it);
                    break;
                }
                auto snapshot = std::make_shared<Snapshot>();
                if (!ComputeSnapshot(strAsset, pindex, nVersion, *snapshot, strError, progress))
                    return nullptr;
                listSnapshots.emplace_front(key, snapshot);
                if (listSnapshots.size() > MAX_CACHED_SNAPSHOTS)
                    listSnapshots.pop_back();
                return snapshot;
            }
        }
        Progress report(progress, strError);
        if (!report.Report(0))
            return nullptr;
        MilliSleep(50);
    }
}

int ProposalRecord::GetFirstHeight() const
{
    return std::max(nHeight, (int)proposal.nSnapshotHeight) + VOTE_MATURITY;
}

bool ProposalRecord::IsInWindow(std::string& strError) const
{
    const int64_t nSnapshot = proposal.nSnapshotHeight;
    const int64_t nEnd = proposal.nEndHeight;
    const int64_t nFirst = std::max((int64_t)nHeight, nSnapshot) + VOTE_MATURITY;
    if (nSnapshot - nHeight > MAX_VOTE_SPAN || nHeight - nSnapshot > MAX_VOTE_SPAN)
        strError = "snapshot-too-far-from-proposal";
    else if (nEnd < nFirst)
        strError = "ends-before-voting-opens";
    else if (nEnd - nFirst > MAX_VOTE_SPAN)
        strError = "voting-too-long";
    else
        return true;
    return false;
}

bool LoadProposal(const uint256& txid, int nHeight, ProposalRecord& record, std::string& strError)
{
    const CBlockIndex* pindex = nullptr;
    if (nHeight < 0) {
        CTransactionRef tx;
        uint256 hashBlock;
        if (!GetTransaction(txid, tx, GetParams().GetConsensus(), hashBlock, true)) {
            strError = "Proposal not found. Without -txindex a spent transaction needs its block height";
            return false;
        }
        if (hashBlock.IsNull()) {
            strError = "The proposal is not in a block yet";
            return false;
        }
        LOCK(cs_main);
        auto it = mapBlockIndex.find(hashBlock);
        if (it == mapBlockIndex.end() || !chainActive.Contains(it->second)) {
            strError = "The proposal is not in the active chain";
            return false;
        }
        pindex = it->second;
    } else {
        LOCK(cs_main);
        pindex = chainActive[nHeight];
        if (!pindex) {
            strError = "Block height out of range";
            return false;
        }
    }

    CBlock block;
    CBlockUndo undo;
    if (!ReadBlockAndUndo(pindex, block, undo, strError))
        return false;
    std::vector<ProposalRecord> records;
    FindProposalsInBlock(pindex, block, undo, records);
    for (const ProposalRecord& candidate : records) {
        if (candidate.txid == txid) {
            record = candidate;
            return true;
        }
    }
    strError = nHeight < 0 ? "The transaction holds no valid proposal" : "No such proposal in that block";
    return false;
}

bool FindProposals(const std::string& strAsset, int nFrom, int nTo, std::vector<ProposalRecord>& records, std::string& strError, const VoteProgress& progress)
{
    Progress report(progress, strError);
    std::vector<const CBlockIndex*> blocks;
    if (!GetActiveBlocks(nFrom, nTo, blocks, strError))
        return false;
    std::vector<ProposalRecord> found;
    for (size_t n = 0; n < blocks.size(); n++) {
        if (!report.Report(n, blocks.size(), 0, 100))
            return false;
        const CBlockIndex* pindex = blocks[n];
        CBlock block;
        CBlockUndo undo;
        if (!ReadBlockAndUndo(pindex, block, undo, strError))
            return false;
        FindProposalsInBlock(pindex, block, undo, found);
    }
    for (const ProposalRecord& record : found) {
        if (strAsset.empty() || record.proposal.strAsset == strAsset)
            records.push_back(record);
    }
    return true;
}

bool CollectChainBallots(const ProposalRecord& record, const uint256& hashSnapshot, int nFrom, int nTip, std::vector<CountedVote>& votes, std::string& strError, const VoteProgress& progress)
{
    Progress report(progress, strError);
    std::vector<const CBlockIndex*> blocks;
    if (!GetActiveBlocks(std::max(nFrom, record.GetFirstHeight()), std::min(nTip, (int)record.proposal.nEndHeight), blocks, strError))
        return false;

    for (size_t n = 0; n < blocks.size(); n++) {
        if (!report.Report(n, blocks.size(), 0, 100))
            return false;
        const CBlockIndex* pindex = blocks[n];
        CBlock block;
        if (!ReadBlockFromDisk(block, pindex, GetParams().GetConsensus())) {
            strError = strprintf("Block %d is not available", pindex->nHeight);
            return false;
        }
        CBlockUndo undo;
        bool fHaveUndo = false;
        for (size_t i = 1; i < block.vtx.size(); i++) {
            const CTransaction& tx = *block.vtx[i];
            // The first ballot output for this proposal is the transaction's ballot
            Ballot ballot;
            bool fBallot = false;
            for (const CTxOut& txout : tx.vout) {
                std::vector<unsigned char> payload;
                std::string strIgnored;
                if (GetVotePayload(txout.scriptPubKey, payload) && DecodeBallot(payload, ballot, strIgnored) && ballot.proposal == record.txid &&
                    ballot.nVersion == record.proposal.nVersion) {
                    fBallot = true;
                    break;
                }
            }
            if (!fBallot)
                continue;

            CountedVote vote;
            vote.nChoice = ballot.nChoice;
            vote.nHeight = pindex->nHeight;
            vote.strId = tx.GetHash().GetHex();
            if (ballot.vchSnapshot != SnapshotTag(hashSnapshot)) {
                vote.strStatus = "wrong-snapshot";
            } else if (!record.proposal.IsChoiceValid(ballot.nChoice)) {
                vote.strStatus = "bad-choice";
            }
            if (!vote.strStatus.empty()) {
                votes.push_back(vote);
                continue;
            }
            if (!fHaveUndo && (!ReadBlockUndoFromDisk(undo, pindex) || undo.vtxundo.size() + 1 != block.vtx.size())) {
                strError = strprintf("Undo data of block %d is not available", pindex->nHeight);
                return false;
            }
            fHaveUndo = true;
            std::set<Holder> holders = GetSigningHolders(tx, GetPrevouts(undo.vtxundo[i - 1], GetAssetsV2Height(pindex->pprev)), record.proposal.nVersion);
            if (holders.empty()) {
                vote.strStatus = "not-signed";
                votes.push_back(vote);
            }
            for (const Holder& holder : holders) {
                vote.holder = holder;
                votes.push_back(vote);
            }
        }
    }
    return true;
}

std::vector<CountedVote> CollectSignedBallots(const ProposalRecord& record, const uint256& hashSnapshot, const std::vector<SignedBallot>& ballots)
{
    // Highest valid sequence number per holder, and the choices made with it
    std::vector<CountedVote> votes;
    std::map<Holder, uint32_t> mapSequence;
    std::map<Holder, std::set<uint16_t> > mapChoices;
    std::vector<size_t> valid;
    std::vector<uint32_t> sequences;
    for (const SignedBallot& ballot : MergeSignedBallots(ballots)) {
        CountedVote vote;
        vote.nChoice = ballot.nChoice;
        vote.strId = strprintf("%u", ballot.nSequence);
        std::string strError;
        if (!record.proposal.IsChoiceValid(ballot.nChoice)) {
            vote.strStatus = "bad-choice";
        } else if (!VerifySignedBallot(ballot, record.txid, hashSnapshot, vote.holder, strError)) {
            vote.strStatus = strError;
        } else {
            auto it = mapSequence.find(vote.holder);
            if (it == mapSequence.end() || it->second < ballot.nSequence) {
                mapSequence[vote.holder] = ballot.nSequence;
                mapChoices[vote.holder].clear();
            }
            if (mapSequence[vote.holder] == ballot.nSequence)
                mapChoices[vote.holder].insert(ballot.nChoice);
            valid.push_back(votes.size());
        }
        votes.push_back(vote);
        sequences.push_back(ballot.nSequence);
    }
    for (size_t i : valid) {
        CountedVote& vote = votes[i];
        if (sequences[i] != mapSequence[vote.holder])
            vote.strStatus = "superseded";
        else if (mapChoices[vote.holder].size() > 1)
            vote.strStatus = "conflict";
    }
    return votes;
}

Tally CountVotes(const Proposal& proposal, const Snapshot& snapshot, const std::vector<CountedVote>& votes)
{
    Tally tally;
    tally.vOptions.assign(proposal.nOptions, 0);
    tally.vPassed.assign(proposal.nOptions, false);
    tally.vVotes = votes;

    // The last ballot of a holder counts
    std::map<Holder, size_t> mapLast;
    for (size_t i = 0; i < tally.vVotes.size(); i++) {
        CountedVote& vote = tally.vVotes[i];
        vote.nWeight = vote.holder.type == Holder::OTHER ? 0 : snapshot.GetWeight(vote.holder);
        if (!vote.strStatus.empty())
            continue;
        if (vote.nWeight <= 0) {
            vote.strStatus = snapshot.HasFrozen(vote.holder) ? "frozen" : "no-weight";
            continue;
        }
        auto it = mapLast.find(vote.holder);
        if (it != mapLast.end())
            tally.vVotes[it->second].strStatus = "superseded";
        mapLast[vote.holder] = i;
    }

    for (const auto& item : mapLast) {
        CountedVote& vote = tally.vVotes[item.second];
        vote.strStatus = "counted";
        tally.nVotes++;
        tally.nCast += vote.nWeight;
        if (proposal.IsAbstain(vote.nChoice))
            tally.nAbstain += vote.nWeight;
        for (int i = 0; i < proposal.nOptions; i++) {
            if (proposal.Approves(vote.nChoice, i))
                tally.vOptions[i] += vote.nWeight;
        }
    }

    tally.fQuorum = tally.nCast > 0 && ReachesShare(tally.nCast, snapshot.nEligible, proposal.nQuorum);
    const CAmount nDecided = tally.nCast - tally.nAbstain;
    CAmount nBest = 0;
    bool fTie = false;
    for (int i = 0; i < proposal.nOptions; i++) {
        tally.vPassed[i] = tally.fQuorum && tally.vOptions[i] > 0 && ReachesShare(tally.vOptions[i], nDecided, proposal.nThreshold);
        if (tally.vOptions[i] > nBest) {
            nBest = tally.vOptions[i];
            tally.nWinner = i;
            fTie = false;
        } else if (tally.vOptions[i] == nBest) {
            fTie = true;
        }
    }
    if (nBest == 0 || fTie)
        tally.nWinner = -1;
    tally.fPassed = tally.nWinner >= 0 && tally.vPassed[tally.nWinner];
    return tally;
}

std::string GetTallyText(const std::string& strGenesis, const ProposalRecord& record, const Snapshot& snapshot, const Tally& tally)
{
    const Proposal& proposal = record.proposal;
    std::string text = strprintf("assetvote-tally %d\n", proposal.nVersion);
    text += strprintf("genesis %s\n", strGenesis);
    text += strprintf("proposal %s %d %s\n", record.txid.GetHex(), record.nHeight, record.hashBlock.GetHex());
    text += strprintf("asset %s\n", proposal.strAsset);
    text += strprintf("snapshot %d %s\n", snapshot.nHeight, snapshot.hashBlock.GetHex());
    text += strprintf("window %d %d\n", record.GetFirstHeight(), proposal.nEndHeight);
    text += strprintf("supply %d %d %d\n", snapshot.nTotal, snapshot.nEligible, snapshot.nFrozen);
    std::vector<unsigned char> hash = snapshot.GetHash();
    size_t nHolders = 0;
    for (const auto& item : snapshot.holders)
        nHolders += snapshot.IsEligible(item.first);
    text += strprintf("holders %d %s\n", nHolders, HexStr(hash));
    std::map<std::string, std::string> lines;
    for (const CountedVote& vote : tally.vVotes) {
        if (vote.strStatus == "counted")
            lines[vote.holder.ToString()] = strprintf("%d %d %s\n", vote.nWeight, vote.nChoice, vote.strId);
    }
    for (const auto& line : lines)
        text += "vote " + line.first + " " + line.second;
    for (size_t i = 0; i < tally.vOptions.size(); i++)
        text += strprintf("option %d %d %s\n", i, tally.vOptions[i], tally.vPassed[i] ? "passed" : "not-passed");
    text += strprintf("abstain %d\n", tally.nAbstain);
    text += strprintf("cast %d %d\n", tally.nCast, tally.nVotes);
    text += strprintf("quorum %s\n", tally.fQuorum ? "yes" : "no");
    text += "winner " + (tally.nWinner < 0 ? std::string("none") : strprintf("%d", tally.nWinner)) + "\n";
    text += strprintf("result %s\n", tally.fPassed ? "passed" : "not-passed");
    return text;
}

std::vector<unsigned char> GetTallyHash(const std::string& strText)
{
    std::vector<unsigned char> hash(CSHA256::OUTPUT_SIZE);
    CSHA256().Write((const unsigned char*)strText.data(), strText.size()).Finalize(hash.data());
    return hash;
}

bool CountVote(const ProposalRecord& record, const std::vector<SignedBallot>& ballots, Count& count, std::string& strError, const VoteProgress& progress, BallotCache* cache, bool fAgain)
{
    const Proposal& proposal = record.proposal;
    if (!record.IsInWindow(strError))
        return false;

    const CBlockIndex* pindexSnapshot;
    const CBlockIndex* pindexLast;
    {
        LOCK(cs_main);
        count.nTip = chainActive.Height();
        count.hashTip = chainActive.Tip()->GetBlockHash();
        pindexSnapshot = chainActive[(int)proposal.nSnapshotHeight];
        pindexLast = chainActive[std::min(count.nTip, (int)proposal.nEndHeight)];
    }
    if (!pindexSnapshot) {
        strError = "The snapshot block does not exist yet";
        return false;
    }
    const uint256 hashSnapshot = pindexSnapshot->GetBlockHash();

    // The snapshot is most of the work, unless it is there
    VoteProgress snapshotProgress, ballotProgress;
    if (progress) {
        snapshotProgress = [&progress](int nPercent) { return progress(nPercent / 2); };
        ballotProgress = [&progress](int nPercent) { return progress(50 + nPercent / 2); };
    }
    count.record = record;
    count.snapshot = GetSnapshot(proposal.strAsset, pindexSnapshot, proposal.nVersion, strError, snapshotProgress, fAgain);
    if (!count.snapshot)
        return false;

    std::vector<CountedVote> votes;
    if (proposal.fSignedBallots) {
        votes = CollectSignedBallots(record, hashSnapshot, ballots);
    } else {
        int nFrom = record.GetFirstHeight();
        if (cache && !fAgain && cache->proposal == record.txid && cache->hashProposalBlock == record.hashBlock && cache->hashSnapshot == hashSnapshot) {
            LOCK(cs_main);
            auto it = mapBlockIndex.find(cache->hashBlock);
            if (it != mapBlockIndex.end() && pindexLast->GetAncestor(it->second->nHeight) == it->second) {
                votes = cache->votes;
                nFrom = it->second->nHeight + 1;
            }
        }
        if (!CollectChainBallots(record, hashSnapshot, nFrom, count.nTip, votes, strError, ballotProgress))
            return false;
    }
    {
        LOCK(cs_main);
        auto it = mapBlockIndex.find(count.hashTip);
        auto itProposal = mapBlockIndex.find(record.hashBlock);
        if (count.snapshot->hashBlock != hashSnapshot || it == mapBlockIndex.end() || !chainActive.Contains(it->second) ||
            itProposal == mapBlockIndex.end() || !chainActive.Contains(itProposal->second)) {
            strError = "The chain was reorganised during the count, try again";
            return false;
        }
    }
    if (cache && !proposal.fSignedBallots) {
        cache->proposal = record.txid;
        cache->hashProposalBlock = record.hashBlock;
        cache->hashSnapshot = hashSnapshot;
        cache->hashBlock = pindexLast->GetBlockHash();
        cache->votes = votes;
    }
    count.tally = CountVotes(proposal, *count.snapshot, votes);
    count.strText = GetTallyText(GetParams().GenesisBlock().GetHash().GetHex(), record, *count.snapshot, count.tally);
    count.fFinal = count.nTip >= (int64_t)proposal.nEndHeight + VOTE_MATURITY;
    return true;
}

} // namespace voting
