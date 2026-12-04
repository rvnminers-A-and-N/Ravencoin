// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#include "streams.h"
#include "version.h"
#include "assets/assets.h"
#include "script.h"

#include "tinyformat.h"
#include "utilstrencodings.h"
#include "standard.h"

const char* GetOpName(opcodetype opcode)
{
    switch (opcode)
    {
    // push value
    case OP_0                      : return "0";
    case OP_PUSHDATA1              : return "OP_PUSHDATA1";
    case OP_PUSHDATA2              : return "OP_PUSHDATA2";
    case OP_PUSHDATA4              : return "OP_PUSHDATA4";
    case OP_1NEGATE                : return "-1";
    case OP_RESERVED               : return "OP_RESERVED";
    case OP_1                      : return "1";
    case OP_2                      : return "2";
    case OP_3                      : return "3";
    case OP_4                      : return "4";
    case OP_5                      : return "5";
    case OP_6                      : return "6";
    case OP_7                      : return "7";
    case OP_8                      : return "8";
    case OP_9                      : return "9";
    case OP_10                     : return "10";
    case OP_11                     : return "11";
    case OP_12                     : return "12";
    case OP_13                     : return "13";
    case OP_14                     : return "14";
    case OP_15                     : return "15";
    case OP_16                     : return "16";

    // control
    case OP_NOP                    : return "OP_NOP";
    case OP_VER                    : return "OP_VER";
    case OP_IF                     : return "OP_IF";
    case OP_NOTIF                  : return "OP_NOTIF";
    case OP_VERIF                  : return "OP_VERIF";
    case OP_VERNOTIF               : return "OP_VERNOTIF";
    case OP_ELSE                   : return "OP_ELSE";
    case OP_ENDIF                  : return "OP_ENDIF";
    case OP_VERIFY                 : return "OP_VERIFY";
    case OP_RETURN                 : return "OP_RETURN";

    // stack ops
    case OP_TOALTSTACK             : return "OP_TOALTSTACK";
    case OP_FROMALTSTACK           : return "OP_FROMALTSTACK";
    case OP_2DROP                  : return "OP_2DROP";
    case OP_2DUP                   : return "OP_2DUP";
    case OP_3DUP                   : return "OP_3DUP";
    case OP_2OVER                  : return "OP_2OVER";
    case OP_2ROT                   : return "OP_2ROT";
    case OP_2SWAP                  : return "OP_2SWAP";
    case OP_IFDUP                  : return "OP_IFDUP";
    case OP_DEPTH                  : return "OP_DEPTH";
    case OP_DROP                   : return "OP_DROP";
    case OP_DUP                    : return "OP_DUP";
    case OP_NIP                    : return "OP_NIP";
    case OP_OVER                   : return "OP_OVER";
    case OP_PICK                   : return "OP_PICK";
    case OP_ROLL                   : return "OP_ROLL";
    case OP_ROT                    : return "OP_ROT";
    case OP_SWAP                   : return "OP_SWAP";
    case OP_TUCK                   : return "OP_TUCK";

    // splice ops
    case OP_CAT                    : return "OP_CAT";
    case OP_SUBSTR                 : return "OP_SUBSTR";
    case OP_LEFT                   : return "OP_LEFT";
    case OP_RIGHT                  : return "OP_RIGHT";
    case OP_SIZE                   : return "OP_SIZE";

    // bit logic
    case OP_INVERT                 : return "OP_INVERT";
    case OP_AND                    : return "OP_AND";
    case OP_OR                     : return "OP_OR";
    case OP_XOR                    : return "OP_XOR";
    case OP_EQUAL                  : return "OP_EQUAL";
    case OP_EQUALVERIFY            : return "OP_EQUALVERIFY";
    case OP_RESERVED1              : return "OP_RESERVED1";
    case OP_RESERVED2              : return "OP_RESERVED2";

    // numeric
    case OP_1ADD                   : return "OP_1ADD";
    case OP_1SUB                   : return "OP_1SUB";
    case OP_2MUL                   : return "OP_2MUL";
    case OP_2DIV                   : return "OP_2DIV";
    case OP_NEGATE                 : return "OP_NEGATE";
    case OP_ABS                    : return "OP_ABS";
    case OP_NOT                    : return "OP_NOT";
    case OP_0NOTEQUAL              : return "OP_0NOTEQUAL";
    case OP_ADD                    : return "OP_ADD";
    case OP_SUB                    : return "OP_SUB";
    case OP_MUL                    : return "OP_MUL";
    case OP_DIV                    : return "OP_DIV";
    case OP_MOD                    : return "OP_MOD";
    case OP_LSHIFT                 : return "OP_LSHIFT";
    case OP_RSHIFT                 : return "OP_RSHIFT";
    case OP_BOOLAND                : return "OP_BOOLAND";
    case OP_BOOLOR                 : return "OP_BOOLOR";
    case OP_NUMEQUAL               : return "OP_NUMEQUAL";
    case OP_NUMEQUALVERIFY         : return "OP_NUMEQUALVERIFY";
    case OP_NUMNOTEQUAL            : return "OP_NUMNOTEQUAL";
    case OP_LESSTHAN               : return "OP_LESSTHAN";
    case OP_GREATERTHAN            : return "OP_GREATERTHAN";
    case OP_LESSTHANOREQUAL        : return "OP_LESSTHANOREQUAL";
    case OP_GREATERTHANOREQUAL     : return "OP_GREATERTHANOREQUAL";
    case OP_MIN                    : return "OP_MIN";
    case OP_MAX                    : return "OP_MAX";
    case OP_WITHIN                 : return "OP_WITHIN";

    // crypto
    case OP_RIPEMD160              : return "OP_RIPEMD160";
    case OP_SHA1                   : return "OP_SHA1";
    case OP_SHA256                 : return "OP_SHA256";
    case OP_HASH160                : return "OP_HASH160";
    case OP_HASH256                : return "OP_HASH256";
    case OP_CODESEPARATOR          : return "OP_CODESEPARATOR";
    case OP_CHECKSIG               : return "OP_CHECKSIG";
    case OP_CHECKSIGVERIFY         : return "OP_CHECKSIGVERIFY";
    case OP_CHECKMULTISIG          : return "OP_CHECKMULTISIG";
    case OP_CHECKMULTISIGVERIFY    : return "OP_CHECKMULTISIGVERIFY";

    // expansion
    case OP_NOP1                   : return "OP_NOP1";
    case OP_CHECKLOCKTIMEVERIFY    : return "OP_CHECKLOCKTIMEVERIFY";
    case OP_CHECKSEQUENCEVERIFY    : return "OP_CHECKSEQUENCEVERIFY";
    case OP_NOP4                   : return "OP_NOP4";
    case OP_NOP5                   : return "OP_NOP5";
    case OP_NOP6                   : return "OP_NOP6";
    case OP_NOP7                   : return "OP_NOP7";
    case OP_NOP8                   : return "OP_NOP8";
    case OP_NOP9                   : return "OP_NOP9";
    case OP_NOP10                  : return "OP_NOP10";

    /** RVN START */
    case OP_RVN_ASSET              : return "OP_RVN_ASSET";
    /** RVN END */

    case OP_INVALIDOPCODE          : return "OP_INVALIDOPCODE";

    // Note:
    //  The template matching params OP_SMALLINTEGER/etc are defined in opcodetype enum
    //  as kind of implementation hack, they are *NOT* real opcodes.  If found in real
    //  Script, just let the default: case deal with them.

    default:
        return "OP_UNKNOWN";
    }
}

unsigned int CScript::GetSigOpCount(bool fAccurate) const
{
    unsigned int n = 0;
    const_iterator pc = begin();
    opcodetype lastOpcode = OP_INVALIDOPCODE;
    while (pc < end())
    {
        opcodetype opcode;
        if (!GetOp(pc, opcode))
            break;
        if (opcode == OP_CHECKSIG || opcode == OP_CHECKSIGVERIFY)
            n++;
        else if (opcode == OP_CHECKMULTISIG || opcode == OP_CHECKMULTISIGVERIFY)
        {
            if (fAccurate && lastOpcode >= OP_1 && lastOpcode <= OP_16)
                n += DecodeOP_N(lastOpcode);
            else
                n += MAX_PUBKEYS_PER_MULTISIG;
        }
        lastOpcode = opcode;
    }
    return n;
}

unsigned int CScript::GetSigOpCount(const CScript& scriptSig) const
{
    if (!IsPayToScriptHash() && !IsP2SHAssetScript())
        return GetSigOpCount(true);

    // This is a pay-to-script-hash scriptPubKey;
    // get the last item that the scriptSig
    // pushes onto the stack:
    const_iterator pc = scriptSig.begin();
    std::vector<unsigned char> vData;
    while (pc < scriptSig.end())
    {
        opcodetype opcode;
        if (!scriptSig.GetOp(pc, opcode, vData))
            return 0;
        if (opcode > OP_16)
            return 0;
    }

    /// ... and return its opcount:
    CScript subscript(vData.begin(), vData.end());
    return subscript.GetSigOpCount(true);
}

bool CScript::IsPayToPublicKeyHash() const
{
    // Extra-fast test for pay-to-pubkey-hash CScripts:
    return (this->size() == 25 &&
	    (*this)[0] == OP_DUP &&
	    (*this)[1] == OP_HASH160 &&
	    (*this)[2] == 0x14 &&
	    (*this)[23] == OP_EQUALVERIFY &&
	    (*this)[24] == OP_CHECKSIG);
}

bool CScript::IsPayToScriptHash() const
{
    // Extra-fast test for pay-to-script-hash CScripts:
    return (this->size() == 23 &&
            (*this)[0] == OP_HASH160 &&
            (*this)[1] == 0x14 &&
            (*this)[22] == OP_EQUAL);
}

/** RVN START */
/** Does the script start with the 25 byte P2AH base: OP_DUP OP_HASH160 <20 bytes> OP_EQUAL OP_NIP ? */
static bool HasAssetAuthPrefix(const CScript& script)
{
    return script.size() >= 25 &&
           script[0] == OP_DUP && script[1] == OP_HASH160 && script[2] == 0x14 &&
           script[23] == OP_EQUAL && script[24] == OP_NIP;
}

bool CScript::IsAssetScript() const
{
    int nType = 0;
    bool fIsOwner = false;
    return IsAssetScript(nType, fIsOwner);
}

bool CScript::IsAssetScript(int& nType, bool& fIsOwner) const
{
    int nStart = 0;
    return IsAssetScript(nType, fIsOwner, nStart, false);
}

bool CScript::IsAssetScript(int& nType, bool& fIsOwner, int& nStartingIndex, bool fAssetsV2) const
{
    int nScriptType = 0;
    return IsAssetScript(nType, nScriptType, fIsOwner, nStartingIndex, fAssetsV2);
}

bool CScript::IsAssetScript(int& nType, int& nScriptType, bool& fIsOwner, int& nStartingIndex, bool fAssetsV2) const
{
    // The two readings never overlap: IsAssetV2Script has the opcode at byte 23, or at byte 25 with a letter that the
    // reading below doesn't know (docs/proposals/assets-v2.md)
    if (fAssetsV2 && IsAssetV2Script(nType, nScriptType, fIsOwner, nStartingIndex))
        return true;

    nScriptType = TX_NONSTANDARD;
    if (this->size() <= 31 || (*this)[25] != OP_RVN_ASSET) // OP_RVN_ASSET is always in the 25 index of the script if it exists
        return false;

    const int index = SearchForRVN(*this, 27);
    if (index <= 0)
        return false;

    nStartingIndex = index + 1; // Set the index where the asset data begins. Use to serialize the asset data into asset objects
    if ((*this)[index] == RVN_T) { // Transfer first anticipating more transfers than other assets operations
        nType = TX_TRANSFER_ASSET;
    } else if ((*this)[index] == RVN_Q && this->size() > 39) {
        nType = TX_NEW_ASSET;
        fIsOwner = false;
    } else if ((*this)[index] == RVN_O) {
        nType = TX_NEW_ASSET;
        fIsOwner = true;
    } else if ((*this)[index] == RVN_R) {
        nType = TX_REISSUE_ASSET;
    } else {
        return false;
    }

    // Any 25 bytes may stand in front of the opcode. The asset is recognised whatever they are; policy, wallet and
    // indexes look at what they are.
    size_t nBaseSize;
    if (!GetAssetBase(nScriptType, nBaseSize) || nBaseSize != 25)
        nScriptType = TX_NONSTANDARD;
    return true;
}

bool CScript::GetAssetBase(int& nBaseType, size_t& nBaseSize) const
{
    if (this->size() > 23 && (*this)[0] == OP_HASH160 && (*this)[1] == 0x14 && (*this)[22] == OP_EQUAL && (*this)[23] == OP_RVN_ASSET) {
        nBaseType = TX_SCRIPTHASH;
        nBaseSize = 23;
        return true;
    }
    if (this->size() > 25 && (*this)[0] == OP_DUP && (*this)[1] == OP_HASH160 && (*this)[2] == 0x14 && (*this)[25] == OP_RVN_ASSET) {
        nBaseSize = 25;
        if ((*this)[23] == OP_EQUALVERIFY && (*this)[24] == OP_CHECKSIG) {
            nBaseType = TX_PUBKEYHASH;
            return true;
        }
        if ((*this)[23] == OP_EQUAL && (*this)[24] == OP_NIP) {
            nBaseType = TX_ASSET_AUTH;
            return true;
        }
    }
    return false;
}

bool CScript::IsStrictAssetEnvelope(int& nBaseType, int& nLetter) const
{
    size_t nPush;
    if (!GetAssetBase(nBaseType, nPush))
        return false;
    nPush++; // after OP_RVN_ASSET

    // One minimal push. GetOp() can't be used: it takes everything after OP_RVN_ASSET as data
    if (this->size() < nPush + 2)
        return false;
    size_t nSize, nData;
    if ((*this)[nPush] < OP_PUSHDATA1) {
        nSize = (*this)[nPush];
        nData = nPush + 1;
    } else if ((*this)[nPush] == OP_PUSHDATA1) {
        nSize = (*this)[nPush + 1];
        nData = nPush + 2;
        if (nSize < OP_PUSHDATA1)
            return false;
    } else {
        return false; // the longest valid data has 124 bytes
    }

    // "rvn", letter, data, OP_DROP, end
    if (nSize < 5 || this->size() != nData + nSize + 1 || this->back() != OP_DROP)
        return false;
    if (IsPaddedAssetTransfer()) {
        nLetter = nData + 4;
        return true;
    }
    if ((*this)[nData] != RVN_ASSET_MARKER[0] || (*this)[nData + 1] != RVN_ASSET_MARKER[1] || (*this)[nData + 2] != RVN_ASSET_MARKER[2])
        return false;
    nLetter = nData + 3;
    return true;
}

bool CScript::IsPaddedAssetTransfer() const
{
    // EvrLight's transfer: P2PKH or P2SH, OP_RVN_ASSET, a direct push of 0x13, "rvn", 't', data; OP_DROP. v4.8.0 reads it
    // through the branch of its parser that looks for the marker one byte later (as Evrmore 1.1.0 does)
    int nBaseType;
    size_t nPush;
    if (!GetAssetBase(nBaseType, nPush) || (nBaseType != TX_PUBKEYHASH && nBaseType != TX_SCRIPTHASH))
        return false;
    nPush++; // after OP_RVN_ASSET
    if (this->size() < nPush + 7 || (*this)[nPush] >= OP_PUSHDATA1 || (*this)[nPush] < 6)
        return false;
    const size_t nData = nPush + 1;
    return this->size() == nData + (*this)[nPush] + 1 && this->back() == OP_DROP && (*this)[nData] == ASSET_TRANSFER_PAD &&
           (*this)[nData + 1] == RVN_ASSET_MARKER[0] && (*this)[nData + 2] == RVN_ASSET_MARKER[1] &&
           (*this)[nData + 3] == RVN_ASSET_MARKER[2] && (*this)[nData + 4] == RVN_T;
}

bool CScript::IsAssetV2Script(int& nType, int& nScriptType, bool& fIsOwner, int& nStartingIndex) const
{
    int nBaseType, nLetter;
    if (!IsStrictAssetEnvelope(nBaseType, nLetter))
        return false;

    switch ((*this)[nLetter]) {
    case RVN_ISSUE_V2:
        nType = TX_NEW_ASSET;
        fIsOwner = false;
        break;
    case RVN_UPDATE_V2:
        nType = TX_REISSUE_ASSET;
        break;
    default:
        // The other letters are no news behind 25 bytes
        if (nBaseType != TX_SCRIPTHASH)
            return false;
        if ((*this)[nLetter] == RVN_T) {
            nType = TX_TRANSFER_ASSET;
        } else if ((*this)[nLetter] == RVN_Q) {
            nType = TX_NEW_ASSET;
            fIsOwner = false;
        } else if ((*this)[nLetter] == RVN_O) {
            nType = TX_NEW_ASSET;
            fIsOwner = true;
        } else if ((*this)[nLetter] == RVN_R) {
            nType = TX_REISSUE_ASSET;
        } else {
            return false;
        }
    }
    nScriptType = nBaseType;
    nStartingIndex = nLetter + 1;
    return true;
}

bool CScript::IsAssetV2Script() const
{
    int nType, nScriptType, nStart;
    bool fIsOwner;
    return IsAssetV2Script(nType, nScriptType, fIsOwner, nStart);
}

bool CScript::HasAssetV2Letter() const
{
    int nBaseType;
    size_t nBase;
    if (!GetAssetBase(nBaseType, nBase))
        return false;
    // The marker follows a push of any encoding
    const size_t nPushOp = nBase + 1;
    for (const size_t nPush : {size_t(1), size_t(2), size_t(3), size_t(5)}) { // direct, OP_PUSHDATA1, OP_PUSHDATA2, OP_PUSHDATA4
        const size_t nData = nPushOp + nPush;
        if (this->size() < nData + 4)
            break;
        const unsigned char op = (*this)[nPushOp];
        if ((nPush == 1 && op >= OP_PUSHDATA1) || (nPush == 2 && op != OP_PUSHDATA1) ||
            (nPush == 3 && op != OP_PUSHDATA2) || (nPush == 5 && op != OP_PUSHDATA4))
            continue;
        if ((*this)[nData] == RVN_ASSET_MARKER[0] && (*this)[nData + 1] == RVN_ASSET_MARKER[1] && (*this)[nData + 2] == RVN_ASSET_MARKER[2] &&
            ((*this)[nData + 3] == RVN_ISSUE_V2 || (*this)[nData + 3] == RVN_UPDATE_V2))
            return true;
    }
    return false;
}

bool CScript::HasAssetV2Form() const
{
    int nBaseType;
    size_t nBaseSize;
    if (GetAssetBase(nBaseType, nBaseSize)) {
        if (nBaseType == TX_SCRIPTHASH)
            return true;
        // An asset on the P2AH form is one in both readings. What isn't is refused for another reason.
        if (nBaseType == TX_ASSET_AUTH && !IsAssetScript())
            return true;
    }
    if (IsNullAssetVerifierTxDataScript() && (*this)[2] >= OP_PUSHDATA1)
        return true;
    return HasAssetV2Letter();
}

bool CScript::IsP2SHAssetScript() const
{
    int nType, nScriptType, nStart;
    bool fIsOwner;
    return IsAssetV2Script(nType, nScriptType, fIsOwner, nStart) && nScriptType == TX_SCRIPTHASH;
}

bool CScript::IsAnyAssetScript(int& nType, int& nScriptType, bool& fIsOwner) const
{
    int nStart;
    return IsAssetScript(nType, nScriptType, fIsOwner, nStart, true);
}

bool CScript::IsAnyAssetScript(int& nType, bool& fIsOwner) const
{
    int nScriptType;
    return IsAnyAssetScript(nType, nScriptType, fIsOwner);
}

bool CScript::IsAnyAssetScript() const
{
    int nType;
    bool fIsOwner;
    return IsAnyAssetScript(nType, fIsOwner);
}

bool CScript::IsNewAsset() const
{

    int nType = 0;
    bool fIsOwner = false;
    if (IsAssetScript(nType, fIsOwner))
        return !fIsOwner && nType == TX_NEW_ASSET;

    return false;
}

bool CScript::IsOwnerAsset() const
{
    int nType = 0;
    bool fIsOwner = false;
    if (IsAssetScript(nType, fIsOwner))
        return fIsOwner && nType == TX_NEW_ASSET;

    return false;
}

bool CScript::IsReissueAsset() const
{
    int nType = 0;
    bool fIsOwner = false;
    if (IsAssetScript(nType, fIsOwner))
        return nType == TX_REISSUE_ASSET;

    return false;
}

bool CScript::IsTransferAsset() const
{
    int nType = 0;
    bool fIsOwner = false;
    if (IsAssetScript(nType, fIsOwner))
        return nType == TX_TRANSFER_ASSET;

    return false;
}

bool CScript::IsNullAsset() const
{
    return IsNullAssetTxDataScript() || IsNullGlobalRestrictionAssetTxDataScript() || IsNullAssetVerifierTxDataScript();
}

bool CScript::IsNullAssetTxDataScript() const
{
    return (this->size() > 23 &&
            (*this)[0] == OP_RVN_ASSET &&
            (*this)[1] == 0x14);
}

bool CScript::IsTypedNullAssetForm() const
{
    // OP_RVN_ASSET <push of type byte and program>: 20 byte programs and (reserved) 32 byte programs
    return (this->size() > 1 &&
            (*this)[0] == OP_RVN_ASSET &&
            ((*this)[1] == 0x15 || (*this)[1] == 0x21));
}

bool CScript::IsNullGlobalRestrictionAssetTxDataScript() const
{
    // 1 OP_RVN_ASSET followed by two OP_RESERVED + atleast 4 characters for the restricted name $ABC
    return (this->size() > 6 &&
            (*this)[0] == OP_RVN_ASSET &&
            (*this)[1] == OP_RESERVED &&
            (*this)[2] == OP_RESERVED);
}


bool CScript::IsNullAssetVerifierTxDataScript() const
{
    // 1 OP_RVN_ASSET followed by one OP_RESERVED
    return (this->size() > 3 &&
            (*this)[0] == OP_RVN_ASSET &&
            (*this)[1] == OP_RESERVED &&
            (*this)[2] != OP_RESERVED);
}

bool CScript::IsPayToAssetAuthHash() const
{
    // The base script is exactly 25 bytes, so asset data can follow it the way it follows a P2PKH script
    return this->size() == 25 && HasAssetAuthPrefix(*this);
}

bool CScript::IsAssetAuthScript() const
{
    if (IsPayToAssetAuthHash())
        return true;

    // Base followed by a recognised asset script. Anything else after the base is not P2AH.
    int nType = 0;
    int nScriptType = 0;
    bool fIsOwner = false;
    return IsAnyAssetScript(nType, nScriptType, fIsOwner) && nScriptType == TX_ASSET_AUTH;
}
/** RVN END */

bool CScript::IsPayToWitnessScriptHash() const
{
    // Extra-fast test for pay-to-witness-script-hash CScripts:
    return (this->size() == 34 &&
            (*this)[0] == OP_0 &&
            (*this)[1] == 0x20);
}

// A witness program is any valid CScript that consists of a 1-byte push opcode
// followed by a data push between 2 and 40 bytes.
bool CScript::IsWitnessProgram(int& version, std::vector<unsigned char>& program) const
{
    if (this->size() < 4 || this->size() > 42) {
        return false;
    }
    if ((*this)[0] != OP_0 && ((*this)[0] < OP_1 || (*this)[0] > OP_16)) {
        return false;
    }
    if ((size_t)((*this)[1] + 2) == this->size()) {
        version = DecodeOP_N((opcodetype)(*this)[0]);
        program = std::vector<unsigned char>(this->begin() + 2, this->end());
        return true;
    }
    return false;
}

bool CScript::IsPayToPublicKey() const
{
    // Test for pay-to-pubkey CScript with both
    // compressed or uncompressed pubkey
    if (this->size() == 35) {
        return ((*this)[1] == 0x02 || (*this)[1] == 0x03) &&
                (*this)[34] == OP_CHECKSIG;
    }
    if (this->size() == 67) {
        return (*this)[1] == 0x04 &&
                (*this)[66] == OP_CHECKSIG;

    }
    return false;
}

bool CScript::IsPushOnly(const_iterator pc) const
{
    while (pc < end())
    {
        opcodetype opcode;
        if (!GetOp(pc, opcode))
            return false;

        // Note that IsPushOnly() *does* consider OP_RESERVED to be a
        // push-type opcode, however execution of OP_RESERVED fails, so
        // it's not relevant to P2SH/BIP62 as the scriptSig would fail prior to
        // the P2SH special validation code being executed.
        if (opcode > OP_16)
            return false;

    }
    return true;
}

bool CScript::IsPushOnly() const
{
    return this->IsPushOnly(begin());
}

std::string CScriptWitness::ToString() const
{
    std::string ret = "CScriptWitness(";
    for (unsigned int i = 0; i < stack.size(); i++) {
        if (i) {
            ret += ", ";
        }
        ret += HexStr(stack[i]);
    }
    return ret + ")";
}

bool CScript::HasValidOps() const
{
    CScript::const_iterator it = begin();
    while (it < end()) {
        opcodetype opcode;
        std::vector<unsigned char> item;
        if (!GetOp(it, opcode, item) || opcode > MAX_OPCODE || item.size() > MAX_SCRIPT_ELEMENT_SIZE) {
            return false;
        }
    }
    return true;
}

bool CScript::IsUnspendable() const
{
    CAmount nAmount;
    return (size() > 0 && *begin() == OP_RETURN) || (size() > 0 && *begin() == OP_RVN_ASSET) || (size() > MAX_SCRIPT_SIZE) || (GetAssetAmountFromScript(*this, nAmount) && nAmount == 0);
}

//!--------------------------------------------------------------------------------------------------------------------------!//
//! These are needed because script.h and script.cpp do not have access to asset.h and asset.cpp functions. This is
//! because the make file compiles them at different times. The script files are compiled with other
//! consensus files, and asset files are compiled with core files.

//! Used to check if an asset script contains zero assets. Is so, it should be unspendable
bool GetAssetAmountFromScript(const CScript& script, CAmount& nAmount)
{
    // Placeholder strings that will get set if you successfully get the transfer or asset from the script
    std::string address = "";
    std::string assetName = "";

    int nType = 0;
    bool fIsOwner = false;
    if (!script.IsAssetScript(nType, fIsOwner)) {
        return false;
    }

    txnouttype type = txnouttype(nType);

    // Get the New Asset or Transfer Asset from the scriptPubKey
    if (type == TX_NEW_ASSET && !fIsOwner) {
        if (AmountFromNewAssetScript(script, nAmount)) {
            return true;
        }
    } else if (type == TX_TRANSFER_ASSET) {
        if (AmountFromTransferScript(script, nAmount)) {
            return true;
        }
    } else if (type == TX_NEW_ASSET && fIsOwner) {
            nAmount = OWNER_ASSET_AMOUNT;
            return true;
    } else if (type == TX_REISSUE_ASSET) {
        if (AmountFromReissueScript(script, nAmount)) {
            return true;
        }
    }

    return false;
}

bool ScriptNewAsset(const CScript& scriptPubKey, int& nStartingIndex)
{
    int nType = 0;
    bool fIsOwner = false;
    if (scriptPubKey.IsAssetScript(nType, fIsOwner, nStartingIndex, false)) {
        return nType == TX_NEW_ASSET && !fIsOwner;
    }

    return false;
}

bool ScriptTransferAsset(const CScript& scriptPubKey, int& nStartingIndex)
{
    int nType = 0;
    bool fIsOwner = false;
    if (scriptPubKey.IsAssetScript(nType, fIsOwner, nStartingIndex, false)) {
        return nType == TX_TRANSFER_ASSET;
    }

    return false;
}

bool ScriptReissueAsset(const CScript& scriptPubKey, int& nStartingIndex)
{
    int nType = 0;
    bool fIsOwner = false;
    if (scriptPubKey.IsAssetScript(nType, fIsOwner, nStartingIndex, false)) {
        return nType == TX_REISSUE_ASSET;
    }

    return false;
}


bool AmountFromNewAssetScript(const CScript& scriptPubKey, CAmount& nAmount)
{
    int nStartingIndex = 0;
    if (!ScriptNewAsset(scriptPubKey, nStartingIndex))
        return false;

    std::vector<unsigned char> vchNewAsset;
    vchNewAsset.insert(vchNewAsset.end(), scriptPubKey.begin() + nStartingIndex, scriptPubKey.end());
    CDataStream ssAsset(vchNewAsset, SER_NETWORK, PROTOCOL_VERSION);

    CNewAsset assetNew;
    try {
        ssAsset >> assetNew;
    } catch(std::exception& e) {
        std::cout << "Failed to get the asset from the stream: " << e.what() << std::endl;
        return false;
    }

    nAmount = assetNew.nAmount;
    return true;
}

bool AmountFromTransferScript(const CScript& scriptPubKey, CAmount& nAmount)
{
    int nStartingIndex = 0;
    if (!ScriptTransferAsset(scriptPubKey, nStartingIndex))
        return false;

    std::vector<unsigned char> vchAsset;
    vchAsset.insert(vchAsset.end(), scriptPubKey.begin() + nStartingIndex, scriptPubKey.end());
    CDataStream ssAsset(vchAsset, SER_NETWORK, PROTOCOL_VERSION);

    CAssetTransfer asset;
    try {
        ssAsset >> asset;
    } catch(std::exception& e) {
        std::cout << "Failed to get the asset from the stream: " << e.what() << std::endl;
        return false;
    }

    nAmount = asset.nAmount;
    return true;
}

bool AmountFromReissueScript(const CScript& scriptPubKey, CAmount& nAmount)
{
    int nStartingIndex = 0;
    if (!ScriptReissueAsset(scriptPubKey, nStartingIndex))
        return false;

    std::vector<unsigned char> vchNewAsset;
    vchNewAsset.insert(vchNewAsset.end(), scriptPubKey.begin() + nStartingIndex, scriptPubKey.end());
    CDataStream ssAsset(vchNewAsset, SER_NETWORK, PROTOCOL_VERSION);

    CReissueAsset asset;
    try {
        ssAsset >> asset;
    } catch(std::exception& e) {
        std::cout << "Failed to get the asset from the stream: " << e.what() << std::endl;
        return false;
    }

    nAmount = asset.nAmount;
    return true;
}

int SearchForRVN(const CScript& script, const int startingValue) {

    // Initialize the start value
    int index = -1;

    // Search for RVN at the two places in the script it can be depending on the size of the script
    if (script[startingValue] == RVN_R) { // Check to see if RVN starts at the starting value ( this->size() < 105)
        if (script[startingValue + 1] == RVN_V)
            if (script[startingValue + 2] == RVN_N)
                index = startingValue + 3;
    } else {
        if (script[startingValue + 1] == RVN_R) // Check to see if RVN starts at starting value + 1 ( this->size() >= 105)
            if (script[startingValue + 2] == RVN_V)
                if (script[startingValue + 3] == RVN_N)
                    index = startingValue + 4;
    }

    return index;

}
//!--------------------------------------------------------------------------------------------------------------------------!//


