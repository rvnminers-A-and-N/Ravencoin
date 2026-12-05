// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "evo/specialtx.h"

#include "chain.h"
#include "chainparams.h"
#include "coins.h"
#include "consensus/validation.h"
#include "evo/deterministicmns.h"
#include "evo/providertx.h"
#include "hash.h"
#include "script/standard.h"
#include "txmempool.h"
#include "validation.h"
#include "versionbits.h"

uint256 CalcTxInputsHash(const CTransaction& tx)
{
    CHashWriter hw(SER_GETHASH, CLIENT_VERSION);
    for (const auto& in : tx.vin) {
        hw << in.prevout;
    }
    return hw.GetHash();
}

bool IsNativeMasternodesActive(const CBlockIndex* pindexPrev, const Consensus::Params& params)
{
    AssertLockHeld(cs_main);
    return VersionBitsState(pindexPrev, params, Consensus::DEPLOYMENT_NATIVE_MN, versionbitscache) == THRESHOLD_ACTIVE;
}

namespace {
bool CheckService(const CService& addr, const Consensus::Params& params, CValidationState& state)
{
    if (!addr.IsValid() || addr.GetPort() == 0 || !(addr.IsIPv4() || addr.IsIPv6())) {
        return state.DoS(10, false, REJECT_INVALID, "bad-protx-addr");
    }
    if (!params.fMasternodeLocalAddresses && !addr.IsRoutable()) {
        return state.DoS(10, false, REJECT_INVALID, "bad-protx-addr-not-routable");
    }
    return true;
}

bool CheckPayoutScript(const CScript& script)
{
    return script.IsPayToPublicKeyHash() || script.IsPayToScriptHash();
}

bool CheckInputsHash(const CTransaction& tx, const uint256& inputsHash, CValidationState& state)
{
    if (inputsHash != CalcTxInputsHash(tx)) {
        return state.DoS(100, false, REJECT_INVALID, "bad-protx-inputs-hash");
    }
    return true;
}

bool CheckProRegTx(const CTransaction& tx, int nHeight, const CCoinsViewCache* view, const Consensus::Params& params,
                   CDeterministicMNList& list, CValidationState& state)
{
    CProRegTx ptx;
    if (!GetTxPayload(tx, ptx)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-payload");
    if (ptx.nVersion != CProRegTx::CURRENT_VERSION) return state.DoS(100, false, REJECT_INVALID, "bad-protx-version");
    if (ptx.nType != 0) return state.DoS(100, false, REJECT_INVALID, "bad-protx-type");
    if (ptx.nMode != 0) return state.DoS(100, false, REJECT_INVALID, "bad-protx-mode");

    COutPoint collateral;
    CScript collateralScript;
    bool fInternal = ptx.collateralOutpoint.hash.IsNull();
    if (fInternal) {
        if (ptx.collateralOutpoint.n >= tx.vout.size()) return state.DoS(100, false, REJECT_INVALID, "bad-protx-collateral-index");
        collateral = COutPoint(tx.GetHash(), ptx.collateralOutpoint.n);
        collateralScript = tx.vout[ptx.collateralOutpoint.n].scriptPubKey;
    } else {
        collateral = ptx.collateralOutpoint;
    }

    if (view) {
        if (ptx.nOperatorReward > 10000) return state.DoS(100, false, REJECT_INVALID, "bad-protx-operator-reward");
        if (ptx.keyIDOwner.IsNull() || ptx.keyIDVoting.IsNull()) return state.DoS(10, false, REJECT_INVALID, "bad-protx-key-null");
        if (!ptx.pubKeyOperator.IsValid()) return state.DoS(10, false, REJECT_INVALID, "bad-protx-operator-key-invalid");
        if (!CheckPayoutScript(ptx.scriptPayout)) return state.DoS(10, false, REJECT_INVALID, "bad-protx-payee");
        if (!CheckService(ptx.addr, params, state)) return false;
        if (!CheckInputsHash(tx, ptx.inputsHash, state)) return false;

        CAmount nCollateralValue;
        if (fInternal) {
            nCollateralValue = tx.vout[ptx.collateralOutpoint.n].nValue;
            if (!ptx.vchSig.empty()) return state.DoS(100, false, REJECT_INVALID, "bad-protx-sig");
        } else {
            const Coin& coin = view->AccessCoin(collateral);
            if (coin.IsSpent()) return state.DoS(10, false, REJECT_INVALID, "bad-protx-collateral");
            nCollateralValue = coin.out.nValue;
            collateralScript = coin.out.scriptPubKey;
            for (const auto& in : tx.vin) {
                if (in.prevout == collateral) return state.DoS(100, false, REJECT_INVALID, "bad-protx-collateral-spent");
            }
        }
        if (nCollateralValue != params.nMasternodeCollateral) return state.DoS(100, false, REJECT_INVALID, "bad-protx-collateral-amount");
        if (!collateralScript.IsPayToPublicKeyHash()) return state.DoS(100, false, REJECT_INVALID, "bad-protx-collateral-pkh");
        if (!fInternal) {
            CTxDestination dest;
            if (!ExtractDestination(collateralScript, dest) || !boost::get<CKeyID>(&dest)) {
                return state.DoS(100, false, REJECT_INVALID, "bad-protx-collateral-dest");
            }
            CHashWriter ss(SER_GETHASH, 0);
            ss << strMessageMagic << ptx.MakeSignString();
            CPubKey pubkey;
            if (!pubkey.RecoverCompact(ss.GetHash(), ptx.vchSig) || pubkey.GetID() != *boost::get<CKeyID>(&dest)) {
                return state.DoS(100, false, REJECT_INVALID, "bad-protx-sig");
            }
        }
        if (!ptx.sigPoP.VerifyPossession(ptx.pubKeyOperator)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-pop");

        if (list.GetByCollateral(collateral)) return state.DoS(10, false, REJECT_DUPLICATE, "bad-protx-collateral-reuse");
        if (list.GetByOwner(ptx.keyIDOwner)) return state.DoS(10, false, REJECT_DUPLICATE, "bad-protx-dup-owner-key");
        if (list.GetByOperatorKey(ptx.pubKeyOperator)) return state.DoS(10, false, REJECT_DUPLICATE, "bad-protx-dup-operator-key");
        if (list.GetByService(ptx.addr)) return state.DoS(10, false, REJECT_DUPLICATE, "bad-protx-dup-addr");
    }

    CDeterministicMN mn;
    mn.proTxHash = tx.GetHash();
    mn.collateralOutpoint = collateral;
    mn.nOperatorReward = ptx.nOperatorReward;
    mn.state.nRegisteredHeight = nHeight;
    mn.state.nLastServiceHeight = nHeight;
    mn.state.keyIDOwner = ptx.keyIDOwner;
    mn.state.pubKeyOperator = ptx.pubKeyOperator;
    mn.state.keyIDVoting = ptx.keyIDVoting;
    mn.state.addr = ptx.addr;
    mn.state.scriptPayout = ptx.scriptPayout;
    list.mnMap[mn.proTxHash] = mn;
    return true;
}

bool CheckProUpServTx(const CTransaction& tx, int nHeight, const CCoinsViewCache* view, const Consensus::Params& params,
                      CDeterministicMNList& list, CValidationState& state)
{
    CProUpServTx ptx;
    if (!GetTxPayload(tx, ptx)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-payload");
    if (ptx.nVersion != CProUpServTx::CURRENT_VERSION) return state.DoS(100, false, REJECT_INVALID, "bad-protx-version");
    const CDeterministicMN* mn = list.Get(ptx.proTxHash);
    if (!mn) return state.DoS(100, false, REJECT_INVALID, "bad-protx-hash");
    if (view) {
        if (mn->state.nRevokedHeight >= 0) return state.DoS(10, false, REJECT_INVALID, "bad-protx-revoked");
        if (!CheckService(ptx.addr, params, state)) return false;
        const CDeterministicMN* other = list.GetByService(ptx.addr);
        if (other && other->proTxHash != ptx.proTxHash) return state.DoS(10, false, REJECT_DUPLICATE, "bad-protx-dup-addr");
        if (!ptx.scriptOperatorPayout.empty()) {
            if (mn->nOperatorReward == 0) return state.DoS(10, false, REJECT_INVALID, "bad-protx-operator-payee");
            if (!CheckPayoutScript(ptx.scriptOperatorPayout)) return state.DoS(10, false, REJECT_INVALID, "bad-protx-operator-payee");
        }
        if (!CheckInputsHash(tx, ptx.inputsHash, state)) return false;
        if (!ptx.sig.Verify(mn->state.pubKeyOperator, GetPayloadSignHash(ptx), BLSDomain::OPERATOR)) {
            return state.DoS(100, false, REJECT_INVALID, "bad-protx-sig");
        }
    }
    CDeterministicMN n = *mn;
    n.state.addr = ptx.addr;
    n.state.scriptOperatorPayout = ptx.scriptOperatorPayout;
    n.state.nLastServiceHeight = nHeight;
    n.state.nDroppedHeight = -1;
    n.state.nMissedPeriods = 0;
    list.mnMap[n.proTxHash] = n;
    return true;
}

bool CheckProUpRegTx(const CTransaction& tx, int nHeight, const CCoinsViewCache* view, const Consensus::Params& params,
                     CDeterministicMNList& list, CValidationState& state)
{
    CProUpRegTx ptx;
    if (!GetTxPayload(tx, ptx)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-payload");
    if (ptx.nVersion != CProUpRegTx::CURRENT_VERSION) return state.DoS(100, false, REJECT_INVALID, "bad-protx-version");
    if (ptx.nMode != 0) return state.DoS(100, false, REJECT_INVALID, "bad-protx-mode");
    const CDeterministicMN* mn = list.Get(ptx.proTxHash);
    if (!mn) return state.DoS(100, false, REJECT_INVALID, "bad-protx-hash");
    bool fNewOperator = ptx.pubKeyOperator != mn->state.pubKeyOperator;
    if (view) {
        if (!ptx.pubKeyOperator.IsValid()) return state.DoS(10, false, REJECT_INVALID, "bad-protx-operator-key-invalid");
        if (ptx.keyIDVoting.IsNull()) return state.DoS(10, false, REJECT_INVALID, "bad-protx-key-null");
        if (!CheckPayoutScript(ptx.scriptPayout)) return state.DoS(10, false, REJECT_INVALID, "bad-protx-payee");
        if (!CheckInputsHash(tx, ptx.inputsHash, state)) return false;
        if (fNewOperator) {
            if (!ptx.sigPoP.VerifyPossession(ptx.pubKeyOperator)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-pop");
            if (list.GetByOperatorKey(ptx.pubKeyOperator)) return state.DoS(10, false, REJECT_DUPLICATE, "bad-protx-dup-operator-key");
        }
        CPubKey pubkey;
        if (!pubkey.RecoverCompact(GetPayloadSignHash(ptx), ptx.vchSig) || pubkey.GetID() != mn->state.keyIDOwner) {
            return state.DoS(100, false, REJECT_INVALID, "bad-protx-sig");
        }
    }
    CDeterministicMN n = *mn;
    if (fNewOperator) {
        // A new operator starts out of the signing sets; its ProUpServTx announces it.
        n.state.pubKeyOperator = ptx.pubKeyOperator;
        n.state.nRevokedHeight = -1;
        n.state.nRevocationReason = 0;
        n.state.nDroppedHeight = nHeight;
        n.state.scriptOperatorPayout = CScript();
    }
    n.state.keyIDVoting = ptx.keyIDVoting;
    n.state.scriptPayout = ptx.scriptPayout;
    list.mnMap[n.proTxHash] = n;
    return true;
}

bool CheckProUpRevTx(const CTransaction& tx, int nHeight, const CCoinsViewCache* view, const Consensus::Params& params,
                     CDeterministicMNList& list, CValidationState& state)
{
    CProUpRevTx ptx;
    if (!GetTxPayload(tx, ptx)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-payload");
    if (ptx.nVersion != CProUpRevTx::CURRENT_VERSION) return state.DoS(100, false, REJECT_INVALID, "bad-protx-version");
    if (ptx.nReason > CProUpRevTx::REASON_LAST) return state.DoS(100, false, REJECT_INVALID, "bad-protx-reason");
    const CDeterministicMN* mn = list.Get(ptx.proTxHash);
    if (!mn) return state.DoS(100, false, REJECT_INVALID, "bad-protx-hash");
    if (view) {
        if (mn->state.nRevokedHeight >= 0) return state.DoS(10, false, REJECT_INVALID, "bad-protx-already-revoked");
        if (!CheckInputsHash(tx, ptx.inputsHash, state)) return false;
        if (!ptx.sig.Verify(mn->state.pubKeyOperator, GetPayloadSignHash(ptx), BLSDomain::OPERATOR)) {
            return state.DoS(100, false, REJECT_INVALID, "bad-protx-sig");
        }
    }
    CDeterministicMN n = *mn;
    n.state.nRevokedHeight = nHeight;
    n.state.nRevocationReason = ptx.nReason;
    list.mnMap[n.proTxHash] = n;
    return true;
}
} // namespace

void SetTxPayloadBytes(CMutableTransaction& tx, const std::vector<unsigned char>& payload)
{
    std::vector<unsigned char> data(SPECIALTX_PAYLOAD_MAGIC, SPECIALTX_PAYLOAD_MAGIC + 4);
    data.insert(data.end(), payload.begin(), payload.end());
    CScript script = CScript() << OP_RETURN << data;
    for (auto& out : tx.vout) {
        if (IsSpecialTxPayloadScript(out.scriptPubKey)) {
            out.scriptPubKey = script;
            out.nValue = 0;
            return;
        }
    }
    tx.vout.emplace_back(0, script);
}

bool CheckSpecialTxPayloadOutput(const CTransaction& tx, CValidationState& state)
{
    int n = 0;
    for (const auto& out : tx.vout) {
        if (!IsSpecialTxPayloadScript(out.scriptPubKey)) continue;
        if (++n > 1) return state.DoS(100, false, REJECT_INVALID, "bad-txns-payload-multiple");
        if (out.nValue != 0) return state.DoS(100, false, REJECT_INVALID, "bad-txns-payload-value");
    }
    if (n == 0) return state.DoS(100, false, REJECT_INVALID, "bad-txns-payload-missing");
    if (tx.vExtraPayload.size() > MAX_SPECIALTX_PAYLOAD) return state.DoS(100, false, REJECT_INVALID, "bad-txns-payload-oversize");
    return true;
}

bool CheckAndApplySpecialTx(const CTransaction& tx, int nHeight, const CCoinsViewCache* view, const Consensus::Params& params,
                            CDeterministicMNList& list, CValidationState& state)
{
    if (tx.GetSpecialType() != TRANSACTION_NORMAL && !CheckSpecialTxPayloadOutput(tx, state)) return false;
    switch (tx.GetSpecialType()) {
    case TRANSACTION_NORMAL:
        return true;
    case TRANSACTION_PROVIDER_REGISTER:
        return CheckProRegTx(tx, nHeight, view, params, list, state);
    case TRANSACTION_PROVIDER_UPDATE_SERVICE:
        return CheckProUpServTx(tx, nHeight, view, params, list, state);
    case TRANSACTION_PROVIDER_UPDATE_REGISTRAR:
        return CheckProUpRegTx(tx, nHeight, view, params, list, state);
    case TRANSACTION_PROVIDER_UPDATE_REVOKE:
        return CheckProUpRevTx(tx, nHeight, view, params, list, state);
    }
    return state.DoS(100, false, REJECT_INVALID, "bad-txns-type");
}

namespace {
struct SpecialKeys {
    uint256 proTxHash;
    COutPoint collateral;
    CKeyID owner;
    CBLSPublicKey operatorKey;
    CService addr;
    bool fHasAddr{false};
};

bool GetSpecialKeys(const CTransaction& tx, SpecialKeys& k)
{
    switch (tx.GetSpecialType()) {
    case TRANSACTION_PROVIDER_REGISTER: {
        CProRegTx p;
        if (!GetTxPayload(tx, p)) return false;
        k.proTxHash = tx.GetHash();
        k.collateral = p.collateralOutpoint.hash.IsNull() ? COutPoint(tx.GetHash(), p.collateralOutpoint.n) : p.collateralOutpoint;
        k.owner = p.keyIDOwner;
        k.operatorKey = p.pubKeyOperator;
        k.addr = p.addr;
        k.fHasAddr = true;
        return true;
    }
    case TRANSACTION_PROVIDER_UPDATE_SERVICE: {
        CProUpServTx p;
        if (!GetTxPayload(tx, p)) return false;
        k.proTxHash = p.proTxHash;
        k.addr = p.addr;
        k.fHasAddr = true;
        return true;
    }
    case TRANSACTION_PROVIDER_UPDATE_REGISTRAR: {
        CProUpRegTx p;
        if (!GetTxPayload(tx, p)) return false;
        k.proTxHash = p.proTxHash;
        k.operatorKey = p.pubKeyOperator;
        return true;
    }
    case TRANSACTION_PROVIDER_UPDATE_REVOKE: {
        CProUpRevTx p;
        if (!GetTxPayload(tx, p)) return false;
        k.proTxHash = p.proTxHash;
        return true;
    }
    }
    return false;
}
} // namespace

bool CheckSpecialTxMempoolConflicts(const CTransaction& tx, const CTxMemPool& pool, CValidationState& state)
{
    SpecialKeys mine;
    if (!GetSpecialKeys(tx, mine)) return state.DoS(100, false, REJECT_INVALID, "bad-protx-payload");
    LOCK(pool.cs);
    for (const auto& e : pool.mapTx) {
        const CTransaction& other = e.GetTx();
        if (other.GetSpecialType() == TRANSACTION_NORMAL || other.GetHash() == tx.GetHash()) continue;
        SpecialKeys k;
        if (!GetSpecialKeys(other, k)) continue;
        bool conflict = k.proTxHash == mine.proTxHash ||
                        (!mine.collateral.IsNull() && k.collateral == mine.collateral) ||
                        (!mine.owner.IsNull() && k.owner == mine.owner) ||
                        (mine.operatorKey.IsValid() && k.operatorKey == mine.operatorKey) ||
                        (mine.fHasAddr && k.fHasAddr && k.addr == mine.addr);
        if (conflict) return state.DoS(0, false, REJECT_DUPLICATE, "protx-dup-mempool");
    }
    return true;
}

void RemoveInvalidSpecialTxs(CTxMemPool& pool, const Consensus::Params& params)
{
    AssertLockHeld(cs_main);
    if (!deterministicMNManager || !deterministicMNManager->IsReady()) return;
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    std::vector<CTransactionRef> remove;
    {
        LOCK(pool.cs);
        CCoinsViewMemPool viewMemPool(pcoinsTip, pool);
        CCoinsViewCache view(&viewMemPool);
        for (const auto& e : pool.mapTx) {
            const CTransaction& tx = e.GetTx();
            if (tx.GetSpecialType() == TRANSACTION_NORMAL) continue;
            CValidationState state;
            if (!CheckAndApplySpecialTx(tx, chainActive.Height() + 1, &view, params, list, state)) {
                remove.push_back(e.GetSharedTx());
            }
        }
    }
    for (const auto& tx : remove) {
        LogPrint(BCLog::MEMPOOL, "%s: removing special transaction %s, no longer valid\n", __func__, tx->GetHash().ToString());
        pool.removeRecursive(*tx, MemPoolRemovalReason::CONFLICT);
    }
}
