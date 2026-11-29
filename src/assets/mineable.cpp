// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Mineable assets (RavenProject/Ravencoin issue #1120), part of assets_v2.
// See docs/proposals/mineable-assets.md.

#include <assets/mineable.h>

#include <assets/assetdb.h>
#include <assets/assets.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <core_io.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/standard.h>
#include <streams.h>
#include <univalue.h>
#include <util.h>
#include <validation.h>
#include <version.h>
#include <versionbits.h>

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
    if (nPerBlock <= 0 || nTotal <= 0 || nTotal > MAX_MONEY || nPerBlock > nTotal) {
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
    return true;
}

CAmount CMineableAsset::RegistrationCost() const
{
    // 1 RVN per issuance block, at least 500 RVN; above MAX_MONEY the caller refuses it
    int64_t nBlocks = IssuanceBlocks();
    if (nBlocks > MAX_MONEY / MINEABLE_COST_PER_ISSUANCE_BLOCK)
        return MAX_MONEY + 1;
    return std::max(MINEABLE_MIN_COST, nBlocks * MINEABLE_COST_PER_ISSUANCE_BLOCK);
}

CScript CMineableAsset::RegistrationScript() const
{
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << *this;
    std::vector<unsigned char> data(MINEABLE_REGISTRATION_MAGIC.begin(), MINEABLE_REGISTRATION_MAGIC.end());
    data.insert(data.end(), ss.begin(), ss.end());
    return CScript() << OP_RETURN << data;
}

bool CMineableSchedule::IsDue(int nHeight) const
{
    int64_t k = (int64_t)nHeight - nStartHeight;
    if (k <= 0 || asset.nInterval <= 0 || k % asset.nInterval != 0)
        return false;
    return k / asset.nInterval <= asset.IssuanceBlocks();
}

int CMineableSchedule::LastHeight() const
{
    return nStartHeight + (int)(asset.IssuanceBlocks() * asset.nInterval);
}

CAmount CMineableSchedule::MaxMinedAt(int nHeight) const
{
    int64_t k = (int64_t)nHeight - nStartHeight;
    if (k <= 0 || asset.nInterval <= 0)
        return 0;
    int64_t n = std::min<int64_t>(k / asset.nInterval, asset.IssuanceBlocks());
    return n * asset.nPerBlock;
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

bool MineableRegistrationFromTx(const CTransaction& tx, CMineableAsset& asset)
{
    for (const CTxOut& out : tx.vout) {
        const CScript& script = out.scriptPubKey;
        if (script.size() < 2 || script[0] != OP_RETURN)
            continue;
        CScript::const_iterator pc = script.begin() + 1;
        opcodetype opcode;
        std::vector<unsigned char> data;
        if (!script.GetOp(pc, opcode, data) || pc != script.end())
            continue;
        if (data.size() < MINEABLE_REGISTRATION_MAGIC.size() ||
            !std::equal(MINEABLE_REGISTRATION_MAGIC.begin(), MINEABLE_REGISTRATION_MAGIC.end(), data.begin()))
            continue;
        try {
            CDataStream ss(std::vector<unsigned char>(data.begin() + MINEABLE_REGISTRATION_MAGIC.size(), data.end()), SER_NETWORK, PROTOCOL_VERSION);
            ss >> asset;
            if (!ss.empty())
                asset.SetNull(); // trailing bytes: malformed, reported by IsValid
        } catch (const std::exception&) {
            asset.SetNull();
        }
        return true;
    }
    return false;
}

bool IsAssetsV2ActiveAfter(const CBlockIndex* pindexPrev)
{
    LOCK(cs_main);
    return VersionBitsState(pindexPrev, GetParams().GetConsensus(), Consensus::DEPLOYMENT_ASSETS_V2, versionbitscache) == THRESHOLD_ACTIVE;
}

bool IsMineableTransferScript(const CScript& script)
{
    if (!script.IsTransferAsset())
        return false;
    CAssetTransfer transfer;
    std::string strAddress;
    AssetType type;
    return TransferAssetFromScript(script, transfer, strAddress) && IsAssetNameValid(transfer.strName, type) &&
           type == AssetType::MINEABLE;
}

/** Find the output of tx that carries strOwner (an owner token). Returns its index, or -1. */
static int FindOwnerOutput(const CTransaction& tx, const std::string& strOwner, CScript& baseScript)
{
    for (unsigned int i = 0; i < tx.vout.size(); i++) {
        CAssetTransfer transfer;
        std::string strAddress;
        if (TransferAssetFromScript(tx.vout[i].scriptPubKey, transfer, strAddress) && transfer.strName == strOwner) {
            CTxDestination dest = DecodeDestination(strAddress);
            baseScript = IsValidDestination(dest) ? GetScriptForDestination(dest) : CScript();
            return (int)i;
        }
    }
    return -1;
}

static std::string OwnerTokenOf(const std::string& strMineable)
{
    return strMineable.substr(1) + OWNER_TAG;
}

bool CheckMineableRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, const CMineableRegistry& registry,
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
        CMineableAsset other;
        CMutableTransaction single;
        single.vout.push_back(out);
        if (MineableRegistrationFromTx(CTransaction(single), other))
            nRegistrations++;
    }
    if (nRegistrations != 1) {
        strError = "bad-mineable-multiple-registrations";
        return false;
    }

    if (tx.IsNewAsset() || tx.IsReissueAsset() || tx.IsNewUniqueAsset() || tx.IsNewMsgChannelAsset() ||
        tx.IsNewQualifierAsset() || tx.IsNewRestrictedAsset()) {
        strError = "bad-mineable-combined-with-issuance";
        return false;
    }

    if (!asset.IsValid(strError))
        return false;

    const std::string strOwner = OwnerTokenOf(asset.strName);

    // The issuer must hold the root's owner token: it must be spent here (and, by the asset balance
    // rules, sent on in an output)
    bool fOwnerIn = false;
    for (const CTxIn& in : tx.vin) {
        const Coin& coin = inputs.AccessCoin(in.prevout);
        std::string strName;
        CAmount nAmount;
        if (!coin.IsSpent() && GetAssetInfoFromScript(coin.out.scriptPubKey, strName, nAmount) && strName == strOwner) {
            fOwnerIn = true;
            break;
        }
    }
    if (!fOwnerIn) {
        strError = "bad-mineable-missing-owner-token";
        return false;
    }

    // The fund share follows the owner token; it starts where the token goes in this transaction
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

    // Burn: 1 RVN per issuance block, at least 500 RVN
    CAmount nCost = asset.RegistrationCost();
    CScript burnScript = GetScriptForDestination(DecodeDestination(GetParams().IssueAssetBurnAddress()));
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
        if (!out.scriptPubKey.IsAssetScript() && !out.scriptPubKey.IsNullAsset())
            continue;
        CAssetTransfer transfer;
        std::string strAddress;
        AssetType type;
        if (!out.scriptPubKey.IsTransferAsset() || !TransferAssetFromScript(out.scriptPubKey, transfer, strAddress) ||
            !IsAssetNameValid(transfer.strName, type) || type != AssetType::MINEABLE) {
            strError = "bad-cb-asset-not-mineable";
            return false;
        }
        if (!fActive) {
            strError = "bad-cb-mineable-not-active";
            return false;
        }
        if (out.nValue != 0 || transfer.nAmount <= 0 || !transfer.message.empty() || transfer.nExpireTime != 0) {
            strError = "bad-cb-mineable-output";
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
        if (!registry.Get(item.first, schedule) || !schedule.IsDue(nHeight)) {
            strError = "bad-cb-mineable-not-due";
            return false;
        }

        const CAmount nMinerAmount = schedule.asset.nPerBlock - schedule.asset.nFundAmount;
        CScript fundOutput;
        if (schedule.asset.nFundAmount > 0)
            fundOutput = MineableTransferScript(schedule.fundScript, item.first, schedule.asset.nFundAmount);

        // Exactly one output to the owner token's address (if any fund amount) and exactly one to the miner
        bool fFundSeen = schedule.asset.nFundAmount == 0;
        bool fMinerSeen = false;
        for (const CTxOut* out : item.second) {
            CAssetTransfer transfer;
            std::string strAddress;
            TransferAssetFromScript(out->scriptPubKey, transfer, strAddress);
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
        if (!schedule.IsDue(nHeight))
            continue;
        CMineableClaim claim;
        claim.strName = item.first;
        claim.nMinerAmount = schedule.asset.nPerBlock - schedule.asset.nFundAmount;
        claim.nFundAmount = schedule.asset.nFundAmount;
        claim.fundScript = schedule.fundScript;
        vClaims.push_back(claim);
    }
    return vClaims;
}

std::vector<CTxOut> MineableClaimOutputs(const CMineableRegistry& registry, const CScript& minerScript, int nHeight)
{
    std::vector<CTxOut> vOut;
    // Asset data can only follow a P2PKH (or, with assets on P2SH, a P2SH) script. Turn a bare
    // pay-to-pubkey miner script into P2PKH for the asset part; skip anything else.
    CScript minerBase;
    txnouttype type;
    std::vector<std::vector<unsigned char>> vSolutions;
    if (!Solver(minerScript, type, vSolutions))
        return vOut;
    if (type == TX_PUBKEYHASH)
        minerBase = minerScript;
    else if (type == TX_PUBKEY)
        minerBase = GetScriptForDestination(CPubKey(vSolutions[0]).GetID());
    else
        return vOut;

    std::vector<CMineableClaim> vDue = registry.DueClaims(nHeight);
    const size_t nDue = vDue.size();
    const size_t nTake = std::min<size_t>(nDue, MINEABLE_MAX_CLAIMS_PER_BLOCK);
    const size_t nFirst = nDue > MINEABLE_MAX_CLAIMS_PER_BLOCK ? (size_t)nHeight % nDue : 0;
    for (size_t i = 0; i < nTake; i++) {
        const CMineableClaim& claim = vDue[(nFirst + i) % nDue];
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

    // Coinbase claims (validated: each claim is a whole issuance)
    if (!block.vtx.empty()) {
        std::set<std::string> setClaimed;
        for (const CTxOut& out : block.vtx[0]->vout) {
            CAssetTransfer transfer;
            std::string strAddress;
            if (IsMineableTransferScript(out.scriptPubKey) && TransferAssetFromScript(out.scriptPubKey, transfer, strAddress))
                setClaimed.insert(transfer.strName);
        }
        for (const std::string& strName : setClaimed) {
            auto it = mapSchedules.find(strName);
            if (it == mapSchedules.end())
                continue;
            touch(strName);
            it->second.nMinted += it->second.asset.nPerBlock;
            it->second.nClaimedBlocks++;
            assert(it->second.nMinted <= it->second.asset.nTotal);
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
                int n = FindOwnerOutput(tx, OwnerTokenOf(strName), baseScript);
                if (n >= 0 && !baseScript.empty()) {
                    schedule.ownerOutpoint = COutPoint(tx.GetHash(), n);
                    schedule.fundScript = baseScript;
                    mapOwners[schedule.ownerOutpoint] = strName;
                } else {
                    // Not possible under the asset rules (an owner token is always sent on); keep the last script
                    schedule.ownerOutpoint.SetNull();
                }
            }
        }

        CMineableAsset asset;
        if (MineableRegistrationFromTx(tx, asset)) {
            // Validated by CheckMineableRegistration in ConnectBlock
            CMineableSchedule schedule;
            schedule.asset = asset;
            int n = FindOwnerOutput(tx, OwnerTokenOf(asset.strName), schedule.fundScript);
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
    if (pindex->nHeight > MINEABLE_UNDO_DEPTH) {
        const CBlockIndex* pold = pindex->GetAncestor(pindex->nHeight - MINEABLE_UNDO_DEPTH);
        if (pold)
            batch.Erase(std::make_pair(MINEABLE_UNDO_FLAG, pold->GetBlockHash()));
    }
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
    if (p->nHeight < pindex->nHeight || p->GetAncestor(pindex->nHeight) != pindex ||
        p->nHeight - pindex->nHeight >= MINEABLE_UNDO_DEPTH)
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
        if (!MineableConnectBlock(block, pindex))
            return false;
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
    LogPrintf("Loaded %u mineable asset schedules\n", mineableRegistry.mapSchedules.size());
    return fOk;
}

UniValue MineableScheduleToJSON(const CMineableSchedule& schedule, int nTipHeight)
{
    const CMineableAsset& asset = schedule.asset;
    UniValue obj(UniValue::VOBJ);
    obj.push_back(Pair("name", asset.strName));
    obj.push_back(Pair("total", ValueFromAmount(asset.nTotal)));
    obj.push_back(Pair("per_block", ValueFromAmount(asset.nPerBlock)));
    obj.push_back(Pair("interval", asset.nInterval));
    obj.push_back(Pair("units", asset.nUnits));
    obj.push_back(Pair("fund_amount", ValueFromAmount(asset.nFundAmount)));
    CTxDestination dest;
    obj.push_back(Pair("fund_address", ExtractDestination(schedule.fundScript, dest) ? EncodeDestination(dest) : ""));
    obj.push_back(Pair("owner_outpoint", schedule.ownerOutpoint.IsNull() ? "" :
                       strprintf("%s:%u", schedule.ownerOutpoint.hash.GetHex(), schedule.ownerOutpoint.n)));
    obj.push_back(Pair("start_height", schedule.nStartHeight));
    obj.push_back(Pair("last_height", schedule.LastHeight()));
    obj.push_back(Pair("issuance_blocks", asset.IssuanceBlocks()));
    obj.push_back(Pair("registration_cost", ValueFromAmount(asset.RegistrationCost())));
    obj.push_back(Pair("minted", ValueFromAmount(schedule.nMinted)));
    obj.push_back(Pair("claimed_blocks", schedule.nClaimedBlocks));
    obj.push_back(Pair("scheduled_so_far", ValueFromAmount(schedule.MaxMinedAt(nTipHeight))));
    obj.push_back(Pair("skipped", ValueFromAmount(schedule.SkippedAt(nTipHeight))));
    obj.push_back(Pair("remaining", ValueFromAmount(schedule.RemainingAt(nTipHeight))));
    int nNext = -1;
    for (int h = nTipHeight + 1; h <= schedule.LastHeight() && h <= nTipHeight + 1 + asset.nInterval; h++) {
        if (schedule.IsDue(h)) {
            nNext = h;
            break;
        }
    }
    obj.push_back(Pair("next_issuance_height", nNext));
    return obj;
}
