// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Vote tokens BASE^PART, deployment vote_tokens. See doc/vote-tokens.md.

#include <assets/votetokens.h>

#include <arith_uint256.h>
#include <assets/assetdb.h>
#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/mineable.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <core_io.h>
#include <rpc/protocol.h>
#include <txmempool.h>
#include <crypto/common.h>
#include <hash.h>
#include <primitives/block.h>
#include <script/standard.h>
#include <undo.h>
#include <univalue.h>
#include <util.h>
#include <utilstrencodings.h>
#include <validation.h>
#ifdef ENABLE_WALLET
#include <wallet/coincontrol.h>
#include <wallet/wallet.h>
#endif

#include <algorithm>

CVoteRegistry voteRegistry;

//! Asset DB keys: records, rights rows, live coin index, per-block undo, the last block applied
static const char VOTE_RECORD_FLAG = 'v';
static const char VOTE_RIGHT_FLAG = 'r'; // 'k' is the vault assets' undo flag (integration finding)
static const char VOTE_COIN_FLAG = 'y';
static const char VOTE_UNDO_FLAG = 'u';
static const char VOTE_BEST_BLOCK_FLAG = 'j';

static const std::string VOTE_TALLY_PREIMAGE = "VOTETALLY";

// ---------------------------------------------------------------------------------------------------------------------
// Payload

void CVoteTokenRegistration::SetNull()
{
    nVersion = VOTE_TOKEN_PAYLOAD_VERSION;
    nFlags = 0;
    nOptions = 0;
    nUnits = 0;
    nRatioNum = 1;
    nRatioDen = 1;
    nSnapshot = 0;
    nEnd = 0;
    nQuorum = 0;
    nThreshold = 0;
    strName.clear();
    strSource.clear();
    strHash.clear();
    proposal.SetNull();
}

static void PushLE32(std::vector<unsigned char>& data, uint32_t n)
{
    unsigned char buf[4];
    WriteLE32(buf, n);
    data.insert(data.end(), buf, buf + 4);
}

static void PushLE16(std::vector<unsigned char>& data, uint16_t n)
{
    unsigned char buf[2];
    WriteLE16(buf, n);
    data.insert(data.end(), buf, buf + 2);
}

std::vector<unsigned char> CVoteTokenRegistration::EncodePayload() const
{
    std::vector<unsigned char> data(VOTE_TOKEN_MAGIC.begin(), VOTE_TOKEN_MAGIC.end());
    data.push_back(nVersion);
    uint8_t flags = 0;
    if (!strHash.empty())
        flags |= VOTE_TOKEN_FLAG_HASH;
    if (!proposal.IsNull())
        flags |= VOTE_TOKEN_FLAG_LINK;
    data.push_back(flags);
    data.push_back(nOptions);
    data.push_back(nUnits);
    PushLE32(data, nRatioNum);
    PushLE32(data, nRatioDen);
    PushLE32(data, nSnapshot);
    PushLE32(data, nEnd);
    PushLE16(data, nQuorum);
    PushLE16(data, nThreshold);
    data.push_back((unsigned char)strName.size());
    data.insert(data.end(), strName.begin(), strName.end());
    data.push_back((unsigned char)strSource.size());
    data.insert(data.end(), strSource.begin(), strSource.end());
    if (!strHash.empty()) {
        // The memory form of an IPFS hash has its 0x12 0x20 prefix; a txid is the bare 32 bytes
        const bool fIpfs = strHash.size() == 34;
        data.push_back((unsigned char)(fIpfs ? IPFS_SHA2_256 : TXID_NOTIFIER));
        data.push_back((unsigned char)IPFS_SHA2_256_LEN);
        data.insert(data.end(), strHash.begin() + (fIpfs ? 2 : 0), strHash.end());
    }
    if (!proposal.IsNull())
        data.insert(data.end(), proposal.begin(), proposal.end());
    return data;
}

bool CVoteTokenRegistration::DecodePayload(const std::vector<unsigned char>& data, std::string& strError)
{
    SetNull();
    strError = "bad-vote-payload";
    if (data.size() < VOTE_TOKEN_FIXED_SIZE + 2 || data.size() > VOTE_TOKEN_MAX_PAYLOAD ||
        !std::equal(VOTE_TOKEN_MAGIC.begin(), VOTE_TOKEN_MAGIC.end(), data.begin()))
        return false;
    const uint8_t version = data[4], flags = data[5];
    if (version != VOTE_TOKEN_PAYLOAD_VERSION || (flags & ~(VOTE_TOKEN_FLAG_HASH | VOTE_TOKEN_FLAG_LINK)) != 0)
        return false;
    size_t pos = VOTE_TOKEN_FIXED_SIZE;
    const size_t nNameSize = data[pos++];
    if (pos + nNameSize + 1 > data.size())
        return false;
    std::string name(data.begin() + pos, data.begin() + pos + nNameSize);
    pos += nNameSize;
    const size_t nSourceSize = data[pos++];
    if (pos + nSourceSize > data.size())
        return false;
    std::string source(data.begin() + pos, data.begin() + pos + nSourceSize);
    pos += nSourceSize;
    std::string hash;
    if (flags & VOTE_TOKEN_FLAG_HASH) {
        if (pos + 34 > data.size())
            return false;
        if ((data[pos] != (unsigned char)IPFS_SHA2_256 && data[pos] != (unsigned char)TXID_NOTIFIER) || data[pos + 1] != (unsigned char)IPFS_SHA2_256_LEN)
            return false;
        hash.assign(data.begin() + pos + (data[pos] == (unsigned char)IPFS_SHA2_256 ? 0 : 2), data.begin() + pos + 34);
        pos += 34;
    }
    uint256 link;
    if (flags & VOTE_TOKEN_FLAG_LINK) {
        if (pos + 32 > data.size())
            return false;
        std::copy(data.begin() + pos, data.begin() + pos + 32, link.begin());
        pos += 32;
        if (link.IsNull())
            return false; // the flag says it is there
    }
    if (pos != data.size())
        return false;

    nVersion = version;
    nFlags = flags;
    nOptions = data[6];
    nUnits = data[7];
    nRatioNum = ReadLE32(&data[8]);
    nRatioDen = ReadLE32(&data[12]);
    nSnapshot = ReadLE32(&data[16]);
    nEnd = ReadLE32(&data[20]);
    nQuorum = ReadLE16(&data[24]);
    nThreshold = ReadLE16(&data[26]);
    strName = name;
    strSource = source;
    strHash = hash;
    proposal = link;
    if (!IsValid(strError)) {
        SetNull();
        return false;
    }
    strError.clear();
    return true;
}

CScript CVoteTokenRegistration::RegistrationScript() const
{
    return CScript() << OP_RETURN << EncodePayload();
}

std::string VoteTokenSourceBase(const std::string& strSource)
{
    if (strSource.size() < 2)
        return "";
    std::string base;
    if (strSource[0] == '$' || strSource[0] == '&')
        base = strSource.substr(1);
    else if (strSource.back() == '#')
        base = strSource.substr(0, strSource.size() - 1);
    else
        base = strSource;
    AssetType type;
    if (!IsAssetNameValid(base, type) || (type != AssetType::ROOT && type != AssetType::SUB))
        return "";
    if (strSource[0] == '$' && type != AssetType::ROOT)
        return "";
    if (strSource[0] == '$') {
        AssetType rtype;
        if (!IsAssetNameValid(strSource, rtype) || rtype != AssetType::RESTRICTED)
            return "";
    }
    if (strSource[0] == '&') {
        AssetType mtype;
        if (!IsAssetNameValid(strSource, mtype) || mtype != AssetType::MINEABLE)
            return "";
    }
    return base;
}

bool CVoteTokenRegistration::IsValid(std::string& strError) const
{
    if (nVersion != VOTE_TOKEN_PAYLOAD_VERSION) {
        strError = "bad-vote-payload";
        return false;
    }
    if (nOptions < 1 || nOptions > VOTE_TOKEN_MAX_OPTIONS || nQuorum > 10000 || nThreshold > 10000 || nEnd < 1 || nEnd > 0x7fffffffu) {
        strError = "bad-vote-payload";
        return false;
    }
    if (nUnits > MAX_UNIT) {
        strError = "bad-vote-units";
        return false;
    }
    if (nRatioNum == 0 || nRatioDen == 0) {
        strError = "bad-vote-ratio";
        return false;
    }
    if (!strHash.empty() && strHash.size() != 34 && strHash.size() != 32) {
        strError = "bad-vote-payload";
        return false;
    }
    if (strHash.size() == 34 && (strHash[0] != IPFS_SHA2_256 || strHash[1] != IPFS_SHA2_256_LEN)) {
        strError = "bad-vote-payload";
        return false;
    }
    AssetType type;
    if (!IsAssetNameValid(strName, type) || type != AssetType::VOTE) {
        strError = "bad-vote-name";
        return false;
    }
    if (!strSource.empty() && strSource[0] == '^') {
        strError = "bad-vote-source"; // vault assets: reserved (D-15)
        return false;
    }
    const std::string base = VoteTokenSourceBase(strSource);
    if (base.empty()) {
        strError = "bad-vote-source";
        return false;
    }
    if (strName.substr(0, strName.find('^')) != base) {
        strError = "bad-vote-name";
        return false;
    }
    return true;
}

bool VoteTokenSourceMatches(const std::string& strSource, const std::string& strAssetName)
{
    if (strSource.empty())
        return false;
    if (strSource.back() == '#')
    {
        AssetType type;
        return strAssetName.size() > strSource.size() && strAssetName.compare(0, strSource.size(), strSource) == 0 &&
               IsAssetNameValid(strAssetName, type) && type == AssetType::UNIQUE;
    }
    return strAssetName == strSource;
}

CScript VoteTokenTallyScript(const std::string& strName, int nOption)
{
    std::vector<unsigned char> pre(VOTE_TALLY_PREIMAGE.begin(), VOTE_TALLY_PREIMAGE.end());
    pre.push_back((unsigned char)strName.size());
    pre.insert(pre.end(), strName.begin(), strName.end());
    pre.push_back((unsigned char)nOption);
    const uint160 hash = Hash160(pre.begin(), pre.end());
    return GetScriptForDestination(CKeyID(hash));
}

CAmount VoteTokenRightsValue(CAmount nCredited, uint32_t nNum, uint32_t nDen, int nUnits)
{
    if (nCredited <= 0 || nNum == 0 || nDen == 0)
        return 0;
    arith_uint256 v((uint64_t)nCredited);
    v *= arith_uint256((uint64_t)nNum);
    v /= arith_uint256((uint64_t)nDen);
    if (v > arith_uint256((uint64_t)MAX_MONEY))
        v = arith_uint256((uint64_t)MAX_MONEY);
    CAmount n = (CAmount)v.GetLow64();
    CAmount step = 1;
    for (int i = nUnits; i < MAX_UNIT; i++)
        step *= 10;
    return n - n % step;
}

static CAmount UnitStep(int nUnits)
{
    CAmount step = 1;
    for (int i = nUnits; i < MAX_UNIT; i++)
        step *= 10;
    return step;
}

CScript VoteTokenHolder(const Coin& coin, bool fCoinAssetsV2)
{
    const CScript& s = coin.out.scriptPubKey;
    if (coin.IsAsset(fCoinAssetsV2)) {
        int nBaseType = 0;
        size_t nBase = 0;
        if (!s.GetAssetBase(nBaseType, nBase))
            return CScript();
        if (nBaseType == TX_ASSET_AUTH && !fCoinAssetsV2) {
            // The reading before assets_v2 credits such a coin to the key hash with the same 20 bytes
            return GetScriptForDestination(CKeyID(uint160(std::vector<unsigned char>(s.begin() + 3, s.begin() + 23))));
        }
        return CScript(s.begin(), s.begin() + nBase);
    }
    if (s.IsPayToPublicKeyHash() || s.IsPayToScriptHash() || s.IsPayToAssetAuthHash())
        return s;
    return CScript();
}

bool IsVoteTokenRegistrationAttempt(const CScript& script)
{
    if (script.size() < 2 || script[0] != OP_RETURN)
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype opcode;
    std::vector<unsigned char> data;
    return script.GetOp(pc, opcode, data) && data.size() >= VOTE_TOKEN_MAGIC.size() &&
           std::equal(VOTE_TOKEN_MAGIC.begin(), VOTE_TOKEN_MAGIC.end(), data.begin());
}

bool VoteTokenRegistrationFromScript(const CScript& script, CVoteTokenRegistration& reg)
{
    reg.SetNull();
    if (!IsVoteTokenRegistrationAttempt(script))
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype opcode;
    std::vector<unsigned char> data;
    script.GetOp(pc, opcode, data);
    std::string strError;
    if (reg.DecodePayload(data, strError) && reg.RegistrationScript() == script)
        return true;
    reg.SetNull();
    return false;
}

bool VoteTokenRegistrationFromTx(const CTransaction& tx, CVoteTokenRegistration& reg)
{
    reg.SetNull();
    int nAttempts = 0;
    for (const CTxOut& out : tx.vout) {
        if (!IsVoteTokenRegistrationAttempt(out.scriptPubKey))
            continue;
        nAttempts++;
        VoteTokenRegistrationFromScript(out.scriptPubKey, reg);
    }
    if (nAttempts > 1)
        reg.SetNull();
    return nAttempts > 0;
}

static bool IsVoteTokenName(const std::string& strName)
{
    AssetType type;
    return strName.find('^') != std::string::npos && IsAssetNameValid(strName, type) && type == AssetType::VOTE;
}

static bool VoteTokenFromScript(const CScript& script, bool fAssetsV2, std::string& strName, CAmount& nAmount)
{
    if (!GetAssetInfoFromScript(script, strName, nAmount, fAssetsV2))
        return false;
    return IsVoteTokenName(strName);
}

bool TxHasVoteTokenOutput(const CTransaction& tx, bool fAssetsV2)
{
    for (const CTxOut& out : tx.vout) {
        std::string strName;
        CAmount nAmount;
        if (out.scriptPubKey.IsAssetScript() || fAssetsV2) {
            if (VoteTokenFromScript(out.scriptPubKey, fAssetsV2, strName, nAmount))
                return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry

bool CVoteRegistry::Get(const std::string& strName, CVoteRecord& record) const
{
    auto it = mapVotes.find(strName);
    if (it == mapVotes.end())
        return false;
    record = it->second;
    return true;
}

CVoteRight CVoteRegistry::GetRight(const std::string& strName, const CScript& holder) const
{
    auto it = mapRights.find(VoteRightKey(strName, std::vector<unsigned char>(holder.begin(), holder.end())));
    return it == mapRights.end() ? CVoteRight() : it->second;
}

void CVoteRegistry::RebuildIndex()
{
    mapBySource.clear();
    nUnpruned = 0;
    for (const auto& item : mapVotes) {
        mapBySource[item.second.reg.strSource].insert(item.first);
        if (!item.second.fPruned)
            nUnpruned++;
    }
}

std::vector<std::string> CVoteRegistry::VotesCreditingAt(const std::string& strAssetName, int nHeight) const
{
    std::vector<std::string> vOut;
    std::vector<std::string> vSources{strAssetName};
    const size_t nHash = strAssetName.find('#');
    if (nHash != std::string::npos && nHash > 0 && strAssetName[0] != '#')
        vSources.push_back(strAssetName.substr(0, nHash + 1));
    for (const std::string& strSource : vSources) {
        auto it = mapBySource.find(strSource);
        if (it == mapBySource.end())
            continue;
        for (const std::string& strName : it->second) {
            auto itVote = mapVotes.find(strName);
            if (itVote == mapVotes.end())
                continue;
            const CVoteRecord& r = itVote->second;
            if (!r.fPruned && r.InCreditWindow(nHeight) && VoteTokenSourceMatches(r.reg.strSource, strAssetName))
                vOut.push_back(strName);
        }
    }
    return vOut;
}

int CVoteRegistry::OpenVotesOnSource(const std::string& strSource, int nHeight) const
{
    int n = 0;
    auto it = mapBySource.find(strSource);
    if (it == mapBySource.end())
        return 0;
    for (const std::string& strName : it->second) {
        auto itVote = mapVotes.find(strName);
        if (itVote != mapVotes.end() && itVote->second.IsOpen(nHeight))
            n++;
    }
    return n;
}

bool CVoteRegistry::HasWork(int nHeight) const
{
    return nUnpruned > 0;
}

void CVoteRegistry::TouchRecord(const std::string& strName, CVoteBlockUndo& undo)
{
    if (!m_setRecordsTouched.insert(strName).second)
        return;
    CVoteBlockUndo::RecordEntry e;
    e.strName = strName;
    auto it = mapVotes.find(strName);
    e.fExisted = it != mapVotes.end();
    if (e.fExisted)
        e.record = it->second;
    undo.vRecords.push_back(e);
}

void CVoteRegistry::TouchRight(const VoteRightKey& key, CVoteBlockUndo& undo)
{
    if (!m_setRightsTouched.insert(key).second)
        return;
    CVoteBlockUndo::RightEntry e;
    e.strName = key.first;
    e.holder = key.second;
    auto it = mapRights.find(key);
    e.fExisted = it != mapRights.end();
    if (e.fExisted)
        e.right = it->second;
    undo.vRights.push_back(e);
}

void CVoteRegistry::TouchCoin(const VoteCoinKey& key, CVoteBlockUndo& undo)
{
    if (!m_setCoinsTouched.insert(key).second)
        return;
    CVoteBlockUndo::CoinEntry e;
    e.strName = key.first;
    e.outpoint = key.second;
    auto it = mapCoins.find(key);
    e.fExisted = it != mapCoins.end();
    if (e.fExisted)
        e.coin = it->second;
    undo.vCoins.push_back(e);
}

void CVoteRegistry::ApplyUndo(const CVoteBlockUndo& undo)
{
    for (auto it = undo.vRecords.rbegin(); it != undo.vRecords.rend(); ++it) {
        if (it->fExisted)
            mapVotes[it->strName] = it->record;
        else
            mapVotes.erase(it->strName);
    }
    for (auto it = undo.vRights.rbegin(); it != undo.vRights.rend(); ++it) {
        const VoteRightKey key(it->strName, it->holder);
        if (it->fExisted)
            mapRights[key] = it->right;
        else
            mapRights.erase(key);
    }
    for (auto it = undo.vCoins.rbegin(); it != undo.vCoins.rend(); ++it) {
        const VoteCoinKey key(it->strName, it->outpoint);
        if (it->fExisted)
            mapCoins[key] = it->coin;
        else
            mapCoins.erase(key);
    }
    if (!undo.vRecords.empty())
        RebuildIndex();
}

static bool IsHolderFrozen(CAssetsCache* cache, const std::string& strRestricted, const CScript& holder)
{
    if (!cache)
        return false;
    if (cache->CheckForGlobalRestriction(strRestricted))
        return true;
    CTxDestination dest;
    if (!ExtractDestination(holder, dest))
        return false;
    return cache->CheckForAddressRestriction(strRestricted, EncodeDestination(dest));
}

bool CVoteRegistry::ProcessTx(const CTransaction& tx, const std::vector<Coin>& spent, int nHeight, const uint256& hashBlock, int nAssetsV2Height,
                              CVoteBlockUndo& undo, const CVoteCheckContext* ctx, std::string& strError,
                              std::set<VoteRightKey>* setTouchedHolders)
{
    if (tx.IsCoinBase())
        return true; // C-12: a coinbase carries no vote token; nothing to credit
    if (spent.size() != tx.vin.size()) {
        strError = "bad-vote-internal";
        return false;
    }
    const uint256 txid = tx.GetHash();

    // 1. Registration (VR): the record exists from this transaction on
    CVoteTokenRegistration reg;
    if (VoteTokenRegistrationFromTx(tx, reg)) {
        if (ctx) {
            if (!CheckVoteTokenRegistration(tx, *ctx->view, nAssetsV2Height, nHeight, ctx->assetsCache, *this, nullptr, reg, strError))
                return false;
        }
        if (!reg.IsNull()) {
            TouchRecord(reg.strName, undo);
            CVoteRecord record;
            record.reg = reg;
            record.nRegHeight = nHeight;
            record.nSnapshotHeight = reg.nSnapshot ? (int)reg.nSnapshot : nHeight;
            record.regBlock = hashBlock;
            record.regTxid = txid;
            record.vTally.assign(reg.nOptions, 0);
            mapVotes[reg.strName] = record;
            mapBySource[reg.strSource].insert(reg.strName);
            nUnpruned++;
        }
    }

    // 2. Credits (VC-1), and the holders of the inputs in order (VC-4)
    std::vector<CScript> vHolders;
    std::map<std::string, CAmount> mapIn;
    for (size_t j = 0; j < tx.vin.size(); j++) {
        const Coin& coin = spent[j];
        const bool fCoinV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
        const CScript holder = VoteTokenHolder(coin, fCoinV2);
        if (!holder.empty() && std::find(vHolders.begin(), vHolders.end(), holder) == vHolders.end())
            vHolders.push_back(holder);
        std::string strName;
        CAmount nAmount = 0;
        if (!coin.IsAsset(fCoinV2) || !GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, fCoinV2))
            continue;
        if (IsVoteTokenName(strName)) {
            auto itVote = mapVotes.find(strName);
            if (itVote == mapVotes.end())
                continue; // no such vote: the asset rules refuse it
            if (itVote->second.IsExpired(nHeight)) {
                strError = "bad-vote-expired";
                if (ctx)
                    return false;
            }
            mapIn[strName] += nAmount;
            const VoteCoinKey key(strName, tx.vin[j].prevout);
            TouchCoin(key, undo);
            if (mapCoins.erase(key)) {
                TouchRecord(strName, undo);
                CVoteRecord& r = mapVotes[strName];
                if (r.nLiveCoins > 0)
                    r.nLiveCoins--;
                for (size_t i = 0; i < r.vTally.size(); i++)
                    if (coin.out.scriptPubKey.size() >= 25 &&
                        CScript(coin.out.scriptPubKey.begin(), coin.out.scriptPubKey.begin() + 25) == VoteTokenTallyScript(strName, i))
                        r.vTally[i] -= nAmount;
            }
            continue;
        }
        if (holder.empty() || nAmount <= 0)
            continue;
        for (const std::string& strVote : VotesCreditingAt(strName, nHeight)) {
            CVoteRecord& r = mapVotes[strVote];
            if (coin.nHeight > (uint32_t)r.nSnapshotHeight)
                continue;
            TouchRecord(strVote, undo);
            const VoteRightKey key(strVote, std::vector<unsigned char>(holder.begin(), holder.end()));
            TouchRight(key, undo);
            CVoteRight& right = mapRights[key];
            right.nCredited += nAmount;
            mapVotes[strVote].nCredited += nAmount;
        }
    }

    // 3. Outputs: the coin index and the tallies
    std::map<std::string, CAmount> mapOut;
    for (size_t n = 0; n < tx.vout.size(); n++) {
        const CTxOut& out = tx.vout[n];
        std::string strName;
        CAmount nAmount = 0;
        if (!VoteTokenFromScript(out.scriptPubKey, true, strName, nAmount))
            continue;
        auto itVote = mapVotes.find(strName);
        if (itVote == mapVotes.end()) {
            strError = "bad-vote-unknown";
            if (ctx)
                return false;
            continue;
        }
        if (itVote->second.IsExpired(nHeight)) {
            strError = "bad-vote-expired";
            if (ctx)
                return false;
        }
        mapOut[strName] += nAmount;
        const VoteCoinKey key(strName, COutPoint(txid, n));
        TouchCoin(key, undo);
        mapCoins[key] = Coin(out, nHeight, false);
        TouchRecord(strName, undo);
        CVoteRecord& r = mapVotes[strName];
        r.nLiveCoins++;
        for (size_t i = 0; i < r.vTally.size(); i++)
            if (out.scriptPubKey.size() >= 25 && CScript(out.scriptPubKey.begin(), out.scriptPubKey.begin() + 25) == VoteTokenTallyScript(strName, i))
                r.vTally[i] += nAmount;
    }

    // 4. Claims (VC-3 to VC-7)
    for (const auto& item : mapOut) {
        const std::string& strName = item.first;
        const CAmount nIn = mapIn.count(strName) ? mapIn[strName] : 0;
        const CAmount nMinted = item.second - nIn;
        if (nMinted <= 0)
            continue; // a transfer; a shortfall is the asset rules' failure
        CVoteRecord& r = mapVotes[strName];
        if (ctx) {
            if (!r.InCreditWindow(nHeight)) {
                strError = "bad-vote-claim-window";
                return false;
            }
            if (nMinted % UnitStep(r.reg.nUnits) != 0) {
                strError = "bad-vote-claim-amount";
                return false;
            }
        }
        CAmount nRemaining = nMinted;
        const bool fRestricted = !r.reg.strSource.empty() && r.reg.strSource[0] == '$';
        for (const CScript& holder : vHolders) {
            if (nRemaining <= 0)
                break;
            const VoteRightKey key(strName, std::vector<unsigned char>(holder.begin(), holder.end()));
            auto itRight = mapRights.find(key);
            if (itRight == mapRights.end())
                continue;
            const CAmount nAvail = VoteTokenRightsValue(itRight->second.nCredited, r.reg.nRatioNum, r.reg.nRatioDen, r.reg.nUnits) - itRight->second.nClaimed;
            if (nAvail <= 0)
                continue;
            if (ctx && fRestricted && IsHolderFrozen(ctx->assetsCache, r.reg.strSource, holder)) {
                strError = "bad-vote-claim-frozen";
                return false;
            }
            const CAmount nTake = std::min(nAvail, nRemaining);
            TouchRight(key, undo);
            mapRights[key].nClaimed += nTake;
            nRemaining -= nTake;
            if (setTouchedHolders)
                setTouchedHolders->insert(key);
        }
        if (nRemaining > 0) {
            strError = "bad-vote-claim-exceeds-rights";
            if (ctx)
                return false;
        }
        TouchRecord(strName, undo);
        r.nMinted += nMinted;
        r.nClaimed += nMinted;
        if (r.nMinted > MAX_MONEY) {
            strError = "bad-vote-mint-overflow";
            if (ctx)
                return false;
        }
    }
    strError.clear();
    return true;
}

void CVoteRegistry::PruneAtEndOfBlock(int nHeight, CVoteBlockUndo& undo)
{
    int nBudget = VOTE_TOKEN_PRUNE_PER_BLOCK;
    for (auto& item : mapVotes) {
        CVoteRecord& r = item.second;
        if (r.fPruned || nHeight < r.PruneFrom())
            continue;
        const std::string& strName = item.first;
        TouchRecord(strName, undo);
        if (nBudget > 0) {
            auto it = mapCoins.lower_bound(VoteCoinKey(strName, COutPoint(uint256(), 0)));
            while (nBudget > 0 && it != mapCoins.end() && it->first.first == strName) {
                TouchCoin(it->first, undo);
                CVoteBlockUndo::PrunedCoin pruned;
                pruned.outpoint = it->first.second;
                pruned.coin = it->second;
                undo.vPruned.push_back(pruned);
                it = mapCoins.erase(it);
                if (r.nLiveCoins > 0)
                    r.nLiveCoins--;
                nBudget--;
            }
        }
        if (nBudget > 0) {
            auto it = mapRights.lower_bound(VoteRightKey(strName, std::vector<unsigned char>()));
            while (nBudget > 0 && it != mapRights.end() && it->first.first == strName) {
                TouchRight(it->first, undo);
                it = mapRights.erase(it);
                nBudget--;
            }
        }
        auto itCoin = mapCoins.lower_bound(VoteCoinKey(strName, COutPoint(uint256(), 0)));
        auto itRight = mapRights.lower_bound(VoteRightKey(strName, std::vector<unsigned char>()));
        if ((itCoin == mapCoins.end() || itCoin->first.first != strName) && (itRight == mapRights.end() || itRight->first.first != strName)) {
            r.fPruned = true;
            if (nUnpruned > 0)
                nUnpruned--;
        }
        if (nBudget <= 0)
            break;
    }
}

bool CVoteRegistry::ApplyBlock(const CBlock& block, const CBlockUndo& blockUndo, int nHeight, const uint256& hash, int nAssetsV2Height, CVoteBlockUndo& undo)
{
    BeginUndo();
    if (blockUndo.vtxundo.size() + 1 != block.vtx.size())
        return error("%s: block and undo data of %s don't fit", __func__, hash.GetHex());
    for (size_t i = 1; i < block.vtx.size(); i++) {
        const CTransaction& tx = *block.vtx[i];
        const CTxUndo& txundo = blockUndo.vtxundo[i - 1];
        if (txundo.vprevout.size() != tx.vin.size())
            return error("%s: undo data of a transaction of %s doesn't fit", __func__, hash.GetHex());
        std::string strError;
        if (!ProcessTx(tx, txundo.vprevout, nHeight, hash, nAssetsV2Height, undo, nullptr, strError))
            return error("%s: %s", __func__, strError);
    }
    PruneAtEndOfBlock(nHeight, undo);
    hashBestBlock = hash;
    return true;
}

std::vector<std::string> VoteTokenDigestLines(const CVoteRegistry& registry)
{
    std::vector<std::string> lines;
    for (const auto& item : registry.mapVotes) {
        const CVoteRecord& r = item.second;
        std::string tallies;
        for (size_t i = 0; i < r.vTally.size(); i++)
            tallies += (i ? "," : "") + std::to_string(r.vTally[i]);
        lines.push_back(strprintf("U|%s|%s|%d|%d|%d|%u|%u|%d|%d|%d|%s|%s|%d|%d|%d|%d|%s|%u|%d", item.first, r.reg.strSource, r.nSnapshotHeight,
                                  r.End(), (int)r.reg.nUnits, r.reg.nRatioNum, r.reg.nRatioDen, (int)r.reg.nOptions, (int)r.reg.nQuorum,
                                  (int)r.reg.nThreshold, HexStr(EncodeAssetHashField(r.reg.strHash)),
                                  r.reg.proposal.IsNull() ? "" : r.reg.proposal.GetHex(), r.nRegHeight, r.nMinted, r.nCredited,
                                  r.nClaimed, tallies, r.nLiveCoins, r.fPruned ? 1 : 0));
    }
    for (const auto& item : registry.mapRights)
        lines.push_back(strprintf("X|%s|%s|%d|%d", item.first.first, HexStr(item.first.second), item.second.nCredited, item.second.nClaimed));
    return lines;
}

// ---------------------------------------------------------------------------------------------------------------------
// Registration checks

CNewAsset VoteTokenNewAsset(const CVoteTokenRegistration& reg)
{
    return CNewAsset(reg.strName, 0, reg.nUnits, 0, reg.strHash.empty() ? 0 : 1, reg.strHash);
}

static int FindOwnerOutput(const CTransaction& tx, const std::string& strOwner, std::string& strAddress)
{
    for (unsigned int i = 0; i < tx.vout.size(); i++) {
        CAssetTransfer transfer;
        std::string address;
        if (TransferAssetFromScript(tx.vout[i].scriptPubKey, transfer, address, true) && transfer.strName == strOwner) {
            strAddress = address;
            return (int)i;
        }
    }
    return -1;
}

std::string VoteTokenRegistrationAddress(const CTransaction& tx, const CVoteTokenRegistration& reg)
{
    std::string strAddress;
    FindOwnerOutput(tx, VoteTokenSourceBase(reg.strSource) + OWNER_TAG, strAddress);
    return strAddress;
}

bool CheckVoteTokenRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, int nHeight,
                                CAssetsCache* assetsCache, const CVoteRegistry& registry, const std::set<std::string>* setRegisteredInBlock,
                                CVoteTokenRegistration& reg, std::string& strError)
{
    reg.SetNull();
    int nAttempts = 0;
    for (const CTxOut& out : tx.vout) {
        if (!IsVoteTokenRegistrationAttempt(out.scriptPubKey))
            continue;
        nAttempts++;
        CScript::const_iterator pc = out.scriptPubKey.begin() + 1;
        opcodetype opcode;
        std::vector<unsigned char> data;
        out.scriptPubKey.GetOp(pc, opcode, data);
        CVoteTokenRegistration attempt;
        std::string strDecode;
        if (!attempt.DecodePayload(data, strDecode)) {
            strError = strDecode.empty() ? "bad-vote-payload" : strDecode;
            return false;
        }
        if (attempt.RegistrationScript() != out.scriptPubKey) {
            strError = "bad-vote-payload";
            return false;
        }
        if (out.nValue != 0) {
            strError = "bad-vote-payload-value";
            return false;
        }
        reg = attempt;
    }
    if (nAttempts == 0) {
        strError = "bad-vote-no-registration";
        return false;
    }
    if (nAttempts > 1) {
        reg.SetNull();
        strError = "bad-vote-multiple-registrations";
        return false;
    }
    CMineableAsset mineable;
    if (tx.IsNewAsset(true) || tx.IsReissueAsset(true) || tx.IsNewUniqueAsset(true) || tx.IsNewMsgChannelAsset(true) ||
        tx.IsNewQualifierAsset(true) || tx.IsNewRestrictedAsset(true) || MineableRegistrationFromTx(tx, mineable)) {
        strError = "bad-vote-combined-with-issuance";
        return false;
    }

    // Heights (VR-3)
    const int64_t nS = reg.nSnapshot ? (int64_t)reg.nSnapshot : nHeight;
    if (nS < nHeight || nS > (int64_t)nHeight + VOTE_TOKEN_MAX_LEAD || (int64_t)reg.nEnd < nS + VOTE_TOKEN_MIN_WINDOW ||
        (int64_t)reg.nEnd > nS + VOTE_TOKEN_MAX_WINDOW) {
        strError = "bad-vote-heights";
        return false;
    }

    // Names (VN-2, VN-3)
    const std::string base = VoteTokenSourceBase(reg.strSource);
    // "^" records exist only through registrations, so the registry is the authority on the vote name (and the cache's
    // existence check answers yes for everything during a reindex)
    if (assetsCache) {
        CNewAsset sourceAsset;
        const std::string strLookup = reg.strSource.back() == '#' ? base : reg.strSource;
        if (!assetsCache->GetAssetMetaDataIfExists(strLookup, sourceAsset)) {
            strError = "bad-vote-source-not-found";
            return false;
        }
    }
    CVoteRecord existing;
    if (registry.Get(reg.strName, existing) || (setRegisteredInBlock && setRegisteredInBlock->count(reg.strName))) {
        strError = "bad-vote-already-exists";
        return false;
    }

    // Authority (VR-5): base! is spent and sent on
    const std::string strOwner = base + OWNER_TAG;
    bool fSpent = false;
    for (const CTxIn& in : tx.vin) {
        const Coin& coin = inputs.AccessCoin(in.prevout);
        std::string strName;
        CAmount nAmount;
        if (!coin.IsSpent() && GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height)) &&
            strName == strOwner && nAmount == OWNER_ASSET_AMOUNT)
            fSpent = true;
    }
    if (!fSpent) {
        strError = "bad-vote-missing-owner-token";
        return false;
    }
    std::string strOwnerAddress;
    if (FindOwnerOutput(tx, strOwner, strOwnerAddress) < 0) {
        strError = "bad-vote-owner-token-not-sent-on";
        return false;
    }

    // Burn (VR-6): one output of exactly the amount
    const CScript burnScript = GetScriptForDestination(DecodeDestination(GetParams().IssueVoteTokenBurnAddress()));
    bool fBurn = false;
    for (const CTxOut& out : tx.vout)
        if (out.scriptPubKey == burnScript && out.nValue == VOTE_TOKEN_BURN_AMOUNT)
            fBurn = true;
    if (!fBurn) {
        strError = "bad-vote-burn";
        return false;
    }

    // Open votes on the source (VR-7)
    if (registry.OpenVotesOnSource(reg.strSource, nHeight) + 1 > VOTE_TOKEN_MAX_OPEN_PER_SOURCE) {
        strError = "bad-vote-too-many-open";
        return false;
    }

    // Ratio bound (VR-8)
    if (assetsCache && reg.strSource.back() != '#') {
        CAmount nTotal = 0;
        if (reg.strSource[0] == '&') {
            CMineableSchedule schedule;
            if (mineableRegistry.Get(reg.strSource, schedule))
                nTotal = schedule.asset.nTotal;
        } else {
            CNewAsset asset;
            if (assetsCache->GetAssetMetaDataIfExists(reg.strSource, asset))
                nTotal = asset.nAmount;
        }
        arith_uint256 v((uint64_t)std::max<CAmount>(0, nTotal));
        v *= arith_uint256((uint64_t)reg.nRatioNum);
        v /= arith_uint256((uint64_t)reg.nRatioDen);
        if (v > arith_uint256((uint64_t)MAX_MONEY)) {
            strError = "bad-vote-ratio";
            return false;
        }
    }
    strError.clear();
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Block validation

bool CVoteBlockValidator::Begin(const CBlockIndex* pindex, int nAssetsV2HeightIn, std::string& strError)
{
    AssertLockHeld(cs_main);
    fActive = IsVoteTokensActiveAfter(pindex->pprev);
    if (!fActive)
        return true;
    nHeight = pindex->nHeight;
    nAssetsV2Height = nAssetsV2HeightIn;
    hashBlock = pindex->phashBlock ? pindex->GetBlockHash() : uint256();
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (voteRegistry.mapVotes.empty() || voteRegistry.hashBestBlock == hashPrev) {
        registry = &voteRegistry;
        fUsingTip = true;
    } else {
        if (!VoteTokenRegistryAt(pindex->pprev, copy)) {
            strError = "no vote token state for the parent block";
            return false;
        }
        registry = &copy;
    }
    registry->BeginUndo();
    return true;
}

bool CVoteBlockValidator::CheckTx(const CTransaction& tx, const CCoinsViewCache& view, CAssetsCache* assetsCache, std::string& strError)
{
    if (!fActive)
        return true;
    std::vector<Coin> spent;
    if (!tx.IsCoinBase()) {
        spent.reserve(tx.vin.size());
        for (const CTxIn& in : tx.vin)
            spent.push_back(view.AccessCoin(in.prevout));
    }
    CVoteCheckContext ctx{assetsCache, &view, nAssetsV2Height};
    return registry->ProcessTx(tx, spent, nHeight, hashBlock, nAssetsV2Height, undo, &ctx, strError);
}

void CVoteBlockValidator::End(CCoinsViewCache& view)
{
    if (!fActive)
        return;
    nPrunedBefore = undo.vPruned.size();
    registry->PruneAtEndOfBlock(nHeight, undo);
    for (size_t i = nPrunedBefore; i < undo.vPruned.size(); i++)
        view.SpendCoin(undo.vPruned[i].outpoint);
}

std::vector<CVoteBlockUndo::PrunedCoin> CVoteBlockValidator::PrunedThisBlock() const
{
    if (!fActive || nPrunedBefore > undo.vPruned.size())
        return {};
    return std::vector<CVoteBlockUndo::PrunedCoin>(undo.vPruned.begin() + nPrunedBefore, undo.vPruned.end());
}

CVoteBlockValidator::~CVoteBlockValidator()
{
    if (fActive && fUsingTip && registry) {
        registry->ApplyUndo(undo);
        registry->BeginUndo();
    }
}

static bool ReadVoteUndo(const uint256& hash, CVoteBlockUndo& undo)
{
    undo = CVoteBlockUndo();
    if (!passetsdb || !passetsdb->Exists(std::make_pair(VOTE_UNDO_FLAG, hash)))
        return true; // the block changed nothing
    return passetsdb->Read(std::make_pair(VOTE_UNDO_FLAG, hash), undo);
}

bool VoteTokenRestorePrunedCoins(const CBlockIndex* pindex, CCoinsViewCache& view, std::vector<CVoteBlockUndo::PrunedCoin>* pRestored)
{
    CVoteBlockUndo undo;
    if (!ReadVoteUndo(pindex->GetBlockHash(), undo))
        return error("%s: failed to read vote token undo data for %s", __func__, pindex->GetBlockHash().GetHex());
    for (const auto& pruned : undo.vPruned) {
        Coin coin = pruned.coin;
        view.AddCoin(pruned.outpoint, std::move(coin), false);
    }
    if (pRestored)
        *pRestored = undo.vPruned;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Persistence

static void WriteTouched(CDBBatch& batch, const CVoteBlockUndo& undo)
{
    for (const auto& e : undo.vRecords) {
        auto it = voteRegistry.mapVotes.find(e.strName);
        if (it != voteRegistry.mapVotes.end())
            batch.Write(std::make_pair(VOTE_RECORD_FLAG, e.strName), it->second);
        else
            batch.Erase(std::make_pair(VOTE_RECORD_FLAG, e.strName));
    }
    for (const auto& e : undo.vRights) {
        const VoteRightKey key(e.strName, e.holder);
        auto it = voteRegistry.mapRights.find(key);
        if (it != voteRegistry.mapRights.end())
            batch.Write(std::make_pair(VOTE_RIGHT_FLAG, key), it->second);
        else
            batch.Erase(std::make_pair(VOTE_RIGHT_FLAG, key));
    }
    for (const auto& e : undo.vCoins) {
        const VoteCoinKey key(e.strName, e.outpoint);
        auto it = voteRegistry.mapCoins.find(key);
        if (it != voteRegistry.mapCoins.end())
            batch.Write(std::make_pair(VOTE_COIN_FLAG, key), it->second);
        else
            batch.Erase(std::make_pair(VOTE_COIN_FLAG, key));
    }
}

static bool BlockHasRegistrationAttempt(const CBlock& block)
{
    for (size_t i = 1; i < block.vtx.size(); i++)
        for (const CTxOut& out : block.vtx[i]->vout)
            if (IsVoteTokenRegistrationAttempt(out.scriptPubKey))
                return true;
    return false;
}

bool VoteTokenConnectBlock(const CBlock& block, const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    if (!IsVoteTokensActiveAfter(pindex->pprev))
        return true;
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (!voteRegistry.hashBestBlock.IsNull() && voteRegistry.hashBestBlock != hashPrev && !voteRegistry.mapVotes.empty())
        return error("%s: vote token registry at %s, not at the parent of %s", __func__,
                     voteRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());

    CVoteBlockUndo undo;
    if (voteRegistry.HasWork(pindex->nHeight) || BlockHasRegistrationAttempt(block)) {
        CBlockUndo blockUndo;
        if (!ReadBlockUndoFromDisk(blockUndo, pindex))
            return error("%s: no undo data for %s", __func__, pindex->GetBlockHash().GetHex());
        if (!voteRegistry.ApplyBlock(block, blockUndo, pindex->nHeight, pindex->GetBlockHash(), GetAssetsV2Height(pindex->pprev), undo))
            return false;
    }
    voteRegistry.hashBestBlock = pindex->GetBlockHash();
    voteRegistry.BeginUndo();
    if (!passetsdb)
        return true;
    CDBBatch batch(*passetsdb);
    WriteTouched(batch, undo);
    if (!undo.IsEmpty())
        batch.Write(std::make_pair(VOTE_UNDO_FLAG, pindex->GetBlockHash()), undo);
    batch.Write(VOTE_BEST_BLOCK_FLAG, pindex->GetBlockHash());
    return passetsdb->WriteBatch(batch);
}

bool VoteTokenDisconnectBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (voteRegistry.hashBestBlock != pindex->GetBlockHash()) {
        if (voteRegistry.mapVotes.empty())
            return true; // nothing was applied for it
        return error("%s: vote token registry at %s, not at %s", __func__, voteRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());
    }
    CVoteBlockUndo undo;
    if (!ReadVoteUndo(pindex->GetBlockHash(), undo))
        return error("%s: failed to read vote token undo data for %s", __func__, pindex->GetBlockHash().GetHex());
    voteRegistry.ApplyUndo(undo);
    voteRegistry.hashBestBlock = hashPrev;
    if (!passetsdb)
        return true;
    CDBBatch batch(*passetsdb);
    WriteTouched(batch, undo);
    batch.Erase(std::make_pair(VOTE_UNDO_FLAG, pindex->GetBlockHash()));
    batch.Write(VOTE_BEST_BLOCK_FLAG, hashPrev);
    return passetsdb->WriteBatch(batch);
}

bool VoteTokenRegistryAt(const CBlockIndex* pindex, CVoteRegistry& registry)
{
    AssertLockHeld(cs_main);
    registry = voteRegistry;
    registry.BeginUndo();
    if (registry.mapVotes.empty() || registry.hashBestBlock.IsNull()) {
        // Votes are only ever removed by undo, so an empty registry is empty at every ancestor too
        registry = CVoteRegistry();
        registry.hashBestBlock = pindex ? pindex->GetBlockHash() : uint256();
        return true;
    }
    auto it = mapBlockIndex.find(registry.hashBestBlock);
    if (it == mapBlockIndex.end() || !pindex)
        return false;
    const CBlockIndex* p = it->second;
    if (p->nHeight < pindex->nHeight || p->GetAncestor(pindex->nHeight) != pindex)
        return false;
    while (p != pindex) {
        CVoteBlockUndo undo;
        if (!ReadVoteUndo(p->GetBlockHash(), undo))
            return false;
        registry.ApplyUndo(undo);
        registry.hashBestBlock = p->pprev->GetBlockHash();
        p = p->pprev;
    }
    return true;
}

static bool VoteTokenReplay(const CBlockIndex* pfrom)
{
    const CBlockIndex* ptip = chainActive.Tip();
    for (int h = pfrom ? pfrom->nHeight + 1 : 0; ptip && h <= ptip->nHeight; h++) {
        const CBlockIndex* pindex = chainActive[h];
        if (!IsVoteTokensActiveAfter(pindex->pprev))
            continue;
        CBlock block;
        if (!ReadBlockFromDisk(block, pindex, GetParams().GetConsensus()))
            return error("%s: failed to read block %d to rebuild the vote token registry (try -reindex)", __func__, h);
        if (!VoteTokenConnectBlock(block, pindex))
            return false;
    }
    return true;
}

template <typename K>
static void EraseAllWithFlag(CDBBatch& batch, char flag)
{
    std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
    pcursor->Seek(std::make_pair(flag, K()));
    while (pcursor->Valid()) {
        std::pair<char, K> key;
        if (!pcursor->GetKey(key) || key.first != flag)
            break;
        batch.Erase(key);
        pcursor->Next();
    }
}

static bool VoteTokenRebuild()
{
    LogPrintf("%s: rebuilding the vote token registry from the block files\n", __func__);
    voteRegistry = CVoteRegistry();
    if (passetsdb) {
        CDBBatch batch(*passetsdb);
        EraseAllWithFlag<std::string>(batch, VOTE_RECORD_FLAG);
        EraseAllWithFlag<VoteRightKey>(batch, VOTE_RIGHT_FLAG);
        EraseAllWithFlag<VoteCoinKey>(batch, VOTE_COIN_FLAG);
        EraseAllWithFlag<uint256>(batch, VOTE_UNDO_FLAG);
        batch.Erase(VOTE_BEST_BLOCK_FLAG);
        if (!passetsdb->WriteBatch(batch))
            return false;
    }
    const CBlockIndex* ptip = chainActive.Tip();
    if (!ptip || !IsVoteTokensActiveAfter(ptip->pprev))
        return true;
    int lo = 0, hi = ptip->nHeight;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (IsVoteTokensActiveAfter(chainActive[mid]->pprev))
            hi = mid;
        else
            lo = mid + 1;
    }
    return VoteTokenReplay(lo > 0 ? chainActive[lo - 1] : nullptr);
}

/** Every vote needs its asset record, from the same block. Missing: a version without vote_tokens connected it. */
static bool VoteTokenCheckAssetRecords()
{
    for (const auto& item : voteRegistry.mapVotes) {
        CNewAsset asset;
        int nHeight = 0;
        uint256 hash;
        if (!passetsdb->ReadAssetData(item.first, asset, nHeight, hash) || hash != item.second.regBlock)
            return error("%s: %s was registered in a block connected by a version without vote_tokens", __func__, item.first);
    }
    return true;
}

template <typename K, typename V>
static bool LoadFlag(char flag, std::map<K, V>& map)
{
    std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
    pcursor->Seek(std::make_pair(flag, K()));
    while (pcursor->Valid()) {
        std::pair<char, K> key;
        if (!pcursor->GetKey(key) || key.first != flag)
            break;
        V value;
        if (!pcursor->GetValue(value))
            return false;
        map[key.second] = value;
        pcursor->Next();
    }
    return true;
}

bool VoteTokenLoad()
{
    LOCK(cs_main);
    voteRegistry = CVoteRegistry();
    if (!passetsdb)
        return false;
    if (!LoadFlag(VOTE_RECORD_FLAG, voteRegistry.mapVotes) || !LoadFlag(VOTE_RIGHT_FLAG, voteRegistry.mapRights) ||
        !LoadFlag(VOTE_COIN_FLAG, voteRegistry.mapCoins))
        return error("%s: failed to read the vote token registry", __func__);
    uint256 hashBest;
    if (passetsdb->Exists(VOTE_BEST_BLOCK_FLAG) && !passetsdb->Read(VOTE_BEST_BLOCK_FLAG, hashBest))
        return error("%s: failed to read the vote token registry's best block", __func__);
    voteRegistry.hashBestBlock = hashBest;
    voteRegistry.RebuildIndex();

    const CBlockIndex* ptip = chainActive.Tip();
    bool fOk = true;
    if (hashBest.IsNull()) {
        if (!voteRegistry.mapVotes.empty() || (ptip && IsVoteTokensActiveAfter(ptip->pprev)))
            fOk = VoteTokenRebuild();
    } else if (!ptip || hashBest != ptip->GetBlockHash()) {
        // Out of step with the chain state: undo back into the active chain, then replay forward to the tip
        auto it = mapBlockIndex.find(hashBest);
        const CBlockIndex* p = it == mapBlockIndex.end() ? nullptr : it->second;
        while (fOk && p && !chainActive.Contains(p)) {
            if (!voteRegistry.mapVotes.empty() && !VoteTokenDisconnectBlock(p))
                fOk = false;
            p = p->pprev;
        }
        if (!fOk || !p) {
            fOk = VoteTokenRebuild();
        } else {
            voteRegistry.hashBestBlock = p->GetBlockHash();
            LogPrintf("%s: bringing the vote token registry from block %s to the tip\n", __func__, p->GetBlockHash().GetHex());
            fOk = VoteTokenReplay(p);
            if (!fOk)
                fOk = VoteTokenRebuild();
        }
    }
    if (fOk)
        fOk = VoteTokenCheckAssetRecords();
    LogPrintf("Loaded %u vote tokens\n", voteRegistry.mapVotes.size());
    return fOk;
}

// ---------------------------------------------------------------------------------------------------------------------
// Mempool

bool CheckVoteTokenMempoolTx(const CTransaction& tx, const CCoinsViewCache& view, CAssetsCache* assetsCache, int nNextHeight,
                             int nAssetsV2Height, std::set<VoteRightKey>& setHolders, std::string& strError, const VotePriorTxs* pPrior)
{
    AssertLockHeld(cs_main);
    std::vector<Coin> spent;
    for (const CTxIn& in : tx.vin)
        spent.push_back(view.AccessCoin(in.prevout));
    CVoteBlockUndo undo;
    voteRegistry.BeginUndo();
    // The unconfirmed ancestors first, as a block takes them (their own checks were done when they came in)
    if (pPrior) {
        for (const auto& prior : *pPrior) {
            std::string strIgnored;
            voteRegistry.ProcessTx(*prior.first, prior.second, nNextHeight, uint256(), nAssetsV2Height, undo, nullptr, strIgnored, nullptr);
        }
    }
    CVoteCheckContext ctx{assetsCache, &view, nAssetsV2Height};
    const bool fOk = voteRegistry.ProcessTx(tx, spent, nNextHeight, uint256(), nAssetsV2Height, undo, &ctx, strError, &setHolders);
    voteRegistry.ApplyUndo(undo);
    voteRegistry.BeginUndo();
    return fOk;
}

VotePriorTxs VoteTokenMempoolAncestors(const CTransaction& tx, const CTxMemPool& pool, CCoinsView* pbase)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pool.cs);
    std::vector<std::pair<uint64_t, CTransactionRef>> vFound;
    std::set<uint256> setSeen;
    std::vector<const CTransaction*> vTodo{&tx};
    while (!vTodo.empty()) {
        const CTransaction* ptx = vTodo.back();
        vTodo.pop_back();
        for (const CTxIn& in : ptx->vin) {
            if (!setSeen.insert(in.prevout.hash).second)
                continue;
            auto it = pool.mapTx.find(in.prevout.hash);
            if (it == pool.mapTx.end())
                continue;
            vFound.emplace_back(it->GetCountWithAncestors(), it->GetSharedTx());
            vTodo.push_back(&it->GetTx());
        }
    }
    // Fewer ancestors first is an order in which every parent comes before its children
    std::sort(vFound.begin(), vFound.end(), [](const std::pair<uint64_t, CTransactionRef>& a, const std::pair<uint64_t, CTransactionRef>& b) {
        return a.first != b.first ? a.first < b.first : a.second->GetHash() < b.second->GetHash();
    });
    VotePriorTxs vPrior;
    CCoinsViewMemPool viewPool(pbase, pool);
    CCoinsViewCache cache(&viewPool);
    for (const auto& item : vFound) {
        std::vector<Coin> spent;
        for (const CTxIn& in : item.second->vin)
            spent.push_back(cache.AccessCoin(in.prevout));
        vPrior.emplace_back(item.second, std::move(spent));
    }
    return vPrior;
}

std::set<std::string> VoteTokensOfTx(const CTransaction& tx, const CCoinsViewCache* view, int nAssetsV2Height)
{
    std::set<std::string> names;
    for (const CTxOut& out : tx.vout) {
        std::string strName;
        CAmount nAmount;
        if (VoteTokenFromScript(out.scriptPubKey, true, strName, nAmount))
            names.insert(strName);
    }
    if (view) {
        for (const CTxIn& in : tx.vin) {
            const Coin& coin = view->AccessCoin(in.prevout);
            std::string strName;
            CAmount nAmount;
            if (!coin.IsSpent() && VoteTokenFromScript(coin.out.scriptPubKey, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height), strName, nAmount))
                names.insert(strName);
        }
    }
    return names;
}

bool IsVoteTokenExpiredAt(const std::string& strName, int nHeight)
{
    CVoteRecord record;
    return voteRegistry.Get(strName, record) && record.IsExpired(nHeight);
}

// ---------------------------------------------------------------------------------------------------------------------
// JSON

UniValue VoteRegistrationToJSON(const CVoteTokenRegistration& reg)
{
    UniValue obj(UniValue::VOBJ);
    obj.pushKV("name", reg.strName);
    obj.pushKV("source", reg.strSource);
    obj.pushKV("version", (int)reg.nVersion);
    obj.pushKV("options", (int)reg.nOptions);
    obj.pushKV("units", (int)reg.nUnits);
    obj.pushKV("ratio_numerator", (int64_t)reg.nRatioNum);
    obj.pushKV("ratio_denominator", (int64_t)reg.nRatioDen);
    obj.pushKV("snapshot_height", (int64_t)reg.nSnapshot);
    obj.pushKV("end_height", (int64_t)reg.nEnd);
    obj.pushKV("quorum", (int)reg.nQuorum);
    obj.pushKV("threshold", (int)reg.nThreshold);
    if (!reg.strHash.empty())
        obj.pushKV("document_hash", EncodeAssetData(reg.strHash));
    if (!reg.proposal.IsNull())
        obj.pushKV("proposal_txid", reg.proposal.GetHex());
    return obj;
}

UniValue VoteRecordToJSON(const CVoteRecord& r, int nTipHeight)
{
    UniValue obj = VoteRegistrationToJSON(r.reg);
    obj.pushKV("snapshot_height", r.nSnapshotHeight);
    obj.pushKV("registration_height", r.nRegHeight);
    obj.pushKV("registration_block", r.regBlock.GetHex());
    obj.pushKV("registration_txid", r.regTxid.GetHex());
    const int nNext = nTipHeight + 1;
    std::string state;
    if (nNext <= r.nSnapshotHeight)
        state = "before_snapshot";
    else if (nNext <= r.End())
        state = "open";
    else if (!r.fPruned)
        state = "expired";
    else
        state = "pruned";
    obj.pushKV("state", state);
    obj.pushKV("claims_from_height", r.nSnapshotHeight + 1);
    obj.pushKV("final_at_height", r.End() + VOTE_TOKEN_FINAL_DEPTH);
    obj.pushKV("prune_from_height", r.PruneFrom());
    obj.pushKV("minted", ValueFromAmount(r.nMinted));
    obj.pushKV("credited", ValueFromAmount(r.nCredited));
    obj.pushKV("claimed", ValueFromAmount(r.nClaimed));
    obj.pushKV("live_coins", (int64_t)r.nLiveCoins);
    obj.pushKV("pruned", r.fPruned);
    UniValue options(UniValue::VARR);
    for (size_t i = 0; i < r.vTally.size(); i++) {
        UniValue o(UniValue::VOBJ);
        o.pushKV("option", (int)i);
        CTxDestination dest;
        ExtractDestination(VoteTokenTallyScript(r.reg.strName, i), dest);
        o.pushKV("tally_address", EncodeDestination(dest));
        o.pushKV("votes", ValueFromAmount(r.vTally[i]));
        options.push_back(o);
    }
    obj.pushKV("tallies", options);
    return obj;
}

// ---------------------------------------------------------------------------------------------------------------------
// Wallet

#ifdef ENABLE_WALLET
bool CreateVoteTokenRegistrationTransaction(CWallet* pwallet, const CCoinControl& coinControl, const CVoteTokenRegistration& reg,
                                            std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey,
                                            CAmount& nFeeRequired)
{
    AssertLockHeld(cs_main);
    std::string strError;
    if (!reg.IsValid(strError)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, strError);
        return false;
    }
    CVoteRecord existing;
    if (voteRegistry.Get(reg.strName, existing)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, reg.strName + " already exists");
        return false;
    }
    {
        LOCK(mempool.cs);
        if (mempool.mapAssetToHash.count(reg.strName)) {
            error = std::make_pair(RPC_INVALID_PARAMETER, reg.strName + " has a registration in the mempool");
            return false;
        }
    }
    if (VOTE_TOKEN_BURN_AMOUNT > pwallet->GetBalance()) {
        error = std::make_pair(RPC_WALLET_INSUFFICIENT_FUNDS, "Insufficient funds: the registration burns 100 coins");
        return false;
    }

    // The owner token goes back to the address it is at
    const std::string strOwner = VoteTokenSourceBase(reg.strSource) + OWNER_TAG;
    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);
    std::vector<CRecipient> vecSend;
    {
        CAssetOutputEntry data;
        auto it = mapAssetCoins.find(strOwner);
        if (it == mapAssetCoins.end() || it->second.empty() ||
            !GetAssetData(it->second.front().tx->tx->vout[it->second.front().i].scriptPubKey, data, true)) {
            error = std::make_pair(RPC_INVALID_REQUEST, "Wallet doesn't have asset: " + strOwner);
            return false;
        }
        CScript ownerScript = GetScriptForDestination(data.destination);
        CAssetTransfer(strOwner, OWNER_ASSET_AMOUNT).ConstructTransaction(ownerScript);
        vecSend.push_back({ownerScript, 0, false});
    }
    vecSend.push_back({GetScriptForDestination(DecodeDestination(GetParams().IssueVoteTokenBurnAddress())), VOTE_TOKEN_BURN_AMOUNT, false});
    vecSend.push_back({reg.RegistrationScript(), 0, false});

    int nChangePosRet = -1;
    if (!pwallet->CreateTransactionWithTransferAsset(vecSend, wtxNew, reservekey, nFeeRequired, nChangePosRet, strError, coinControl)) {
        error = std::make_pair(RPC_TRANSACTION_ERROR, strError);
        return false;
    }
    return true;
}
#endif
