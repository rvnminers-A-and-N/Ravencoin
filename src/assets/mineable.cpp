// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// PROTOTYPE for review: mineable assets (RavenProject/Ravencoin issue #1120).
// See docs/proposals/mineable-assets.md.

#include <assets/mineable.h>

#include <assets/assetdb.h>
#include <assets/assets.h>
#include <base58.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <core_io.h>
#include <primitives/transaction.h>
#include <script/standard.h>
#include <streams.h>
#include <univalue.h>
#include <util.h>
#include <validation.h>
#include <version.h>
#include <versionbits.h>

CMineableRegistry mineableRegistry;

static const char MINEABLE_FLAG = 'G';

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
    // 1 RVN per issuance block, at least 500 RVN. IssuanceBlocks() <= MAX_MONEY / 1, so no overflow
    // as long as the result is compared with MAX_MONEY by the caller.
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

bool IsMineableActiveAfter(const CBlockIndex* pindexPrev)
{
    LOCK(cs_main);
    return VersionBitsState(pindexPrev, GetParams().GetConsensus(), Consensus::DEPLOYMENT_MINEABLE_ASSETS, versionbitscache) == THRESHOLD_ACTIVE;
}

bool AreMineableAssetsDeployed()
{
    return VersionBitsTipState(GetParams().GetConsensus(), Consensus::DEPLOYMENT_MINEABLE_ASSETS) == THRESHOLD_ACTIVE;
}

bool CheckMineableRegistration(const CTransaction& tx, const CCoinsViewCache& inputs, CAssetsCache* assetCache,
                               const uint256& blockHash, CMineableSchedule& schedule, std::string& strError)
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

    const std::string strRoot = asset.strName.substr(1);
    const std::string strOwner = strRoot + OWNER_TAG;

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

    // The fund address is where the owner token goes in this transaction
    CScript fundScript;
    for (const CTxOut& out : tx.vout) {
        CAssetTransfer transfer;
        std::string strAddress;
        if (TransferAssetFromScript(out.scriptPubKey, transfer, strAddress) && transfer.strName == strOwner) {
            CTxDestination dest = DecodeDestination(strAddress);
            if (!IsValidDestination(dest)) {
                strError = "bad-mineable-owner-destination";
                return false;
            }
            fundScript = GetScriptForDestination(dest);
            break;
        }
    }
    if (fundScript.empty()) {
        strError = "bad-mineable-owner-token-not-sent-on";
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

    CMineableSchedule existing;
    const bool fSameBlock = mineableRegistry.Get(asset.strName, existing) && !blockHash.IsNull() &&
                            existing.registrationBlock == blockHash;
    if (!fSameBlock && assetCache && !fReindex && assetCache->CheckIfAssetExists(asset.strName)) {
        strError = "bad-mineable-already-exists";
        return false;
    }
    if (!fSameBlock && mineableRegistry.Get(asset.strName, existing)) {
        strError = "bad-mineable-already-registered";
        return false;
    }

    schedule.asset = asset;
    schedule.fundScript = fundScript;
    return true;
}

static CScript MineableTransferScript(const CScript& base, const std::string& strName, CAmount nAmount)
{
    CScript script = base;
    CAssetTransfer transfer(strName, nAmount);
    transfer.ConstructTransaction(script);
    return script;
}

bool CheckCoinbaseMineableOutputs(const CTransaction& coinbase, int nHeight, bool fActive, std::string& strError)
{
    // Group the coinbase's mineable asset outputs by asset
    std::map<std::string, std::vector<const CTxOut*>> mapOutputs;
    for (const CTxOut& out : coinbase.vout) {
        if (!out.scriptPubKey.IsAssetScript())
            continue;
        CAssetTransfer transfer;
        std::string strAddress;
        AssetType type;
        if (!TransferAssetFromScript(out.scriptPubKey, transfer, strAddress) ||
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

    for (const auto& item : mapOutputs) {
        CMineableSchedule schedule;
        if (!mineableRegistry.Get(item.first, schedule) || !schedule.IsDue(nHeight)) {
            strError = "bad-cb-mineable-not-due";
            return false;
        }

        const CAmount nMinerAmount = schedule.asset.nPerBlock - schedule.asset.nFundAmount;
        CScript fundOutput;
        if (schedule.asset.nFundAmount > 0)
            fundOutput = MineableTransferScript(schedule.fundScript, item.first, schedule.asset.nFundAmount);

        // Exactly one output to the fund address (if any fund amount) and exactly one to the miner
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

void AppendMineableOutputs(CMutableTransaction& coinbase, const CScript& minerScript, int nHeight)
{
    // Asset data can only follow a P2PKH (or, with assets on P2SH, a P2SH) script. Turn a bare
    // pay-to-pubkey miner script into P2PKH for the asset part; skip anything else.
    CScript minerBase;
    txnouttype type;
    std::vector<std::vector<unsigned char>> vSolutions;
    if (!Solver(minerScript, type, vSolutions))
        return;
    if (type == TX_PUBKEYHASH)
        minerBase = minerScript;
    else if (type == TX_PUBKEY)
        minerBase = GetScriptForDestination(CPubKey(vSolutions[0]).GetID());
    else
        return;

    for (const auto& item : mineableRegistry.mapSchedules) {
        const CMineableSchedule& schedule = item.second;
        if (!schedule.IsDue(nHeight))
            continue;
        const CAmount nMinerAmount = schedule.asset.nPerBlock - schedule.asset.nFundAmount;
        coinbase.vout.emplace_back(0, MineableTransferScript(minerBase, item.first, nMinerAmount));
        if (schedule.asset.nFundAmount > 0)
            coinbase.vout.emplace_back(0, MineableTransferScript(schedule.fundScript, item.first, schedule.asset.nFundAmount));
    }
}

bool CMineableRegistry::Load()
{
    mapSchedules.clear();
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
        // Drop schedules written for blocks that are not in the active chain (e.g. after a crash
        // between writing the schedule and flushing the chain state); they are written again when
        // their block is connected.
        {
            LOCK(cs_main);
            auto it = mapBlockIndex.find(schedule.registrationBlock);
            if (it == mapBlockIndex.end() || !chainActive.Contains(it->second)) {
                LogPrintf("%s: dropping mineable schedule %s (block %s not in the active chain)\n", __func__,
                          key.second, schedule.registrationBlock.GetHex());
                passetsdb->Erase(std::make_pair(MINEABLE_FLAG, key.second));
                pcursor->Next();
                continue;
            }
        }
        mapSchedules[key.second] = schedule;
        pcursor->Next();
    }
    LogPrintf("Loaded %u mineable asset schedules\n", mapSchedules.size());
    return true;
}

bool CMineableRegistry::Add(const CMineableSchedule& schedule)
{
    mapSchedules[schedule.asset.strName] = schedule;
    return passetsdb && passetsdb->Write(std::make_pair(MINEABLE_FLAG, schedule.asset.strName), schedule);
}

bool CMineableRegistry::Remove(const std::string& strName)
{
    mapSchedules.erase(strName);
    return passetsdb && passetsdb->Erase(std::make_pair(MINEABLE_FLAG, strName));
}

bool CMineableRegistry::Get(const std::string& strName, CMineableSchedule& schedule) const
{
    auto it = mapSchedules.find(strName);
    if (it == mapSchedules.end())
        return false;
    schedule = it->second;
    return true;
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
    obj.push_back(Pair("start_height", schedule.nStartHeight));
    obj.push_back(Pair("last_height", schedule.LastHeight()));
    obj.push_back(Pair("issuance_blocks", asset.IssuanceBlocks()));
    obj.push_back(Pair("registration_cost", ValueFromAmount(asset.RegistrationCost())));
    obj.push_back(Pair("max_mined_so_far", ValueFromAmount(schedule.MaxMinedAt(nTipHeight))));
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
