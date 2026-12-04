// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <assets/names.h>

#include <assets/assets.h>
#include <assets/assetdb.h>
#include <addressindex.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <policy/feerate.h>
#include <rpc/protocol.h>
#include <script/standard.h>
#include <txmempool.h>
#include <undo.h>
#include <util.h>
#include <utilstrencodings.h>
#include <validation.h>

#ifdef ENABLE_WALLET
#include <wallet/wallet.h>
#endif

#include <algorithm>
#include <set>

namespace names {

static std::string Join(const std::vector<std::string>& v, const std::string& sep)
{
    std::string out;
    for (size_t i = 0; i < v.size(); i++) out += (i ? sep : "") + v[i];
    return out;
}

std::string NameSuffix()
{
    return "." + CURRENCY_UNIT;
}

static std::string Trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string UpperAscii(std::string s)
{
    for (auto& c : s)
        if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
    return s;
}

/** A-Z 0-9 _; not starting or ending with "_"; no "__". */
static bool IsLabelText(const std::string& s)
{
    if (s.empty()) return false;
    for (char c : s) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    if (s.front() == '_' || s.back() == '_') return false;
    if (s.find("__") != std::string::npos) return false;
    return true;
}

static size_t MaxLabelLength()
{
    return MAX_NAME_ROOT_LENGTH - NameSuffix().size();
}

bool LooksLikeName(const std::string& text)
{
    std::string t = UpperAscii(Trim(text));
    std::string root = t.substr(0, t.find('/'));
    const std::string suffix = NameSuffix();
    return root.size() > suffix.size() && root.compare(root.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string NameRoot(const std::string& canonical)
{
    return canonical.substr(0, canonical.find('/'));
}

std::string OwnerTokenOf(const std::string& canonical)
{
    return canonical + OWNER_TAG;
}

bool IsNameOwnerToken(const std::string& assetName)
{
    if (assetName.size() < 2 || assetName.back() != '!') return false;
    std::string base = assetName.substr(0, assetName.size() - 1);
    std::string canonical, err;
    return ParseName(base, canonical, err) && canonical == base;
}

// UTF-8 code points that look like ASCII letters or digits. Not a full Unicode confusables table: the scripts people
// paste by mistake or on purpose (Cyrillic, Greek, full-width forms, a few letter-like symbols).
static const std::map<uint32_t, char>& LookalikeTable()
{
    static const std::map<uint32_t, char> table = {
        // Cyrillic capitals
        {0x0410, 'A'}, {0x0412, 'B'}, {0x0415, 'E'}, {0x041A, 'K'}, {0x041C, 'M'}, {0x041D, 'H'}, {0x041E, 'O'},
        {0x0420, 'P'}, {0x0421, 'C'}, {0x0422, 'T'}, {0x0423, 'Y'}, {0x0425, 'X'}, {0x0405, 'S'}, {0x0406, 'I'},
        {0x0408, 'J'}, {0x04AE, 'Y'}, {0x04C0, 'I'}, {0x0417, '3'},
        // Cyrillic small
        {0x0430, 'A'}, {0x0432, 'B'}, {0x0435, 'E'}, {0x043A, 'K'}, {0x043C, 'M'}, {0x043D, 'H'}, {0x043E, 'O'},
        {0x0440, 'P'}, {0x0441, 'C'}, {0x0442, 'T'}, {0x0443, 'Y'}, {0x0445, 'X'}, {0x0455, 'S'}, {0x0456, 'I'},
        {0x0458, 'J'}, {0x04CF, 'L'}, {0x0501, 'D'}, {0x051B, 'Q'}, {0x051D, 'W'},
        // Greek capitals and small
        {0x0391, 'A'}, {0x0392, 'B'}, {0x0395, 'E'}, {0x0396, 'Z'}, {0x0397, 'H'}, {0x0399, 'I'}, {0x039A, 'K'},
        {0x039C, 'M'}, {0x039D, 'N'}, {0x039F, 'O'}, {0x03A1, 'P'}, {0x03A4, 'T'}, {0x03A5, 'Y'}, {0x03A7, 'X'},
        {0x03B1, 'A'}, {0x03B9, 'I'}, {0x03BA, 'K'}, {0x03BD, 'V'}, {0x03BF, 'O'}, {0x03C1, 'P'}, {0x03C4, 'T'},
        {0x03C5, 'U'}, {0x03C7, 'X'},
        // Latin lookalikes
        {0x0131, 'I'}, {0x0130, 'I'}, {0x01C0, 'L'}, {0x0261, 'G'}, {0x1E9E, 'B'}, {0x00DF, 'B'},
        {0x2160, 'I'}, {0x2164, 'V'}, {0x2169, 'X'}, {0x216C, 'L'}, {0x216D, 'C'}, {0x216E, 'D'}, {0x216F, 'M'},
        {0x2170, 'I'}, {0x2174, 'V'}, {0x2179, 'X'}, {0x217C, 'L'}, {0x217D, 'C'}, {0x217E, 'D'}, {0x217F, 'M'},
        {0x2024, '.'}, {0xFF0E, '.'}, {0x3002, '.'}, {0x2215, '/'}, {0x2044, '/'}, {0xFF0F, '/'},
        {0x2010, '_'}, {0x2011, '_'}, {0x2013, '_'}, {0xFF3F, '_'},
    };
    return table;
}

std::string AsciiLookalike(const std::string& utf8, int& nForeign)
{
    nForeign = 0;
    std::string out;
    bool fAnyNonAscii = false;
    for (size_t i = 0; i < utf8.size();) {
        unsigned char c = utf8[i];
        uint32_t cp = 0;
        size_t len = 1;
        if (c < 0x80) { cp = c; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { return ""; }
        if (i + len > utf8.size()) return "";
        for (size_t k = 1; k < len; k++) {
            unsigned char cc = utf8[i + k];
            if ((cc & 0xC0) != 0x80) return "";
            cp = (cp << 6) | (cc & 0x3F);
        }
        i += len;
        if (cp < 0x80) { out += (char)cp; continue; }
        fAnyNonAscii = true;
        nForeign++;
        // Full-width ASCII block
        if (cp >= 0xFF01 && cp <= 0xFF5E) { out += (char)(cp - 0xFF01 + 0x21); continue; }
        auto it = LookalikeTable().find(cp);
        if (it == LookalikeTable().end()) return "";
        out += it->second;
    }
    if (!fAnyNonAscii) return "";
    return UpperAscii(out);
}

bool ParseName(const std::string& input, std::string& canonical, std::string& strError)
{
    std::string t = Trim(input);
    for (unsigned char c : t) {
        if (c >= 0x80) {
            int nForeign = 0;
            std::string look = AsciiLookalike(t, nForeign);
            if (!look.empty())
                strError = strprintf("Not a name: %d character(s) are not A-Z, 0-9 or _ although they look like it; the text looks like %s", nForeign, look);
            else
                strError = "Not a name: only A-Z, 0-9, _ and one suffix are allowed";
            return false;
        }
    }
    t = UpperAscii(t);
    if (!LooksLikeName(t)) {
        strError = strprintf("Not a name: names end in %s (like ALICE%s)", NameSuffix(), NameSuffix());
        return false;
    }
    std::string root = NameRoot(t);
    std::string label = root.substr(0, root.size() - NameSuffix().size());
    if (!IsLabelText(label)) {
        strError = "Not a name: the part before " + NameSuffix() + " is A-Z, 0-9 and _ only (no dot, no _ at either end, no __)";
        return false;
    }
    if (label.size() > MaxLabelLength()) {
        strError = strprintf("Not a name: at most %u characters before %s", MaxLabelLength(), NameSuffix());
        return false;
    }
    AssetType type;
    std::string err;
    if (!IsAssetNameValid(root, type, err) || type != AssetType::ROOT) {
        strError = "Not a name: " + root + " is not a valid root asset name" + (err.empty() ? "" : " (" + err + ")");
        return false;
    }
    if (t.size() > root.size()) {
        std::string rest = t.substr(root.size() + 1);
        size_t pos = 0;
        while (true) {
            size_t next = rest.find('/', pos);
            std::string part = rest.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            if (!IsLabelText(part)) {
                strError = "Not a name: each part after / is A-Z, 0-9 and _ only (no dot, no _ at either end, no __)";
                return false;
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
        if (!IsAssetNameValid(t, type, err) || type != AssetType::SUB) {
            strError = "Not a name: " + t + " is not a valid sub-asset name" + (err.empty() ? "" : " (" + err + ")");
            return false;
        }
    }
    canonical = t;
    return true;
}

std::string Skeleton(const std::string& text)
{
    std::string t = UpperAscii(text);
    std::string s;
    for (size_t i = 0; i < t.size(); i++) {
        if (i + 1 < t.size() && t[i] == 'R' && t[i + 1] == 'N') { s += 'M'; i++; continue; }
        if (i + 1 < t.size() && t[i] == 'V' && t[i + 1] == 'V') { s += 'W'; i++; continue; }
        switch (t[i]) {
            case '0': s += 'O'; break;
            case '1': case 'L': s += 'I'; break;
            case '5': s += 'S'; break;
            case '2': s += 'Z'; break;
            case '8': s += 'B'; break;
            case '6': s += 'G'; break;
            default: s += t[i];
        }
    }
    return s;
}

static const std::vector<std::string>& Expansions(char c)
{
    static const std::map<char, std::vector<std::string>> table = {
        {'O', {"O", "0"}}, {'I', {"I", "1", "L"}}, {'S', {"S", "5"}}, {'Z', {"Z", "2"}}, {'B', {"B", "8"}},
        {'G', {"G", "6"}}, {'M', {"M", "RN"}}, {'W', {"W", "VV"}},
    };
    static std::map<char, std::vector<std::string>> single;
    auto it = table.find(c);
    if (it != table.end()) return it->second;
    auto& v = single[c];
    if (v.empty()) v.push_back(std::string(1, c));
    return v;
}

static void Expand(const std::string& skel, size_t pos, const std::string& cur, const std::string& self, size_t nMax,
                   std::vector<std::string>& out, bool& fTruncated)
{
    if (fTruncated) return;
    if (pos == skel.size()) {
        if (cur != self && IsLabelText(cur)) {
            if (out.size() >= nMax) { fTruncated = true; return; }
            out.push_back(cur);
        }
        return;
    }
    for (const auto& e : Expansions(skel[pos])) {
        Expand(skel, pos + 1, cur + e, self, nMax, out, fTruncated);
        if (fTruncated) return;
    }
}

std::vector<std::string> ConfusableVariants(const std::string& label, size_t nMax, bool& fTruncated)
{
    fTruncated = false;
    std::vector<std::string> out;
    std::string self = UpperAscii(label);
    Expand(Skeleton(self), 0, "", self, nMax, out, fTruncated);
    return out;
}

bool AreConfusable(const std::string& a, const std::string& b)
{
    std::string ua = UpperAscii(a), ub = UpperAscii(b);
    return ua != ub && Skeleton(ua) == Skeleton(ub);
}

// Records

static bool IsChainCode(const std::string& s)
{
    if (s.size() < 2 || s.size() > 10) return false;
    for (char c : s)
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    return true;
}

static bool IsForeignAddressText(const std::string& s)
{
    if (s.empty()) return false;
    for (unsigned char c : s)
        if (c < 0x21 || c > 0x7e) return false;
    return true;
}

bool EncodeRecord(const NameRecord& record, std::vector<unsigned char>& data, std::string& strError)
{
    data.assign(RECORD_MAGIC, RECORD_MAGIC + 3);
    data.push_back(RECORD_VERSION);
    if (record.fHasAddress) {
        CTxDestination dest = DecodeDestination(record.address);
        unsigned char kind;
        uint160 h;
        if (auto k = boost::get<CKeyID>(&dest)) { kind = 0; h = *k; }
        else if (auto s = boost::get<CScriptID>(&dest)) { kind = 1; h = *s; }
        else if (auto a = boost::get<CAssetAuthID>(&dest)) { kind = 2; h = *a; }
        else { strError = "Record: not an address of this chain: " + record.address; return false; }
        data.push_back(RECORD_ADDR);
        data.push_back(21);
        data.push_back(kind);
        data.insert(data.end(), h.begin(), h.end());
    }
    for (const auto& x : record.xaddr) {
        if (!IsChainCode(x.first)) { strError = "Record: a chain code is 2 to 10 of A-Z and 0-9: " + x.first; return false; }
        if (!IsForeignAddressText(x.second)) { strError = "Record: the address for " + x.first + " must be printable ASCII without spaces"; return false; }
        std::string v = x.first + ":" + x.second;
        if (v.size() > 255) { strError = "Record: entry too long"; return false; }
        data.push_back(RECORD_XADDR);
        data.push_back((unsigned char)v.size());
        data.insert(data.end(), v.begin(), v.end());
    }
    if (!record.hash.empty()) {
        std::string raw = DecodeAssetData(record.hash);
        if (raw.size() == 34 && (raw[0] != 0x12 || raw[1] != 0x20)) raw.clear();
        if (raw.size() != 34 && raw.size() != 32) { strError = "Record: hash must be an IPFS CIDv0 (Qm...) or a txid"; return false; }
        data.push_back(RECORD_HASH);
        data.push_back((unsigned char)raw.size());
        data.insert(data.end(), raw.begin(), raw.end());
    }
    if (data.size() > MAX_RECORD_BYTES) {
        strError = strprintf("Record: %u bytes, at most %u fit in one transaction; put the rest in an IPFS record and give its hash", data.size(), MAX_RECORD_BYTES);
        return false;
    }
    return true;
}

bool DecodeRecord(const std::vector<unsigned char>& data, NameRecord& record, std::string& strError)
{
    record = NameRecord();
    if (data.size() < 4 || !std::equal(RECORD_MAGIC, RECORD_MAGIC + 3, data.begin())) { strError = "no record magic"; return false; }
    if (data[3] != RECORD_VERSION) { strError = strprintf("record version %d not known", data[3]); return false; }
    if (data.size() > MAX_RECORD_BYTES) { strError = "record too long"; return false; }
    size_t i = 4;
    std::set<unsigned char> seen;
    while (i < data.size()) {
        if (i + 2 > data.size()) { strError = "entry cut short"; return false; }
        unsigned char type = data[i], len = data[i + 1];
        i += 2;
        if (i + len > data.size()) { strError = "entry longer than the record"; return false; }
        std::vector<unsigned char> v(data.begin() + i, data.begin() + i + len);
        i += len;
        if (type == RECORD_ADDR) {
            if (seen.count(type)) { strError = "two address entries"; return false; }
            if (len != 21 || v[0] > 2) { strError = "bad address entry"; return false; }
            uint160 h;
            std::copy(v.begin() + 1, v.end(), h.begin());
            CTxDestination dest;
            if (v[0] == 0) dest = CKeyID(h);
            else if (v[0] == 1) dest = CScriptID(h);
            else dest = CAssetAuthID(h);
            record.fHasAddress = true;
            record.address = EncodeDestination(dest);
        } else if (type == RECORD_XADDR) {
            std::string s(v.begin(), v.end());
            size_t colon = s.find(':');
            if (colon == std::string::npos || !IsChainCode(s.substr(0, colon)) || !IsForeignAddressText(s.substr(colon + 1))) {
                strError = "bad other-chain entry"; return false;
            }
            if (record.xaddr.count(s.substr(0, colon))) { strError = "two entries for chain " + s.substr(0, colon); return false; }
            record.xaddr[s.substr(0, colon)] = s.substr(colon + 1);
        } else if (type == RECORD_HASH) {
            if (seen.count(type)) { strError = "two hash entries"; return false; }
            if (len == 34 && v[0] == 0x12 && v[1] == 0x20) {
                record.hash = EncodeAssetData(std::string(v.begin(), v.end()));
                record.fHashIsTxid = false;
            } else if (len == 32) {
                record.hash = HexStr(v);
                record.fHashIsTxid = true;
            } else { strError = "bad hash entry"; return false; }
        } else {
            record.unknownTypes.push_back(type);
        }
        seen.insert(type);
    }
    return true;
}

bool RecordScript(const NameRecord& record, CScript& script, std::string& strError)
{
    std::vector<unsigned char> data;
    if (!EncodeRecord(record, data, strError)) return false;
    script = CScript() << OP_RETURN << data;
    return true;
}

bool IsRecordScript(const CScript& script, std::vector<unsigned char>& data)
{
    if (script.size() < 2 || script[0] != OP_RETURN) return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype op;
    std::vector<unsigned char> v;
    if (!script.GetOp(pc, op, v) || op > OP_PUSHDATA4 || pc != script.end()) return false;
    if (v.size() < 3 || !std::equal(RECORD_MAGIC, RECORD_MAGIC + 3, v.begin())) return false;
    data = v;
    return true;
}

std::string RecordStatusString(RecordStatus status)
{
    switch (status) {
        case RecordStatus::NONE: return "none";
        case RecordStatus::VALID: return "valid";
        case RecordStatus::NOT_SELF_MOVE: return "ignored_not_set_by_holder";
        case RecordStatus::AMBIGUOUS: return "ignored_ambiguous";
        case RecordStatus::BAD_FORMAT: return "ignored_bad_format";
        case RecordStatus::UNVERIFIABLE: return "unverifiable";
        case RecordStatus::NEEDS_INDEX: return "unknown_needs_addressindex";
    }
    return "unknown";
}

static bool SameDestination(const CScript& a, const CScript& b)
{
    CTxDestination da, db;
    if (!ExtractDestination(a, da, true) || !ExtractDestination(b, db, true)) return false;
    return IsValidDestination(da) && da == db;
}

RecordStatus RecordFromTransaction(const CTransaction& tx, unsigned int nOut, const std::string& ownerToken,
                                   const std::vector<CTxOut>* pvPrevOuts, NameRecord& record, std::string& strDetail)
{
    record = NameRecord();
    std::vector<unsigned char> payload;
    int nRecords = 0, nNameOwners = 0;
    for (const auto& out : tx.vout) {
        std::vector<unsigned char> v;
        if (IsRecordScript(out.scriptPubKey, v)) { nRecords++; payload = v; continue; }
        std::string name;
        CAmount amount;
        // An owner token created here (a sub-name's, by its issuance) carries no record and doesn't make the record ambiguous
        if (GetAssetInfoFromScript(out.scriptPubKey, name, amount, true) && IsNameOwnerToken(name) && !IsScriptOwnerAsset(out.scriptPubKey, true)) nNameOwners++;
    }
    if (nRecords == 0) return RecordStatus::NONE;
    if (nRecords > 1) { strDetail = "more than one record in the transaction"; return RecordStatus::AMBIGUOUS; }
    if (nNameOwners > 1) { strDetail = "the transaction moves the owner tokens of more than one name"; return RecordStatus::AMBIGUOUS; }
    if (nOut >= tx.vout.size()) { strDetail = "owner-token output not in the transaction"; return RecordStatus::UNVERIFIABLE; }
    if (tx.IsCoinBase()) { strDetail = "coinbase"; return RecordStatus::NOT_SELF_MOVE; }
    if (!pvPrevOuts || pvPrevOuts->size() != tx.vin.size()) { strDetail = "the spent outputs are not known here (pruned?)"; return RecordStatus::UNVERIFIABLE; }
    bool fFromSame = false, fSpentOwner = false;
    for (const auto& prev : *pvPrevOuts) {
        std::string name;
        CAmount amount;
        if (GetAssetInfoFromScript(prev.scriptPubKey, name, amount, true) && name == ownerToken) {
            fSpentOwner = true;
            if (SameDestination(prev.scriptPubKey, tx.vout[nOut].scriptPubKey)) fFromSame = true;
        }
    }
    if (!fSpentOwner) { strDetail = "the owner token was created in this transaction, not moved"; return RecordStatus::NOT_SELF_MOVE; }
    if (!fFromSame) { strDetail = "the owner token came from another address; a record counts only when the holder sends the owner token to the same address"; return RecordStatus::NOT_SELF_MOVE; }
    std::string err;
    if (!DecodeRecord(payload, record, err)) { strDetail = err; record = NameRecord(); return RecordStatus::BAD_FORMAT; }
    return RecordStatus::VALID;
}

// Resolution

static bool FindHolderFromIndex(const std::string& ownerToken, std::string& holder)
{
    std::map<std::string, CAmount> holders;
    std::vector<std::pair<std::string, CAmount> > vec;
    int nTotal = 0;
    if (!passetsdb || !passetsdb->AssetAddressDir(vec, nTotal, false, ownerToken, 1000, 0)) return false;
    for (const auto& p : vec) holders[p.first] = p.second;
    if (passets) {
        for (const auto& p : passets->mapAssetsAddressAmount)
            if (p.first.first == ownerToken) holders[p.first.second] = p.second;
    }
    for (const auto& h : holders) {
        if (h.second > 0) { holder = h.first; return true; }
    }
    return false;
}

std::vector<std::string> FindConfusableNames(const std::string& canonical, bool& fTruncated)
{
    AssertLockHeld(cs_main);
    fTruncated = false;
    std::vector<std::string> found;
    if (!passets) return found;
    std::string root = NameRoot(canonical);
    std::string label = root.substr(0, root.size() - NameSuffix().size());
    std::string tail = canonical.substr(root.size());
    bool fTrunc = false;
    for (const auto& v : ConfusableVariants(label, MAX_CONFUSABLE_LOOKUPS, fTrunc)) {
        if (v.size() > MaxLabelLength()) continue;
        std::string name = v + NameSuffix() + tail;
        CNewAsset asset;
        if (passets->GetAssetMetaDataIfExists(name, asset)) found.push_back(name);
    }
    fTruncated |= fTrunc;
    size_t slash = canonical.rfind('/');
    if (slash != std::string::npos) {
        std::string parent = canonical.substr(0, slash);
        for (const auto& v : ConfusableVariants(canonical.substr(slash + 1), MAX_CONFUSABLE_LOOKUPS, fTrunc)) {
            std::string name = parent + "/" + v;
            CNewAsset asset;
            if (passets->GetAssetMetaDataIfExists(name, asset)) found.push_back(name);
        }
        fTruncated |= fTrunc;
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return found;
}

bool ResolveName(const std::string& input, CWallet* pwallet, NameResolution& res, int& nCode, std::string& strError)
{
    res = NameResolution();
    std::string canonical;
    if (!ParseName(input, canonical, strError)) { nCode = RPC_INVALID_ADDRESS_OR_KEY; return false; }
    res.name = canonical;
    res.ownerToken = OwnerTokenOf(canonical);

    LOCK(cs_main);
    if (!passets) { nCode = RPC_DATABASE_ERROR; strError = "Asset cache not available"; return false; }
    res.confusables = FindConfusableNames(canonical, res.fConfusablesTruncated);

    CNewAsset asset;
    if (!passets->GetAssetMetaDataIfExists(canonical, asset)) {
        nCode = RPC_INVALID_ADDRESS_OR_KEY;
        strError = "Name not registered: " + canonical;
        if (!res.confusables.empty()) strError += " (registered names that look alike: " + Join(res.confusables, ", ") + ")";
        return false;
    }
    res.fExists = true;
    res.fReissuable = asset.nReissuable != 0;
    res.fHasIpfs = asset.nHasIPFS != 0;
    if (res.fHasIpfs) res.ipfsHash = EncodeAssetData(asset.strIPFSHash);

    bool fOutpoint = false;
#ifdef ENABLE_WALLET
    if (pwallet) {
        LOCK(pwallet->cs_wallet);
        std::map<std::string, std::vector<COutput> > mapAssetCoins;
        pwallet->AvailableAssets(mapAssetCoins, false, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 1);
        auto it = mapAssetCoins.find(res.ownerToken);
        if (it != mapAssetCoins.end() && !it->second.empty()) {
            const COutput& o = it->second.front();
            CTxDestination dest;
            if (ExtractDestination(o.tx->tx->vout[o.i].scriptPubKey, dest, true)) {
                res.holder = EncodeDestination(dest);
                res.ownerOutpoint = COutPoint(o.tx->GetHash(), o.i);
                res.fMine = true;
                fOutpoint = true;
            }
        }
        if (!fOutpoint) {
            // The wallet's own view: an owner token of this wallet that an unconfirmed transaction spends is not "available",
            // but its confirmed output is still the one that counts
            for (const auto& entry : pwallet->mapWallet) {
                const CWalletTx& wtx = entry.second;
                if (wtx.GetDepthInMainChain() < 1) continue;
                for (unsigned int i = 0; i < wtx.tx->vout.size() && !fOutpoint; i++) {
                    std::string strAsset;
                    CAmount nAmount = 0;
                    if (!GetAssetInfoFromScript(wtx.tx->vout[i].scriptPubKey, strAsset, nAmount) || strAsset != res.ownerToken) continue;
                    const COutPoint op(wtx.GetHash(), i);
                    Coin c;
                    CTxDestination dest;
                    if (!pcoinsTip->GetCoin(op, c) || !ExtractDestination(wtx.tx->vout[i].scriptPubKey, dest, true)) continue;
                    res.holder = EncodeDestination(dest);
                    res.ownerOutpoint = op;
                    res.fMine = IsMine(*pwallet, dest) & ISMINE_SPENDABLE;
                    fOutpoint = true;
                }
                if (fOutpoint) break;
            }
        }
    }
#endif
    if (res.holder.empty()) {
        if (!fAssetIndex) {
            nCode = RPC_MISC_ERROR;
            strError = "Resolving a name this wallet doesn't hold needs the asset index: start the node with -assetindex (needs a reindex)";
            return false;
        }
        if (!FindHolderFromIndex(res.ownerToken, res.holder)) {
            nCode = RPC_DATABASE_ERROR;
            strError = "No address holds the owner token " + res.ownerToken + " in the asset index";
            return false;
        }
    }
    if (!fOutpoint && fAddressIndex) {
        CRavenAddress addr(res.holder);
        uint160 hashBytes;
        int type = 0;
        std::vector<std::pair<CAddressUnspentKey, CAddressUnspentValue> > unspent;
        if (addr.GetIndexKey(hashBytes, type) && GetAddressUnspent(hashBytes, type, res.ownerToken, unspent)) {
            for (const auto& u : unspent) {
                COutPoint op(u.first.txhash, u.first.index);
                Coin c;
                if (pcoinsTip->GetCoin(op, c)) { res.ownerOutpoint = op; fOutpoint = true; break; }
            }
        }
    }

    res.address = res.holder;
    res.source = "owner";
    if (!fOutpoint) {
        res.recordStatus = RecordStatus::NEEDS_INDEX;
        res.recordDetail = "start the node with -addressindex to read records of names this wallet doesn't hold";
        res.warnings.push_back("The name record could not be read (needs -addressindex); this is the owner-token holder.");
    } else {
        Coin coin;
        if (!pcoinsTip->GetCoin(res.ownerOutpoint, coin)) {
            nCode = RPC_DATABASE_ERROR;
            strError = "Owner-token output not in the coin database";
            return false;
        }
        res.nOwnerHeight = coin.nHeight;
        res.nConfirmations = chainActive.Height() - (int)coin.nHeight + 1;
        res.fMempoolMove = mempool.isSpent(res.ownerOutpoint);

        CBlockIndex* pindex = chainActive[coin.nHeight];
        CBlock block;
        if (!pindex || !(pindex->nStatus & BLOCK_HAVE_DATA) || !ReadBlockFromDisk(block, pindex, GetParams().GetConsensus())) {
            res.recordStatus = RecordStatus::UNVERIFIABLE;
            res.recordDetail = "block not on disk";
        } else {
            int nTx = -1;
            for (size_t i = 0; i < block.vtx.size(); i++)
                if (block.vtx[i]->GetHash() == res.ownerOutpoint.hash) { nTx = (int)i; break; }
            if (nTx < 0) {
                res.recordStatus = RecordStatus::UNVERIFIABLE;
                res.recordDetail = "transaction not found in its block";
            } else {
                std::vector<CTxOut> vPrev;
                bool fPrev = false;
                if (nTx > 0 && pindex->pprev) {
                    CBlockUndo undo;
                    if (ReadBlockUndo(undo, pindex) && (size_t)nTx - 1 < undo.vtxundo.size()) {
                        for (const auto& c : undo.vtxundo[nTx - 1].vprevout) vPrev.push_back(c.out);
                        fPrev = true;
                    }
                }
                res.recordStatus = RecordFromTransaction(*block.vtx[nTx], res.ownerOutpoint.n, res.ownerToken,
                                                         fPrev ? &vPrev : nullptr, res.record, res.recordDetail);
            }
        }
        if (res.recordStatus == RecordStatus::VALID && res.record.fHasAddress) {
            res.address = res.record.address;
            res.source = "record";
        }
        if (res.recordStatus == RecordStatus::NOT_SELF_MOVE)
            res.warnings.push_back("A record came with the owner token from another address; it is ignored.");
        if (res.recordStatus == RecordStatus::AMBIGUOUS || res.recordStatus == RecordStatus::BAD_FORMAT)
            res.warnings.push_back("The record is ignored: " + res.recordDetail + ".");
        if (res.recordStatus == RecordStatus::UNVERIFIABLE)
            res.warnings.push_back("The record could not be checked (" + res.recordDetail + "); this is the owner-token holder.");
        if (res.nConfirmations < RECENT_MOVE_BLOCKS)
            res.warnings.push_back(strprintf("The owner token moved %d block(s) ago: a recent sale or a reorganisation can change where this name points.", res.nConfirmations));
        if (res.fMempoolMove)
            res.warnings.push_back("An unconfirmed transaction moves the owner token: the name may point elsewhere soon.");
    }
    CTxDestination holderDest = DecodeDestination(res.holder);
    if (boost::get<CScriptID>(&holderDest) || boost::get<CAssetAuthID>(&holderDest))
        res.warnings.push_back("The owner token is held by a script or token-controlled address; check who controls it.");
    if (!res.confusables.empty())
        res.warnings.push_back("Registered names that look alike: " + Join(res.confusables, ", ") + ". Check every character.");
    return true;
}

bool ResolveSendTarget(const std::string& to, const std::string& expected, CWallet* pwallet, std::string& addressOut,
                       std::string& nameOut, int& nCode, std::string& strError)
{
    nameOut.clear();
    if (IsValidDestinationString(to)) {
        addressOut = to;
        return true;
    }
    if (!LooksLikeName(to)) {
        // Lookalike text from other scripts: say so instead of "invalid address"
        int nForeign = 0;
        std::string look = AsciiLookalike(to, nForeign);
        if (!look.empty() && LooksLikeName(look)) {
            std::string canonical;
            ParseName(to, canonical, strError);
            nCode = RPC_INVALID_ADDRESS_OR_KEY;
            return false;
        }
        addressOut = to;
        return true;   // the caller reports the invalid address as before
    }
    NameResolution res;
    if (!ResolveName(to, pwallet, res, nCode, strError)) return false;
    nameOut = res.name;
    std::string how = res.source == "record" ? "its record" : "the holder of " + res.ownerToken;
    std::string warn = res.warnings.empty() ? "" : " Warnings: " + Join(res.warnings, " ");
    if (expected.empty()) {
        nCode = RPC_INVALID_ADDRESS_OR_KEY;
        strError = strprintf("%s is a name; it resolves to %s (%s). To send, repeat the call with expected_address set to that address.%s",
                             res.name, res.address, how, warn);
        return false;
    }
    if (expected != res.address) {
        nCode = RPC_INVALID_ADDRESS_OR_KEY;
        strError = strprintf("%s resolves to %s (%s), not to the expected address %s. Nothing was sent.%s",
                             res.name, res.address, how, expected, warn);
        return false;
    }
    addressOut = res.address;
    return true;
}

} // namespace names
