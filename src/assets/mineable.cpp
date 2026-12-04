// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Mineable assets (RavenProject/Ravencoin issue #1120), part of assets_v2.
// See docs/proposals/mineable-assets.md.

#include <assets/mineable.h>

#include <assets/assetdb.h>
#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <core_io.h>
#include <crypto/common.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <rpc/protocol.h>
#include <script/standard.h>
#include <streams.h>
#include <txmempool.h>
#include <univalue.h>
#include <util.h>
#include <utilmoneystr.h>
#include <utilstrencodings.h>
#include <validation.h>
#include <version.h>
#include <versionbits.h>
#ifdef ENABLE_WALLET
#include <wallet/coincontrol.h>
#include <wallet/wallet.h>
#endif

CMineableRegistry mineableRegistry;

//! Asset DB keys: schedules, per-block undo, the last block applied
static const char MINEABLE_FLAG = 'G';
static const char MINEABLE_UNDO_FLAG = 'g';
static const char MINEABLE_BEST_BLOCK_FLAG = 'h';

bool CMineableAsset::IsValid(std::string& strError) const
{
    AssetType type;
    if (!IsAssetNameValid(strName, type) || type != AssetType::MINEABLE) {
        strError = "bad-mineable-name";
        return false;
    }
    if (nUnits < 0 || nUnits > 8) {
        strError = "bad-mineable-units";
        return false;
    }
    // Issue #1120: min 1 (whole unit), max 21 billion, which is also the most any asset may have (MAX_MONEY)
    if (nPerBlock <= 0 || nTotal < MINEABLE_MIN_TOTAL || nTotal > MINEABLE_MAX_TOTAL || nPerBlock > nTotal) {
        strError = "bad-mineable-amounts";
        return false;
    }
    if (nTotal % nPerBlock != 0) {
        strError = "bad-mineable-total-not-multiple-of-per-block";
        return false;
    }
    if (!CheckAmountWithUnits(nTotal, nUnits) || !CheckAmountWithUnits(nPerBlock, nUnits) ||
        (nFundAmount > 0 && !CheckAmountWithUnits(nFundAmount, nUnits))) {
        strError = "bad-mineable-amount-units";
        return false;
    }
    if (nFundAmount < 0 || nFundAmount >= nPerBlock) {
        strError = "bad-mineable-fund-amount";
        return false;
    }
    if (nInterval < MINEABLE_MIN_INTERVAL || nInterval > MINEABLE_MAX_INTERVAL) {
        strError = "bad-mineable-interval";
        return false;
    }
    // None, an IPFS CIDv0 multihash (sha2-256) or a txid, as for other assets
    const bool fIpfs = strHash.size() == 34 && strHash[0] == IPFS_SHA2_256 && strHash[1] == IPFS_SHA2_256_LEN;
    if (!strHash.empty() && !fIpfs && strHash.size() != 32) {
        strError = "bad-mineable-hash";
        return false;
    }
    return true;
}

static void PushLE64(std::vector<unsigned char>& data, uint64_t n)
{
    unsigned char buf[8];
    WriteLE64(buf, n);
    data.insert(data.end(), buf, buf + 8);
}

std::vector<unsigned char> CMineableAsset::EncodePayload() const
{
    std::vector<unsigned char> data(MINEABLE_REGISTRATION_MAGIC.begin(), MINEABLE_REGISTRATION_MAGIC.end());
    data.push_back(MINEABLE_PAYLOAD_VERSION);
    data.push_back(strHash.empty() ? 0 : MINEABLE_FLAG_HASH);
    PushLE64(data, nTotal);
    PushLE64(data, nPerBlock);
    PushLE64(data, nFundAmount);
    data.push_back(nInterval & 0xff);
    data.push_back((nInterval >> 8) & 0xff);
    data.push_back((unsigned char)nUnits);
    data.push_back((unsigned char)strName.size());
    data.insert(data.end(), strName.begin(), strName.end());
    if (!strHash.empty()) {
        // The memory form of an IPFS hash has its 0x12 0x20 prefix; a txid is the bare 32 bytes
        const bool fIpfs = strHash.size() == 34;
        data.push_back((unsigned char)(fIpfs ? IPFS_SHA2_256 : TXID_NOTIFIER));
        data.push_back((unsigned char)IPFS_SHA2_256_LEN);
        data.insert(data.end(), strHash.begin() + (fIpfs ? 2 : 0), strHash.end());
    }
    return data;
}

bool CMineableAsset::DecodePayload(const std::vector<unsigned char>& data)
{
    SetNull();
    if (data.size() < MINEABLE_PAYLOAD_FIXED_SIZE ||
        !std::equal(MINEABLE_REGISTRATION_MAGIC.begin(), MINEABLE_REGISTRATION_MAGIC.end(), data.begin()))
        return false;
    const uint8_t nFlags = data[5];
    if (data[4] != MINEABLE_PAYLOAD_VERSION || (nFlags & ~MINEABLE_FLAG_HASH) != 0)
        return false;
    const size_t nNameSize = data[33];
    const bool fHash = nFlags & MINEABLE_FLAG_HASH;
    if (data.size() != MINEABLE_PAYLOAD_FIXED_SIZE + nNameSize + (fHash ? MINEABLE_PAYLOAD_HASH_SIZE : 0))
        return false;
    const uint64_t nTotalIn = ReadLE64(&data[6]), nPerBlockIn = ReadLE64(&data[14]), nFundIn = ReadLE64(&data[22]);
    if (nTotalIn > (uint64_t)MAX_MONEY || nPerBlockIn > (uint64_t)MAX_MONEY || nFundIn > (uint64_t)MAX_MONEY || data[32] > MAX_UNIT)
        return false;
    std::string strHashIn;
    if (fHash) {
        auto it = data.begin() + MINEABLE_PAYLOAD_FIXED_SIZE + nNameSize;
        if ((it[0] != (unsigned char)IPFS_SHA2_256 && it[0] != (unsigned char)TXID_NOTIFIER) ||
            it[1] != (unsigned char)IPFS_SHA2_256_LEN)
            return false;
        strHashIn.assign(it + (it[0] == (unsigned char)IPFS_SHA2_256 ? 0 : 2), data.end());
    }
    strName.assign(data.begin() + MINEABLE_PAYLOAD_FIXED_SIZE, data.begin() + MINEABLE_PAYLOAD_FIXED_SIZE + nNameSize);
    nTotal = nTotalIn;
    nPerBlock = nPerBlockIn;
    nFundAmount = nFundIn;
    nInterval = ReadLE16(&data[30]);
    nUnits = data[32];
    strHash = strHashIn;
    return true;
}

CNewAsset CMineableAsset::ToNewAsset() const
{
    return CNewAsset(strName, 0, nUnits, 0, strHash.empty() ? 0 : 1, strHash);
}

CAmount CMineableAsset::RegistrationCost() const
{
    // 1 RVN per scheduled payout, at least 500 RVN; above MAX_MONEY the caller refuses it
    int64_t nBlocks = Payouts();
    if (nBlocks > MAX_MONEY / MINEABLE_COST_PER_PAYOUT)
        return MAX_MONEY + 1;
    return std::max(MINEABLE_MIN_COST, nBlocks * MINEABLE_COST_PER_PAYOUT);
}

CScript CMineableAsset::RegistrationScript() const
{
    return CScript() << OP_RETURN << EncodePayload();
}

int64_t CMineableSchedule::LastHeight() const
{
    return nStartHeight + asset.Payouts() * asset.nInterval;
}

int64_t CMineableSchedule::NextHeight(int nHeight) const
{
    if (asset.nInterval <= 0)
        return -1;
    const int64_t nElapsed = std::max<int64_t>(0, (int64_t)nHeight - nStartHeight);
    const int64_t nNext = nStartHeight + (nElapsed / asset.nInterval + 1) * asset.nInterval;
    return nNext <= LastHeight() ? nNext : -1;
}

int64_t CMineableSchedule::MaturedPayouts(int nHeight) const
{
    int64_t k = (int64_t)nHeight - nStartHeight;
    if (k <= 0 || asset.nInterval <= 0)
        return 0;
    return std::min<int64_t>(k / asset.nInterval, asset.Payouts());
}

CScript MineableDestination(const CScript& script)
{
    auto front = [&](size_t nSize) {
        if (script.size() < nSize || (script.size() > nSize && script[nSize] != OP_RVN_ASSET))
            return CScript();
        return CScript(script.begin(), script.begin() + nSize);
    };
    const CScript keyHash = front(25); // P2PKH and P2AH
    if (keyHash.IsPayToPublicKeyHash() || keyHash.IsPayToAssetAuthHash())
        return keyHash;
    const CScript scriptHash = front(23);
    if (scriptHash.IsPayToScriptHash())
        return scriptHash;
    return CScript();
}

CScript MineableTransferSuffix(const std::string& strName, CAmount nAmount)
{
    CScript script;
    CAssetTransfer(strName, nAmount).ConstructTransaction(script);
    return script;
}

static CScript MineableTransferScript(const CScript& base, const std::string& strName, CAmount nAmount)
{
    CScript script = base;
    CAssetTransfer(strName, nAmount).ConstructTransaction(script);
    return script;
}

bool IsMineableRegistrationAttempt(const CScript& script)
{
    if (script.size() < 2 || script[0] != OP_RETURN)
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype opcode;
    std::vector<unsigned char> data;
    return script.GetOp(pc, opcode, data) && data.size() >= MINEABLE_REGISTRATION_MAGIC.size() &&
           std::equal(MINEABLE_REGISTRATION_MAGIC.begin(), MINEABLE_REGISTRATION_MAGIC.end(), data.begin());
}

bool MineableRegistrationFromScript(const CScript& script, CMineableAsset& asset)
{
    asset.SetNull();
    if (!IsMineableRegistrationAttempt(script))
        return false;
    CScript::const_iterator pc = script.begin() + 1;
    opcodetype opcode;
    std::vector<unsigned char> data;
    script.GetOp(pc, opcode, data);
    // Exactly one, minimally pushed payload: there is one script per registration
    if (asset.DecodePayload(data) && asset.RegistrationScript() == script)
        return true;
    asset.SetNull();
    return false;
}

bool MineableRegistrationFromTx(const CTransaction& tx, CMineableAsset& asset)
{
    asset.SetNull();
    int nAttempts = 0;
    for (const CTxOut& out : tx.vout) {
        if (!IsMineableRegistrationAttempt(out.scriptPubKey))
            continue;
        nAttempts++;
        MineableRegistrationFromScript(out.scriptPubKey, asset);
    }
    if (nAttempts > 1)
        asset.SetNull();
    return nAttempts > 0;
}

bool IsMineableTransferScript(const CScript& script, bool fAssetsV2)
{
    CAssetTransfer transfer;
    std::string strAddress;
    AssetType type;
    return IsScriptTransferAsset(script, fAssetsV2) && TransferAssetFromScript(script, transfer, strAddress, fAssetsV2) && IsAssetNameValid(transfer.strName, type) &&
           type == AssetType::MINEABLE;
}

/** Find the output of tx that carries strOwner (an owner token). Returns its index, or -1. */
static int FindOwnerOutput(const CTransaction& tx, const std::string& strOwner, CScript& baseScript)
{
    for (unsigned int i = 0; i < tx.vout.size(); i++) {
        CAssetTransfer transfer;
        std::string strAddress;
        if (TransferAssetFromScript(tx.vout[i].scriptPubKey, transfer, strAddress, true) && transfer.strName == strOwner) {
            baseScript = MineableDestination(tx.vout[i].scriptPubKey);
            return (int)i;
        }
    }
    return -1;
}

std::string MineableFundToken(const std::string& strName)
{
    return strName.substr(1) + OWNER_TAG;
}

std::string MineableRegistrationAddress(const CTransaction& tx, const std::string& strName)
{
    CScript base;
    CTxDestination dest;
    FindOwnerOutput(tx, MineableFundToken(strName), base);
    ExtractDestination(base, dest);
    return EncodeDestination(dest);
}

std::vector<std::string> MineableRequiredTokens(const std::string& strName)
{
    // Issue #1120, requirement 2: the root's ownership token, and for a sub-asset that token as well
    std::vector<std::string> vTokens{MineableFundToken(strName)};
    const size_t nSlash = strName.find('/');
    if (nSlash != std::string::npos)
        vTokens.push_back(strName.substr(1, nSlash - 1) + OWNER_TAG);
    return vTokens;
}

bool CheckMineableRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, const CMineableRegistry& registry,
                               const std::set<std::string>* setRegisteredInBlock, CMineableSchedule& schedule,
                               std::string& strError)
{
    CMineableAsset asset;
    if (!MineableRegistrationFromTx(tx, asset)) {
        strError = "bad-mineable-no-registration";
        return false;
    }

    int nRegistrations = 0;
    for (const CTxOut& out : tx.vout) {
        if (!IsMineableRegistrationAttempt(out.scriptPubKey))
            continue;
        nRegistrations++;
        if (!MineableRegistrationFromScript(out.scriptPubKey, asset)) {
            strError = "bad-mineable-payload";
            return false;
        }
        if (out.nValue != 0) {
            strError = "bad-mineable-payload-value";
            return false;
        }
    }
    if (nRegistrations != 1) {
        strError = "bad-mineable-multiple-registrations";
        return false;
    }

    if (tx.IsNewAsset(true) || tx.IsReissueAsset(true) || tx.IsNewUniqueAsset(true) || tx.IsNewMsgChannelAsset(true) ||
        tx.IsNewQualifierAsset(true) || tx.IsNewRestrictedAsset(true)) {
        strError = "bad-mineable-combined-with-issuance";
        return false;
    }

    if (!asset.IsValid(strError))
        return false;

    const std::string strOwner = MineableFundToken(asset.strName);

    // The issuer must hold the owner tokens: each must be spent here (and, by the asset balance rules, sent
    // on in an output)
    std::set<std::string> setSpent;
    for (const CTxIn& in : tx.vin) {
        const Coin& coin = inputs.AccessCoin(in.prevout);
        std::string strName;
        CAmount nAmount;
        if (!coin.IsSpent() && GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount, IsAssetsV2Coin(coin.nHeight, nAssetsV2Height)))
            setSpent.insert(strName);
    }
    for (const std::string& strToken : MineableRequiredTokens(asset.strName)) {
        if (!setSpent.count(strToken)) {
            strError = "bad-mineable-missing-owner-token";
            return false;
        }
    }

    // The fund share follows the owner token named like the asset; it starts where it goes in this transaction
    CScript fundScript;
    int nOwnerOut = FindOwnerOutput(tx, strOwner, fundScript);
    if (nOwnerOut < 0) {
        strError = "bad-mineable-owner-token-not-sent-on";
        return false;
    }
    if (fundScript.empty()) {
        strError = "bad-mineable-owner-destination";
        return false;
    }

    // Burn: 1 RVN per scheduled payout, at least 500 RVN
    CAmount nCost = asset.RegistrationCost();
    CScript burnScript = GetScriptForDestination(DecodeDestination(GetParams().IssueMineableAssetBurnAddress()));
    CAmount nBurned = 0;
    for (const CTxOut& out : tx.vout) {
        if (out.scriptPubKey == burnScript)
            nBurned += out.nValue;
    }
    if (nCost > MAX_MONEY || nBurned < nCost) {
        strError = "bad-mineable-burn-amount";
        return false;
    }

    // "&" names exist only through registrations, so the registry is the authority on them
    CMineableSchedule existing;
    if (registry.Get(asset.strName, existing) || (setRegisteredInBlock && setRegisteredInBlock->count(asset.strName))) {
        strError = "bad-mineable-already-exists";
        return false;
    }

    schedule = CMineableSchedule();
    schedule.asset = asset;
    schedule.fundScript = fundScript;
    schedule.ownerOutpoint = COutPoint(tx.GetHash(), nOwnerOut);
    return true;
}

bool CheckCoinbaseMineableOutputs(const CTransaction& coinbase, int nHeight, bool fActive,
                                  const CMineableRegistry& registry, std::string& strError)
{
    // Group the coinbase's mineable asset outputs by asset
    std::map<std::string, std::vector<const CTxOut*>> mapOutputs;
    for (const CTxOut& out : coinbase.vout) {
        int nType, nStart;
        bool fIsOwner;
        if (!out.scriptPubKey.IsAssetScript(nType, fIsOwner, nStart, fActive) && !out.scriptPubKey.IsNullAsset())
            continue;
        CAssetTransfer transfer;
        std::string strAddress;
        AssetType type;
        if (!IsScriptTransferAsset(out.scriptPubKey, fActive) || !TransferAssetFromScript(out.scriptPubKey, transfer, strAddress, fActive) ||
            !IsAssetNameValid(transfer.strName, type) || type != AssetType::MINEABLE) {
            strError = "bad-cb-asset-not-mineable";
            return false;
        }
        if (!fActive) {
            strError = "assets-v2-not-active";
            return false;
        }
        if (out.nValue != 0 || transfer.nAmount <= 0 || !transfer.message.empty() || transfer.nExpireTime != 0) {
            strError = "bad-cb-mineable-output";
            return false;
        }
        // Exactly a transfer on an allowed base: no other encoding of the same data, nothing after it
        const CScript base = MineableDestination(out.scriptPubKey);
        if (base.empty() || out.scriptPubKey != MineableTransferScript(base, transfer.strName, transfer.nAmount)) {
            strError = "bad-cb-mineable-destination";
            return false;
        }
        mapOutputs[transfer.strName].push_back(&out);
    }

    if (mapOutputs.size() > MINEABLE_MAX_CLAIMS_PER_BLOCK) {
        strError = "bad-cb-mineable-too-many-claims";
        return false;
    }

    for (const auto& item : mapOutputs) {
        CMineableSchedule schedule;
        const int64_t nPayouts = registry.Get(item.first, schedule) ? schedule.ClaimablePayouts(nHeight) : 0;
        if (nPayouts <= 0) {
            strError = "bad-cb-mineable-no-backlog";
            return false;
        }

        const CAmount nMinerAmount = nPayouts * (schedule.asset.nPerBlock - schedule.asset.nFundAmount);
        CScript fundOutput;
        if (schedule.asset.nFundAmount > 0)
            fundOutput = MineableTransferScript(schedule.fundScript, item.first, nPayouts * schedule.asset.nFundAmount);

        // Exactly one output to the owner token's address (if any fund amount) and exactly one to the miner
        bool fFundSeen = schedule.asset.nFundAmount == 0;
        bool fMinerSeen = false;
        for (const CTxOut* out : item.second) {
            CAssetTransfer transfer;
            std::string strAddress;
            TransferAssetFromScript(out->scriptPubKey, transfer, strAddress, true);
            if (!fFundSeen && out->scriptPubKey == fundOutput) {
                fFundSeen = true;
            } else if (!fMinerSeen && transfer.nAmount == nMinerAmount) {
                fMinerSeen = true;
            } else {
                strError = "bad-cb-mineable-amounts";
                return false;
            }
        }
        if (!fFundSeen || !fMinerSeen) {
            strError = "bad-cb-mineable-incomplete";
            return false;
        }
    }
    return true;
}

std::vector<CMineableClaim> CMineableRegistry::DueClaims(int nHeight) const
{
    std::vector<CMineableClaim> vClaims;
    for (const auto& item : mapSchedules) {
        const CMineableSchedule& schedule = item.second;
        const int64_t nPayouts = schedule.ClaimablePayouts(nHeight);
        if (nPayouts <= 0)
            continue;
        CMineableClaim claim;
        claim.strName = item.first;
        claim.nPayouts = nPayouts;
        claim.nBacklog = schedule.Backlog(nHeight);
        claim.nMinerAmount = nPayouts * (schedule.asset.nPerBlock - schedule.asset.nFundAmount);
        claim.nFundAmount = nPayouts * schedule.asset.nFundAmount;
        claim.fundScript = schedule.fundScript;
        claim.nUnits = schedule.asset.nUnits;
        vClaims.push_back(claim);
    }
    return vClaims;
}

std::vector<CMineableClaim> SelectMineableClaims(const CMineableRegistry& registry, int nHeight)
{
    std::vector<CMineableClaim> vDue = registry.DueClaims(nHeight);
    const size_t nDue = vDue.size();
    if (nDue <= MINEABLE_MAX_CLAIMS_PER_BLOCK)
        return vDue;
    std::vector<CMineableClaim> vSelected;
    for (size_t i = 0; i < MINEABLE_MAX_CLAIMS_PER_BLOCK; i++)
        vSelected.push_back(vDue[((size_t)nHeight + i) % nDue]);
    return vSelected;
}

void MineableClaimReserve(const CMineableRegistry& registry, int nHeight, size_t& nBytes, unsigned int& nSigOps)
{
    // A pool may pick any claims up to the cap, so reserve for the largest ones
    const CScript base = GetScriptForDestination(CKeyID());
    std::vector<size_t> vSizes;
    unsigned int nOutputs = 0;
    for (const CMineableClaim& claim : registry.DueClaims(nHeight)) {
        size_t n = ::GetSerializeSize(CTxOut(0, MineableTransferScript(base, claim.strName, claim.nMinerAmount)), SER_NETWORK, PROTOCOL_VERSION);
        if (claim.nFundAmount > 0)
            n += ::GetSerializeSize(CTxOut(0, MineableTransferScript(claim.fundScript, claim.strName, claim.nFundAmount)), SER_NETWORK, PROTOCOL_VERSION);
        nOutputs += claim.nFundAmount > 0 ? 2 : 1;
        vSizes.push_back(n);
    }
    std::sort(vSizes.rbegin(), vSizes.rend());
    if (vSizes.size() > MINEABLE_MAX_CLAIMS_PER_BLOCK)
        vSizes.resize(MINEABLE_MAX_CLAIMS_PER_BLOCK);
    nBytes = 0;
    for (size_t n : vSizes)
        nBytes += n;
    nSigOps = std::min(nOutputs, 2 * MINEABLE_MAX_CLAIMS_PER_BLOCK);
}

std::vector<CTxOut> MineableClaimOutputs(const CMineableRegistry& registry, const CScript& minerScript, int nHeight)
{
    std::vector<CTxOut> vOut;
    // Turn a bare pay-to-pubkey miner script into P2PKH for the asset part; skip what can't carry asset data
    CScript minerBase = MineableDestination(minerScript);
    txnouttype type, scriptType;
    std::vector<std::vector<unsigned char>> vSolutions;
    if (minerBase.empty() && Solver(minerScript, type, scriptType, vSolutions) && type == TX_PUBKEY)
        minerBase = MineableDestination(GetScriptForDestination(CPubKey(vSolutions[0]).GetID()));
    if (minerBase.empty())
        return vOut;

    for (const CMineableClaim& claim : SelectMineableClaims(registry, nHeight)) {
        vOut.emplace_back(0, MineableTransferScript(minerBase, claim.strName, claim.nMinerAmount));
        if (claim.nFundAmount > 0)
            vOut.emplace_back(0, MineableTransferScript(claim.fundScript, claim.strName, claim.nFundAmount));
    }
    return vOut;
}

bool CMineableRegistry::Get(const std::string& strName, CMineableSchedule& schedule) const
{
    auto it = mapSchedules.find(strName);
    if (it == mapSchedules.end())
        return false;
    schedule = it->second;
    return true;
}

void CMineableRegistry::ApplyBlock(const CBlock& block, int nHeight, const uint256& hash, CMineableBlockUndo& undo)
{
    undo.vEntries.clear();
    std::set<std::string> setTouched;
    auto touch = [&](const std::string& strName) {
        if (!setTouched.insert(strName).second)
            return;
        CMineableBlockUndo::Entry entry;
        entry.strName = strName;
        auto it = mapSchedules.find(strName);
        entry.fExisted = it != mapSchedules.end();
        if (entry.fExisted)
            entry.schedule = it->second;
        undo.vEntries.push_back(entry);
    };

    // Coinbase claims (validated: each pays exactly ClaimablePayouts)
    if (!block.vtx.empty()) {
        std::set<std::string> setClaimed;
        for (const CTxOut& out : block.vtx[0]->vout) {
            CAssetTransfer transfer;
            std::string strAddress;
            if (IsMineableTransferScript(out.scriptPubKey, true) && TransferAssetFromScript(out.scriptPubKey, transfer, strAddress, true))
                setClaimed.insert(transfer.strName);
        }
        for (const std::string& strName : setClaimed) {
            auto it = mapSchedules.find(strName);
            if (it == mapSchedules.end())
                continue;
            touch(strName);
            it->second.nClaimed += it->second.ClaimablePayouts(nHeight);
            assert(it->second.nClaimed <= it->second.asset.Payouts());
        }
    }

    // Owner token moves and registrations, in block order
    std::map<COutPoint, std::string> mapOwners;
    for (const auto& item : mapSchedules)
        if (!item.second.ownerOutpoint.IsNull())
            mapOwners[item.second.ownerOutpoint] = item.first;

    for (size_t i = 1; i < block.vtx.size(); i++) {
        const CTransaction& tx = *block.vtx[i];
        if (!mapOwners.empty()) {
            for (const CTxIn& in : tx.vin) {
                auto itOwner = mapOwners.find(in.prevout);
                if (itOwner == mapOwners.end())
                    continue;
                const std::string strName = itOwner->second;
                mapOwners.erase(itOwner);
                touch(strName);
                CMineableSchedule& schedule = mapSchedules[strName];
                CScript baseScript;
                int n = FindOwnerOutput(tx, MineableFundToken(strName), baseScript);
                if (n >= 0) {
                    schedule.ownerOutpoint = COutPoint(tx.GetHash(), n);
                    mapOwners[schedule.ownerOutpoint] = strName;
                    // A block may move the token to a script that is no destination for payouts. The fund share then
                    // stays at the token's last destination, until the token moves to one again.
                    if (!baseScript.empty())
                        schedule.fundScript = baseScript;
                } else {
                    // Not possible under the asset rules: an owner token that is spent is sent on
                    schedule.ownerOutpoint.SetNull();
                }
            }
        }

        CMineableAsset asset;
        if (MineableRegistrationFromTx(tx, asset) && !asset.strName.empty()) {
            // Validated by CheckMineableRegistration in ConnectBlock
            CMineableSchedule schedule;
            schedule.asset = asset;
            int n = FindOwnerOutput(tx, MineableFundToken(asset.strName), schedule.fundScript);
            if (n >= 0)
                schedule.ownerOutpoint = COutPoint(tx.GetHash(), n);
            schedule.nStartHeight = nHeight;
            schedule.registrationBlock = hash;
            touch(asset.strName);
            mapSchedules[asset.strName] = schedule;
            if (n >= 0)
                mapOwners[schedule.ownerOutpoint] = asset.strName;
        }
    }
    hashBestBlock = hash;
}

void CMineableRegistry::ApplyUndo(const CMineableBlockUndo& undo, const uint256& hashPrev)
{
    for (auto it = undo.vEntries.rbegin(); it != undo.vEntries.rend(); ++it) {
        if (it->fExisted)
            mapSchedules[it->strName] = it->schedule;
        else
            mapSchedules.erase(it->strName);
    }
    hashBestBlock = hashPrev;
}

std::string MineableDigestLine(const CMineableSchedule& schedule)
{
    const CMineableAsset& asset = schedule.asset;
    return strprintf("M|%s|%d|%d|%d|%d|%d|%s|%d|%d|%s", asset.strName, asset.nTotal, asset.nPerBlock, asset.nInterval, (int)asset.nUnits,
                     asset.nFundAmount, HexStr(EncodeAssetHashField(asset.strHash)), schedule.nStartHeight, schedule.nClaimed,
                     HexStr(schedule.fundScript.begin(), schedule.fundScript.end()));
}

static void WriteUndoneEntries(CDBBatch& batch, const CMineableBlockUndo& undo)
{
    for (const auto& entry : undo.vEntries) {
        CMineableSchedule schedule;
        if (mineableRegistry.Get(entry.strName, schedule))
            batch.Write(std::make_pair(MINEABLE_FLAG, entry.strName), schedule);
        else
            batch.Erase(std::make_pair(MINEABLE_FLAG, entry.strName));
    }
}

bool MineableConnectBlock(const CBlock& block, const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (!mineableRegistry.hashBestBlock.IsNull() && mineableRegistry.hashBestBlock != hashPrev &&
        !mineableRegistry.mapSchedules.empty())
        return error("%s: mineable registry at %s, not at the parent of %s", __func__,
                     mineableRegistry.hashBestBlock.GetHex(), pindex->GetBlockHash().GetHex());

    CMineableBlockUndo undo;
    mineableRegistry.ApplyBlock(block, pindex->nHeight, pindex->GetBlockHash(), undo);
    if (!passetsdb)
        return true;

    CDBBatch batch(*passetsdb);
    WriteUndoneEntries(batch, undo);
    if (!undo.vEntries.empty())
        batch.Write(std::make_pair(MINEABLE_UNDO_FLAG, pindex->GetBlockHash()), undo);
    batch.Write(MINEABLE_BEST_BLOCK_FLAG, pindex->GetBlockHash());
    return passetsdb->WriteBatch(batch);
}

static bool ReadMineableUndo(const uint256& hash, CMineableBlockUndo& undo)
{
    undo.vEntries.clear();
    if (!passetsdb || !passetsdb->Exists(std::make_pair(MINEABLE_UNDO_FLAG, hash)))
        return true; // no record: the block changed nothing
    return passetsdb->Read(std::make_pair(MINEABLE_UNDO_FLAG, hash), undo);
}

bool MineableDisconnectBlock(const CBlockIndex* pindex)
{
    AssertLockHeld(cs_main);
    const uint256 hashPrev = pindex->pprev ? pindex->pprev->GetBlockHash() : uint256();
    if (mineableRegistry.hashBestBlock != pindex->GetBlockHash()) {
        if (mineableRegistry.mapSchedules.empty())
            return true; // nothing was applied for it
        return error("%s: mineable registry at %s, not at %s", __func__, mineableRegistry.hashBestBlock.GetHex(),
                     pindex->GetBlockHash().GetHex());
    }

    CMineableBlockUndo undo;
    if (!ReadMineableUndo(pindex->GetBlockHash(), undo))
        return error("%s: failed to read mineable undo data for %s", __func__, pindex->GetBlockHash().GetHex());
    mineableRegistry.ApplyUndo(undo, hashPrev);
    if (!passetsdb)
        return true;

    CDBBatch batch(*passetsdb);
    WriteUndoneEntries(batch, undo);
    batch.Erase(std::make_pair(MINEABLE_UNDO_FLAG, pindex->GetBlockHash()));
    batch.Write(MINEABLE_BEST_BLOCK_FLAG, hashPrev);
    return passetsdb->WriteBatch(batch);
}

bool MineableRegistryAt(const CBlockIndex* pindex, CMineableRegistry& registry)
{
    AssertLockHeld(cs_main);
    registry = mineableRegistry;
    if (registry.mapSchedules.empty() || registry.hashBestBlock.IsNull()) {
        // Schedules are only ever removed by undo, so an empty registry is empty at every ancestor too
        registry.mapSchedules.clear();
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
        CMineableBlockUndo undo;
        if (!ReadMineableUndo(p->GetBlockHash(), undo))
            return false;
        registry.ApplyUndo(undo, p->pprev->GetBlockHash());
        p = p->pprev;
    }
    return true;
}

static bool MineableReplay(const CBlockIndex* pfrom)
{
    // Apply every assets_v2 block after pfrom (in the active chain) up to the tip
    const CBlockIndex* ptip = chainActive.Tip();
    for (int h = pfrom ? pfrom->nHeight + 1 : 0; ptip && h <= ptip->nHeight; h++) {
        const CBlockIndex* pindex = chainActive[h];
        if (!IsAssetsV2ActiveAfter(pindex->pprev))
            continue;
        CBlock block;
        if (!ReadBlockFromDisk(block, pindex, GetParams().GetConsensus()))
            return error("%s: failed to read block %d to rebuild the mineable registry (try -reindex)", __func__, h);
        // These blocks were connected before, but maybe by a version that doesn't know assets_v2 and takes any
        // registration for plain data
        for (size_t i = 1; i < block.vtx.size(); i++) {
            CMineableAsset asset;
            CMineableSchedule schedule;
            if (MineableRegistrationFromTx(*block.vtx[i], asset) && (asset.strName.empty() || mineableRegistry.Get(asset.strName, schedule)))
                return error("%s: block %d has an invalid registration", __func__, h);
        }
        if (!MineableConnectBlock(block, pindex))
            return false;
    }
    return true;
}

/**
 * The asset database must have a record for every schedule and no other for an "&" name. A record without a schedule
 * is left by a version that disconnected the registration without knowing it, or by a crash between two writes: erase
 * it. A schedule without a record, or with the record of another block, means that a version without assets_v2
 * connected the registration; its checks were not made, so the chain state has to be rebuilt.
 */
static bool MineableCheckAssetRecords()
{
    std::vector<std::string> vNames;
    if (!passetsdb->MineableAssetNames(vNames))
        return false;
    for (const std::string& strName : vNames) {
        CMineableSchedule schedule;
        if (mineableRegistry.Get(strName, schedule))
            continue;
        LogPrintf("%s: erasing the record of %s, which has no schedule\n", __func__, strName);
        if (passetsCache)
            passetsCache->Erase(strName);
        if (!passetsdb->EraseAssetData(strName) || !passetsdb->EraseAssetAddressEntries(strName))
            return false;
    }
    for (const auto& item : mineableRegistry.mapSchedules) {
        CNewAsset asset;
        int nHeight = 0;
        uint256 hash;
        if (!passetsdb->ReadAssetData(item.first, asset, nHeight, hash) || hash != item.second.registrationBlock)
            return error("%s: %s was registered in a block connected by a version without assets_v2", __func__, item.first);
    }
    return true;
}

static bool MineableRebuild()
{
    LogPrintf("%s: rebuilding the mineable asset registry from the block files\n", __func__);
    mineableRegistry = CMineableRegistry();
    if (passetsdb) {
        CDBBatch batch(*passetsdb);
        {
            std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
            pcursor->Seek(std::make_pair(MINEABLE_FLAG, std::string()));
            std::pair<char, std::string> key;
            while (pcursor->Valid() && pcursor->GetKey(key) && key.first == MINEABLE_FLAG) {
                batch.Erase(key);
                pcursor->Next();
            }
        }
        {
            std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
            pcursor->Seek(std::make_pair(MINEABLE_UNDO_FLAG, uint256()));
            std::pair<char, uint256> key;
            while (pcursor->Valid() && pcursor->GetKey(key) && key.first == MINEABLE_UNDO_FLAG) {
                batch.Erase(key);
                pcursor->Next();
            }
        }
        batch.Erase(MINEABLE_BEST_BLOCK_FLAG);
        if (!passetsdb->WriteBatch(batch))
            return false;
    }

    // assets_v2 is active from some height on (ACTIVE is final); find the first such block
    const CBlockIndex* ptip = chainActive.Tip();
    if (!ptip || !IsAssetsV2ActiveAfter(ptip->pprev))
        return true;
    int lo = 0, hi = ptip->nHeight;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (IsAssetsV2ActiveAfter(chainActive[mid]->pprev))
            hi = mid;
        else
            lo = mid + 1;
    }
    return MineableReplay(lo > 0 ? chainActive[lo - 1] : nullptr);
}

bool MineableLoad()
{
    LOCK(cs_main);
    mineableRegistry = CMineableRegistry();
    if (!passetsdb)
        return false;

    std::unique_ptr<CDBIterator> pcursor(passetsdb->NewIterator());
    pcursor->Seek(std::make_pair(MINEABLE_FLAG, std::string()));
    while (pcursor->Valid()) {
        std::pair<char, std::string> key;
        if (!pcursor->GetKey(key) || key.first != MINEABLE_FLAG)
            break;
        CMineableSchedule schedule;
        if (!pcursor->GetValue(schedule))
            return error("%s: failed to read mineable schedule %s", __func__, key.second);
        mineableRegistry.mapSchedules[key.second] = schedule;
        pcursor->Next();
    }
    uint256 hashBest;
    if (passetsdb->Exists(MINEABLE_BEST_BLOCK_FLAG) && !passetsdb->Read(MINEABLE_BEST_BLOCK_FLAG, hashBest))
        return error("%s: failed to read the mineable registry's best block", __func__);
    mineableRegistry.hashBestBlock = hashBest;

    const CBlockIndex* ptip = chainActive.Tip();
    bool fOk = true;
    if (hashBest.IsNull()) {
        // Nothing applied yet. That is right unless schedules exist or the tip already has assets_v2 active.
        if (!mineableRegistry.mapSchedules.empty() || (ptip && IsAssetsV2ActiveAfter(ptip->pprev)))
            fOk = MineableRebuild();
    } else if (!ptip || hashBest != ptip->GetBlockHash()) {
        // Out of step with the chain state (a crash between the two writes, or -reindex-chainstate):
        // undo back into the active chain, then replay forward to the tip
        auto it = mapBlockIndex.find(hashBest);
        const CBlockIndex* p = it == mapBlockIndex.end() ? nullptr : it->second;
        while (fOk && p && !chainActive.Contains(p) && !mineableRegistry.mapSchedules.empty()) {
            if (!MineableDisconnectBlock(p))
                fOk = false;
            p = p->pprev;
        }
        if (!fOk || !p) {
            fOk = MineableRebuild();
        } else {
            LogPrintf("%s: bringing the mineable registry from block %s to the tip\n", __func__, p->GetBlockHash().GetHex());
            fOk = MineableReplay(chainActive.FindFork(p));
            if (!fOk)
                fOk = MineableRebuild();
        }
    }
    if (fOk)
        fOk = MineableCheckAssetRecords();
    LogPrintf("Loaded %u mineable asset schedules\n", mineableRegistry.mapSchedules.size());
    return fOk;
}

UniValue MineableAssetToJSON(const CMineableAsset& asset)
{
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("name", asset.strName));
    obj.push_back(Pair("total", ValueFromAmount(asset.nTotal)));
    obj.push_back(Pair("per_block", ValueFromAmount(asset.nPerBlock)));
    obj.push_back(Pair("interval", asset.nInterval));
    obj.push_back(Pair("units", asset.nUnits));
    obj.push_back(Pair("fund_amount", ValueFromAmount(asset.nFundAmount)));
    obj.push_back(Pair("has_ipfs", !asset.strHash.empty()));
    if (!asset.strHash.empty())
        obj.push_back(Pair(asset.strHash.size() == 32 ? "txid" : "ipfs_hash", EncodeAssetData(asset.strHash)));
    return obj;
}

UniValue MineableScheduleToJSON(const CMineableSchedule& schedule, int nTipHeight)
{
    const CMineableAsset& asset = schedule.asset;
    UniValue obj = MineableAssetToJSON(asset);
    obj.push_back(Pair("fund_token", MineableFundToken(asset.strName)));
    CTxDestination dest;
    obj.push_back(Pair("fund_address", ExtractDestination(schedule.fundScript, dest) ? EncodeDestination(dest) : ""));
    obj.push_back(Pair("owner_outpoint", schedule.ownerOutpoint.IsNull() ? "" :
                       strprintf("%s:%u", schedule.ownerOutpoint.hash.GetHex(), schedule.ownerOutpoint.n)));
    obj.push_back(Pair("start_height", schedule.nStartHeight));
    obj.push_back(Pair("last_height", schedule.LastHeight()));
    obj.push_back(Pair("payouts", asset.Payouts()));
    obj.push_back(Pair("registration_cost", ValueFromAmount(asset.RegistrationCost())));
    obj.push_back(Pair("payouts_matured", schedule.MaturedPayouts(nTipHeight)));
    obj.push_back(Pair("payouts_claimed", schedule.nClaimed));
    obj.push_back(Pair("minted", ValueFromAmount(schedule.Minted())));
    obj.push_back(Pair("remaining", ValueFromAmount(schedule.Remaining())));
    // Backlog and claim of the next block, as in its getblocktemplate
    const int64_t nBacklog = schedule.Backlog(nTipHeight + 1), nClaimable = schedule.ClaimablePayouts(nTipHeight + 1);
    obj.push_back(Pair("backlog", nBacklog));
    obj.push_back(Pair("backlog_amount", ValueFromAmount(nBacklog * asset.nPerBlock)));
    obj.push_back(Pair("claimable", nClaimable));
    obj.push_back(Pair("claimable_amount", ValueFromAmount(nClaimable * asset.nPerBlock)));
    obj.push_back(Pair("complete", schedule.IsComplete()));
    obj.push_back(Pair("next_payout_height", schedule.NextHeight(nTipHeight)));
    return obj;
}

#ifdef ENABLE_WALLET
bool CreateMineableTransaction(CWallet* pwallet, const CCoinControl& coinControl, const CMineableAsset& asset,
                               std::pair<int, std::string>& error, CWalletTx& wtxNew, CReserveKey& reservekey,
                               CAmount& nFeeRequired)
{
    AssertLockHeld(cs_main);
    std::string strError;
    if (!asset.IsValid(strError)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, strError);
        return false;
    }
    CMineableSchedule schedule;
    if (mineableRegistry.Get(asset.strName, schedule)) {
        error = std::make_pair(RPC_INVALID_PARAMETER, asset.strName + " is already registered");
        return false;
    }
    {
        LOCK(mempool.cs);
        if (mempool.mapAssetToHash.count(asset.strName)) {
            error = std::make_pair(RPC_INVALID_PARAMETER, asset.strName + " has a registration in the mempool");
            return false;
        }
    }
    const CAmount nCost = asset.RegistrationCost();
    if (nCost > pwallet->GetBalance()) {
        error = std::make_pair(RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds: the registration burns %s RVN", FormatMoney(nCost)));
        return false;
    }

    // Each owner token goes back to the address it is at, so the fund address does not change by registering
    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);
    std::vector<CRecipient> vecSend;
    for (const std::string& strToken : MineableRequiredTokens(asset.strName)) {
        CAssetOutputEntry data;
        auto it = mapAssetCoins.find(strToken);
        if (it == mapAssetCoins.end() || it->second.empty() ||
            !GetAssetData(it->second.front().tx->tx->vout[it->second.front().i].scriptPubKey, data, true)) {
            error = std::make_pair(RPC_INVALID_REQUEST, "Wallet doesn't have asset: " + strToken);
            return false;
        }
        vecSend.push_back({MineableTransferScript(GetScriptForDestination(data.destination), strToken, OWNER_ASSET_AMOUNT), 0, false});
    }
    vecSend.push_back({GetScriptForDestination(DecodeDestination(GetParams().IssueMineableAssetBurnAddress())), nCost, false});
    vecSend.push_back({asset.RegistrationScript(), 0, false});

    int nChangePosRet = -1;
    if (!pwallet->CreateTransactionWithTransferAsset(vecSend, wtxNew, reservekey, nFeeRequired, nChangePosRet, strError, coinControl)) {
        error = std::make_pair(RPC_TRANSACTION_ERROR, strError);
        return false;
    }

    // What the mempool will check, before the wallet keeps the transaction
    CCoinsView viewDummy;
    CCoinsViewCache view(&viewDummy);
    {
        LOCK(mempool.cs);
        CCoinsViewMemPool viewMempool(pcoinsTip, mempool);
        view.SetBackend(viewMempool);
        for (const CTxIn& in : wtxNew.tx->vin)
            view.AccessCoin(in.prevout);
        view.SetBackend(viewDummy);
    }
    if (!CheckMineableRegistration(*wtxNew.tx, view, GetAssetsV2Height(chainActive.Tip()), mineableRegistry, nullptr, schedule, strError)) {
        error = std::make_pair(RPC_TRANSACTION_ERROR, strError);
        return false;
    }
    return true;
}
#endif
