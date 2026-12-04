// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Asset names and the preimage of a token-controlled (P2AH) address: no chain state, so they are in the common library,
// where the key store checks a preimage before it keeps it. Moved from assets.cpp.

#include <assets/assets.h>
#include <assets/assettypes.h>
#include <hash.h>
#include <script/script.h>
#include <streams.h>
#include <tinyformat.h>
#include <version.h>

#include <boost/algorithm/string.hpp>

#include <regex>

// excluding owner tag ('!')
static const auto MAX_NAME_LENGTH = 31;
static const auto MAX_CHANNEL_NAME_LENGTH = 12;

// min lengths are expressed by quantifiers
static const std::regex ROOT_NAME_CHARACTERS("^[A-Z0-9._]{3,}$");
static const std::regex SUB_NAME_CHARACTERS("^[A-Z0-9._]+$");
static const std::regex UNIQUE_TAG_CHARACTERS("^[-A-Za-z0-9@$%&*()[\\]{}_.?:]+$");
static const std::regex MSG_CHANNEL_TAG_CHARACTERS("^[A-Za-z0-9_]+$");
static const std::regex VOTE_TAG_CHARACTERS("^[A-Z0-9._]+$");

// Restricted assets
static const std::regex QUALIFIER_NAME_CHARACTERS("#[A-Z0-9._]{3,}$");
static const std::regex SUB_QUALIFIER_NAME_CHARACTERS("#[A-Z0-9._]+$");
static const std::regex RESTRICTED_NAME_CHARACTERS("\\$[A-Z0-9._]{3,}$");

static const std::regex DOUBLE_PUNCTUATION("^.*[._]{2,}.*$");
static const std::regex LEADING_PUNCTUATION("^[._].*$");
static const std::regex TRAILING_PUNCTUATION("^.*[._]$");
static const std::regex QUALIFIER_LEADING_PUNCTUATION("^[#\\$][._].*$"); // Used for qualifier assets, and restricted asset only

static const std::string SUB_NAME_DELIMITER = "/";
static const std::string UNIQUE_TAG_DELIMITER = "#";
static const std::string MSG_CHANNEL_TAG_DELIMITER = "~";
static const std::string VOTE_TAG_DELIMITER = "^";
static const std::string RESTRICTED_TAG_DELIMITER = "$";

static const std::regex UNIQUE_INDICATOR(R"(^[^^~#!]+#[^~#!\/]+$)");
static const std::regex MSG_CHANNEL_INDICATOR(R"(^[^^~#!]+~[^~#!\/]+$)");
static const std::regex OWNER_INDICATOR(R"(^[^^~#!]+!$)");
static const std::regex VOTE_INDICATOR(R"(^[^^~#!]+\^[^~#!\/]+$)");

static const std::regex QUALIFIER_INDICATOR("^[#][A-Z0-9._]{3,}$"); // Starts with #
static const std::regex SUB_QUALIFIER_INDICATOR("^#[A-Z0-9._]+\\/#[A-Z0-9._]+$"); // Starts with #
static const std::regex RESTRICTED_INDICATOR("^[\\$][A-Z0-9._]{3,}$"); // Starts with $

static const std::regex RAVEN_NAMES("^RVN$|^RAVEN$|^RAVENCOIN$|^#RVN$|^#RAVEN$|^#RAVENCOIN$");

bool IsRootNameValid(const std::string& name)
{
    return std::regex_match(name, ROOT_NAME_CHARACTERS)
        && !std::regex_match(name, DOUBLE_PUNCTUATION)
        && !std::regex_match(name, LEADING_PUNCTUATION)
        && !std::regex_match(name, TRAILING_PUNCTUATION)
        && !std::regex_match(name, RAVEN_NAMES);
}

bool IsQualifierNameValid(const std::string& name)
{
    return std::regex_match(name, QUALIFIER_NAME_CHARACTERS)
           && !std::regex_match(name, DOUBLE_PUNCTUATION)
           && !std::regex_match(name, QUALIFIER_LEADING_PUNCTUATION)
           && !std::regex_match(name, TRAILING_PUNCTUATION)
           && !std::regex_match(name, RAVEN_NAMES);
}

bool IsRestrictedNameValid(const std::string& name)
{
    return std::regex_match(name, RESTRICTED_NAME_CHARACTERS)
           && !std::regex_match(name, DOUBLE_PUNCTUATION)
           && !std::regex_match(name, LEADING_PUNCTUATION)
           && !std::regex_match(name, TRAILING_PUNCTUATION)
           && !std::regex_match(name, RAVEN_NAMES);
}

bool IsSubQualifierNameValid(const std::string& name)
{
    return std::regex_match(name, SUB_QUALIFIER_NAME_CHARACTERS)
           && !std::regex_match(name, DOUBLE_PUNCTUATION)
           && !std::regex_match(name, LEADING_PUNCTUATION)
           && !std::regex_match(name, TRAILING_PUNCTUATION);
}

bool IsSubNameValid(const std::string& name)
{
    return std::regex_match(name, SUB_NAME_CHARACTERS)
        && !std::regex_match(name, DOUBLE_PUNCTUATION)
        && !std::regex_match(name, LEADING_PUNCTUATION)
        && !std::regex_match(name, TRAILING_PUNCTUATION);
}

bool IsUniqueTagValid(const std::string& tag)
{
    return std::regex_match(tag, UNIQUE_TAG_CHARACTERS);
}

bool IsVoteTagValid(const std::string& tag)
{
    return std::regex_match(tag, VOTE_TAG_CHARACTERS);
}

bool IsMsgChannelTagValid(const std::string &tag)
{
    return std::regex_match(tag, MSG_CHANNEL_TAG_CHARACTERS)
        && !std::regex_match(tag, DOUBLE_PUNCTUATION)
        && !std::regex_match(tag, LEADING_PUNCTUATION)
        && !std::regex_match(tag, TRAILING_PUNCTUATION);
}

bool IsNameValidBeforeTag(const std::string& name)
{
    std::vector<std::string> parts;
    boost::split(parts, name, boost::is_any_of(SUB_NAME_DELIMITER));

    if (!IsRootNameValid(parts.front())) return false;

    if (parts.size() > 1)
    {
        for (unsigned long i = 1; i < parts.size(); i++)
        {
            if (!IsSubNameValid(parts[i])) return false;
        }
    }

    return true;
}

bool IsQualifierNameValidBeforeTag(const std::string& name)
{
    std::vector<std::string> parts;
    boost::split(parts, name, boost::is_any_of(SUB_NAME_DELIMITER));

    if (!IsQualifierNameValid(parts.front())) return false;

    // Qualifiers can only have one sub qualifier under it
    if (parts.size() > 2) {
        return false;
    }

    if (parts.size() > 1)
    {

        for (unsigned long i = 1; i < parts.size(); i++)
        {
            if (!IsSubQualifierNameValid(parts[i])) return false;
        }
    }

    return true;
}

bool IsAssetNameASubasset(const std::string& name)
{
    std::vector<std::string> parts;
    boost::split(parts, name, boost::is_any_of(SUB_NAME_DELIMITER));

    if (!IsRootNameValid(parts.front())) return false;

    return parts.size() > 1;
}

bool IsAssetNameASubQualifier(const std::string& name)
{
    std::vector<std::string> parts;
    boost::split(parts, name, boost::is_any_of(SUB_NAME_DELIMITER));

    if (!IsQualifierNameValid(parts.front())) return false;

    return parts.size() > 1;
}


bool IsAssetNameValid(const std::string& name, AssetType& assetType, std::string& error)
{
    // Do a max length check first to stop the possibility of a stack exhaustion.
    // We check for a value that is larger than the max asset name
    if (name.length() > 40)
        return false;

    assetType = AssetType::INVALID;
    if (std::regex_match(name, UNIQUE_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::UNIQUE, name, error);
        if (ret)
            assetType = AssetType::UNIQUE;

        return ret;
    }
    else if (std::regex_match(name, MSG_CHANNEL_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::MSGCHANNEL, name, error);
        if (ret)
            assetType = AssetType::MSGCHANNEL;

        return ret;
    }
    else if (std::regex_match(name, OWNER_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::OWNER, name, error);
        if (ret)
            assetType = AssetType::OWNER;

        return ret;
    }
    else if (std::regex_match(name, VOTE_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::VOTE, name, error);
        if (ret)
            assetType = AssetType::VOTE;

        return ret;
    }
    else if (std::regex_match(name, QUALIFIER_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::QUALIFIER, name, error);
        if (ret) {
            if (IsAssetNameASubQualifier(name))
                assetType = AssetType::SUB_QUALIFIER;
            else
                assetType = AssetType::QUALIFIER;
        }

        return ret;
    }
    else if (std::regex_match(name, SUB_QUALIFIER_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::SUB_QUALIFIER, name, error);
        if (ret) {
            if (IsAssetNameASubQualifier(name))
                assetType = AssetType::SUB_QUALIFIER;
        }

        return ret;
    }
    else if (std::regex_match(name, RESTRICTED_INDICATOR))
    {
        bool ret = IsTypeCheckNameValid(AssetType::RESTRICTED, name, error);
        if (ret)
            assetType = AssetType::RESTRICTED;

        return ret;
    }
    else if (name.size() > 1 && name[0] == '&')
    {
        // Mineable asset (assets_v2): "&" + a valid root or sub-asset name (issue #1120)
        bool ret = IsTypeCheckNameValid(AssetType::MINEABLE, name, error);
        if (ret)
            assetType = AssetType::MINEABLE;

        return ret;
    }
    else if (name.size() > 1 && name[0] == '^')
    {
        // Vault asset (vault_assets): "^" + a valid root or sub-asset name. The vote form has its "^" inside.
        bool ret = IsTypeCheckNameValid(AssetType::VAULT, name, error);
        if (ret)
            assetType = AssetType::VAULT;

        return ret;
    }
    else
    {
        auto type = IsAssetNameASubasset(name) ? AssetType::SUB : AssetType::ROOT;
        bool ret = IsTypeCheckNameValid(type, name, error);
        if (ret)
            assetType = type;

        return ret;
    }
}

bool IsAssetNameValid(const std::string& name)
{
    AssetType _assetType;
    std::string _error;
    return IsAssetNameValid(name, _assetType, _error);
}

bool IsAssetNameValid(const std::string& name, AssetType& assetType)
{
    std::string _error;
    return IsAssetNameValid(name, assetType, _error);
}

bool IsAssetNameARoot(const std::string& name)
{
    AssetType type;
    return IsAssetNameValid(name, type) && type == AssetType::ROOT;
}

bool IsAssetNameAnOwner(const std::string& name)
{
    return IsAssetNameValid(name) && std::regex_match(name, OWNER_INDICATOR);
}

bool IsAssetNameAnRestricted(const std::string& name)
{
    return IsAssetNameValid(name) && std::regex_match(name, RESTRICTED_INDICATOR);
}

bool IsAssetNameAQualifier(const std::string& name, bool fOnlyQualifiers)
{
    if (fOnlyQualifiers) {
        return IsAssetNameValid(name) && std::regex_match(name, QUALIFIER_INDICATOR);
    }

    return IsAssetNameValid(name) && (std::regex_match(name, QUALIFIER_INDICATOR) || std::regex_match(name, SUB_QUALIFIER_INDICATOR));
}

bool IsAssetNameAnMsgChannel(const std::string& name)
{
    return IsAssetNameValid(name) && std::regex_match(name, MSG_CHANNEL_INDICATOR);
}

// TODO get the string translated below
bool IsTypeCheckNameValid(const AssetType type, const std::string& name, std::string& error)
{
    if (type == AssetType::UNIQUE) {
        if (name.size() > MAX_NAME_LENGTH) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH); return false; }
        std::vector<std::string> parts;
        boost::split(parts, name, boost::is_any_of(UNIQUE_TAG_DELIMITER));
        bool valid = IsNameValidBeforeTag(parts.front()) && IsUniqueTagValid(parts.back());
        if (!valid) { error = "Unique name contains invalid characters (Valid characters are: A-Z a-z 0-9 @ $ % & * ( ) [ ] { } _ . ? : -)";  return false; }
        return true;
    } else if (type == AssetType::MSGCHANNEL) {
        if (name.size() > MAX_NAME_LENGTH) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH); return false; }
        std::vector<std::string> parts;
        boost::split(parts, name, boost::is_any_of(MSG_CHANNEL_TAG_DELIMITER));
        bool valid = IsNameValidBeforeTag(parts.front()) && IsMsgChannelTagValid(parts.back());
        if (parts.back().size() > MAX_CHANNEL_NAME_LENGTH) { error = "Channel name is greater than max length of " + std::to_string(MAX_CHANNEL_NAME_LENGTH); return false; }
        if (!valid) { error = "Message Channel name contains invalid characters (Valid characters are: A-Z 0-9 _ .) (special characters can't be the first or last characters)";  return false; }
        return true;
    } else if (type == AssetType::OWNER) {
        if (name.size() > MAX_NAME_LENGTH) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH); return false; }
        bool valid = IsNameValidBeforeTag(name.substr(0, name.size() - 1));
        if (!valid) { error = "Owner name contains invalid characters (Valid characters are: A-Z 0-9 _ .) (special characters can't be the first or last characters)";  return false; }
        return true;
    } else if (type == AssetType::VOTE) {
        if (name.size() > MAX_NAME_LENGTH) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH); return false; }
        std::vector<std::string> parts;
        boost::split(parts, name, boost::is_any_of(VOTE_TAG_DELIMITER));
        bool valid = IsNameValidBeforeTag(parts.front()) && IsVoteTagValid(parts.back());
        if (!valid) { error = "Vote name contains invalid characters (Valid characters are: A-Z 0-9 _ .) (special characters can't be the first or last characters)";  return false; }
        return true;
    } else if (type == AssetType::QUALIFIER || type == AssetType::SUB_QUALIFIER) {
        if (name.size() > MAX_NAME_LENGTH) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH); return false; }
        bool valid = IsQualifierNameValidBeforeTag(name);
        if (!valid) { error = "Qualifier name must start with '#' followed by at least 3 characters (valid characters are: A-Z 0-9 _ .; _ and . can't be the first or last characters)";  return false; }
        return true;
    } else if (type == AssetType::RESTRICTED) {
        if (name.size() > MAX_NAME_LENGTH) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH); return false; }
        bool valid = IsRestrictedNameValid(name);
        if (!valid) { error = "Restricted name contains invalid characters (Valid characters are: A-Z 0-9 _ .) ($ must be the first character, _ . special characters can't be the first or last characters)";  return false; }
        return true;
    } else if (type == AssetType::MINEABLE) {
        // What follows the "&" is the name of a root or sub-asset that can exist, so that it has an owner token:
        // up to MAX_NAME_LENGTH - 1 characters (the "&" takes the room of the "!"), any sub-asset depth
        std::string baseError;
        if (name.size() < 2 || name[0] != '&') { error = "Mineable asset names start with &"; return false; }
        const std::string base = name.substr(1);
        bool valid = IsTypeCheckNameValid(IsAssetNameASubasset(base) ? AssetType::SUB : AssetType::ROOT, base, baseError);
        if (!valid) { error = "Invalid mineable asset name: " + baseError; return false; }
        return true;
    } else if (type == AssetType::VAULT) {
        // As for mineable names: the base is a root or sub-asset name that can have an owner token
        std::string baseError;
        if (name.size() < 2 || name[0] != '^') { error = "Vault asset names start with ^"; return false; }
        const std::string base = name.substr(1);
        bool valid = IsTypeCheckNameValid(IsAssetNameASubasset(base) ? AssetType::SUB : AssetType::ROOT, base, baseError);
        if (!valid) { error = "Invalid vault asset name: " + baseError; return false; }
        return true;
    } else {
        if (name.size() > MAX_NAME_LENGTH - 1) { error = "Name is greater than max length of " + std::to_string(MAX_NAME_LENGTH - 1); return false; }  //Assets and sub-assets need to leave one extra char for OWNER indicator
        if (!IsAssetNameASubasset(name) && name.size() < MIN_ASSET_LENGTH) { error = "Name must be contain " + std::to_string(MIN_ASSET_LENGTH) + " characters"; return false; }
        bool valid = IsNameValidBeforeTag(name);
        if (!valid && IsAssetNameASubasset(name) && name.size() < 3) { error = "Name must have at least 3 characters (Valid characters are: A-Z 0-9 _ .)";  return false; }
        if (!valid) { error = "Name contains invalid characters (Valid characters are: A-Z 0-9 _ .) (special characters can't be the first or last characters)";  return false; }
        return true;
    }
}

std::string RestrictedNameToOwnerName(const std::string& name)
{
    if (!IsAssetNameAnRestricted(name)) {
        return "";
    }

    std::string temp_owner = name.substr(1,name.length());
    temp_owner = temp_owner + OWNER_TAG;

    return temp_owner;
}

std::string GetParentName(const std::string& name)
{
    AssetType type;
    if (!IsAssetNameValid(name, type))
        return "";

    auto index = std::string::npos;
    if (type == AssetType::SUB) {
        index = name.find_last_of(SUB_NAME_DELIMITER);
    } else if (type == AssetType::UNIQUE) {
        index = name.find_last_of(UNIQUE_TAG_DELIMITER);
    } else if (type == AssetType::MSGCHANNEL) {
        index = name.find_last_of(MSG_CHANNEL_TAG_DELIMITER);
    } else if (type == AssetType::VOTE) {
        index = name.find_last_of(VOTE_TAG_DELIMITER);
    } else if (type == AssetType::ROOT) {
        return name;
    } else if (type == AssetType::QUALIFIER) {
        return name;
    } else if (type == AssetType::SUB_QUALIFIER) {
        index = name.find_last_of(SUB_NAME_DELIMITER);
    } else if (type == AssetType::RESTRICTED) {
        return name;
    }

    if (std::string::npos != index)
    {
        return name.substr(0, index);
    }

    return name;
}

std::string GetUniqueAssetName(const std::string& parent, const std::string& tag)
{
    std::string unique = parent + "#" + tag;

    AssetType type;
    if (!IsAssetNameValid(unique, type)) {
        return "";
    }

    if (type != AssetType::UNIQUE)
        return "";

    return unique;
}

bool IsAssetAuthName(const std::string& name)
{
    // Both kinds have a supply of exactly one and can't be divided or reissued, so whoever holds the
    // token holds all of it. Every other kind can have several holders at once.
    AssetType type = AssetType::INVALID;
    return IsAssetNameValid(name, type) && (type == AssetType::OWNER || type == AssetType::UNIQUE);
}

CAssetAuthPreimage::CAssetAuthPreimage(const uint8_t& nRequired, const std::vector<std::string>& vOwnerAssetNames)
{
    SetNull();
    this->nRequired = nRequired;
    this->vOwnerAssetNames = vOwnerAssetNames;
}

bool CAssetAuthPreimage::IsValid(std::string& strError) const
{
    strError = "";

    if (nRequired < 1) {
        strError = "Invalid parameter: required number of owner assets must be at least 1";
        return false;
    }

    if (vOwnerAssetNames.empty()) {
        strError = "Invalid parameter: list of owner asset names can't be empty";
        return false;
    }

    if (vOwnerAssetNames.size() > MAX_ASSET_AUTH_NAMES) {
        strError = strprintf("Invalid parameter: list of owner asset names can't contain more than %d names", MAX_ASSET_AUTH_NAMES);
        return false;
    }

    if (nRequired > vOwnerAssetNames.size()) {
        strError = "Invalid parameter: required number of owner assets can't be larger than the number of owner asset names";
        return false;
    }

    // Names must be valid owner or unique asset names, sorted ascending (by unsigned byte) and
    // unique so that a given set of names always serializes to the same preimage and hash
    for (size_t i = 0; i < vOwnerAssetNames.size(); i++) {
        if (!IsAssetAuthName(vOwnerAssetNames[i])) {
            strError = strprintf("Invalid parameter: %s is not a valid owner or unique asset name", vOwnerAssetNames[i]);
            return false;
        }

        if (i > 0) {
            if (vOwnerAssetNames[i] == vOwnerAssetNames[i - 1]) {
                strError = strprintf("Invalid parameter: duplicate owner asset name %s", vOwnerAssetNames[i]);
                return false;
            }
            if (vOwnerAssetNames[i] < vOwnerAssetNames[i - 1]) {
                strError = "Invalid parameter: owner asset names must be sorted in ascending order";
                return false;
            }
        }
    }

    // The preimage must fit in a single scriptSig push
    CDataStream ssPreimage(SER_NETWORK, PROTOCOL_VERSION);
    ssPreimage << *this;
    if (ssPreimage.size() > MAX_SCRIPT_ELEMENT_SIZE) {
        strError = strprintf("Invalid parameter: serialized preimage is larger than the max script element size of %d bytes", MAX_SCRIPT_ELEMENT_SIZE);
        return false;
    }

    return true;
}

uint160 CAssetAuthPreimage::GetHash() const
{
    CDataStream ssPreimage(SER_NETWORK, PROTOCOL_VERSION);
    ssPreimage << *this;
    return Hash160(ssPreimage.begin(), ssPreimage.end());
}

void CAssetAuthPreimage::ConstructTransaction(CScript& script) const
{
    script.clear();
    uint160 hash = GetHash();
    script << OP_DUP << OP_HASH160 << ToByteVector(hash) << OP_EQUAL << OP_NIP;
}

/**
 * Structural pre-scan of a serialized preimage payload.
 *
 * Walks the compactsize framing (threshold byte, name count, per-name lengths)
 * without constructing any strings so that hostile length prefixes cannot cause
 * large allocations before the payload is known to be consistent. Enforces:
 *  - total size <= MAX_SCRIPT_ELEMENT_SIZE (a legal script push),
 *  - declared lengths fit within the remaining bytes,
 *  - exact consumption (no trailing data).
 * Acceptance is a superset-free mirror of what CDataStream would decode; any
 * payload accepted here decodes with strictly bounded allocations.
 */
bool AssetAuthPreimageFramingValid(const std::vector<unsigned char>& vchPreimage, std::string& strError)
{
    auto fail = [&strError](const std::string& msg) { strError = msg; return false; };

    if (vchPreimage.empty())
        return fail("preimage payload is empty");
    if (vchPreimage.size() > MAX_SCRIPT_ELEMENT_SIZE)
        return fail(strprintf("preimage payload too large (%d > %d bytes)", vchPreimage.size(), MAX_SCRIPT_ELEMENT_SIZE));

    size_t i = 1; // skip the threshold byte; its range is checked by IsValid
    auto readCompactSize = [&](uint64_t& nSizeRet) -> bool {
        if (i >= vchPreimage.size())
            return false;
        uint64_t nSize = vchPreimage[i++];
        if (nSize == 253) {
            if (vchPreimage.size() - i < 2)
                return false;
            nSize = (uint64_t)vchPreimage[i] | ((uint64_t)vchPreimage[i + 1] << 8);
            i += 2;
        } else if (nSize == 254) {
            if (vchPreimage.size() - i < 4)
                return false;
            nSize = (uint64_t)vchPreimage[i] | ((uint64_t)vchPreimage[i + 1] << 8) |
                    ((uint64_t)vchPreimage[i + 2] << 16) | ((uint64_t)vchPreimage[i + 3] << 24);
            i += 4;
        } else if (nSize == 255) {
            if (vchPreimage.size() - i < 8)
                return false;
            nSize = (uint64_t)vchPreimage[i] | ((uint64_t)vchPreimage[i + 1] << 8) |
                    ((uint64_t)vchPreimage[i + 2] << 16) | ((uint64_t)vchPreimage[i + 3] << 24) |
                    ((uint64_t)vchPreimage[i + 4] << 32) | ((uint64_t)vchPreimage[i + 5] << 40) |
                    ((uint64_t)vchPreimage[i + 6] << 48) | ((uint64_t)vchPreimage[i + 7] << 56);
            i += 8;
        }
        nSizeRet = nSize;
        return true;
    };

    uint64_t nCount = 0;
    if (!readCompactSize(nCount))
        return fail("truncated preimage: missing owner asset name count");
    if (nCount > MAX_ASSET_AUTH_NAMES)
        return fail(strprintf("preimage declares too many owner assets (%d > %d)", nCount, MAX_ASSET_AUTH_NAMES));

    for (uint64_t k = 0; k < nCount; k++) {
        uint64_t nLen = 0;
        if (!readCompactSize(nLen))
            return fail("truncated preimage: missing owner asset name length");
        if (nLen > vchPreimage.size() - i)
            return fail("truncated preimage: declared name length exceeds payload");
        i += (size_t)nLen;
    }

    if (i != vchPreimage.size())
        return fail("preimage payload has trailing data");

    return true;
}

bool AssetAuthPreimageStrictFromRaw(const std::vector<unsigned char>& vchPreimage, CAssetAuthPreimage& preimage, std::string& strError)
{
    // F-07: single strict ingress used by every RPC/wallet/resolver path so
    // decoding semantics match the consensus parser exactly.
    if (!AssetAuthPreimageFramingValid(vchPreimage, strError))
        return false;

    CDataStream ssPreimage(vchPreimage, SER_NETWORK, PROTOCOL_VERSION);
    try {
        ssPreimage >> preimage;
    } catch (const std::exception& e) {
        // Preserves specifics such as non-canonical CompactSize rejections.
        strError = std::string("preimage failed to deserialize: ") + e.what();
        return false;
    }

    std::string strValidError;
    if (!preimage.IsValid(strValidError)) {
        strError = strValidError;
        return false;
    }

    // Canonical form check: reject payloads that only decode with trailing or
    // non-canonical encodings by requiring byte-identical re-serialization.
    CDataStream ssCanon(SER_NETWORK, PROTOCOL_VERSION);
    ssCanon << preimage;
    if (std::vector<unsigned char>(ssCanon.begin(), ssCanon.end()) != vchPreimage) {
        strError = "preimage payload is not in canonical serialized form";
        return false;
    }
    return true;
}

std::string GetAssetOwnerName(const std::string& name)
{
    if (IsAssetNameAnRestricted(name))
        return RestrictedNameToOwnerName(name);

    return name + OWNER_TAG;
}
