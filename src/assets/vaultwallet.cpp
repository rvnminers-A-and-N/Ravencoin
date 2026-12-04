// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include <config/raven-config.h>
#endif

#ifdef ENABLE_WALLET

#include <assets/vaultwallet.h>

#include <assets/assets.h>
#include <base58.h>
#include <coins.h>
#include <consensus/validation.h>
#include <net.h>
#include <policy/policy.h>
#include <rpc/protocol.h>
#include <txmempool.h>
#include <util.h>
#include <utilmoneystr.h>
#include <validation.h>
#include <wallet/coincontrol.h>
#include <wallet/fees.h>
#include <wallet/wallet.h>

#include <algorithm>

namespace {
bool Err(int& nCode, std::string& strError, int code, const std::string& msg)
{
    nCode = code;
    strError = msg;
    return false;
}

CScript TransferScript(const CScript& base, const std::string& strName, CAmount nAmount)
{
    CScript script = base;
    CAssetTransfer(strName, nAmount).ConstructTransaction(script);
    return script;
}

//! Is the coin one this wallet can sign for alone (not P2AH)?
bool Signable(CWallet* pwallet, const COutput& out)
{
    const CScript& script = out.tx->tx->vout[out.i].scriptPubKey;
    const CScript base = VaultHolderOf(script);
    return out.fSpendable && !base.empty() && !base.IsPayToAssetAuthHash() && pwallet->IsMine(CTxOut(0, base)) == ISMINE_SPENDABLE;
}
} // namespace

bool GetVaultForNextBlock(const std::string& strName, CVaultState& state)
{
    LOCK(cs_main);
    CVaultState stored;
    if (!vaultRegistry.GetVault(strName, stored))
        return false;
    state = VaultSettledAt(stored, chainActive.Height() + 1);
    return true;
}

bool GetPendingVaultOperation(const std::string& strName, uint256& txid)
{
    LOCK(mempool.cs);
    auto it = mempool.mapVaultToHash.find(strName);
    if (it == mempool.mapVaultToHash.end())
        return false;
    txid = it->second;
    return true;
}

bool VaultNewWalletScript(CWallet* pwallet, CScript& script, std::string& strError)
{
    if (!pwallet->IsLocked())
        pwallet->TopUpKeyPool();
    CPubKey newKey;
    if (!pwallet->GetKeyFromPool(newKey)) {
        strError = "Error: Keypool ran out, please call keypoolrefill first";
        return false;
    }
    pwallet->SetAddressBook(newKey.GetID(), "", "receive");
    script = GetScriptForDestination(newKey.GetID());
    return true;
}

CScript VaultProposalScript(const std::string& strName, uint32_t nSnapshot, uint32_t nEnd, uint16_t nQuorum, uint16_t nThreshold, const uint256& actionHash)
{
    std::vector<unsigned char> d = {0x41, 0x56, 0x01, 0x01, 0x01};
    for (int i = 0; i < 4; i++) d.push_back((nSnapshot >> (8 * i)) & 0xff);
    for (int i = 0; i < 4; i++) d.push_back((nEnd >> (8 * i)) & 0xff);
    d.push_back(nQuorum & 0xff); d.push_back(nQuorum >> 8);
    d.push_back(nThreshold & 0xff); d.push_back(nThreshold >> 8);
    d.insert(d.end(), actionHash.begin(), actionHash.end());
    d.insert(d.end(), strName.begin(), strName.end());
    return CScript() << OP_RETURN << d;
}

CScript VaultBallotScript(const uint256& proposal, const uint256& snapshotBlock, uint16_t nChoice)
{
    std::vector<unsigned char> d = {0x41, 0x56, 0x01, 0x02};
    d.insert(d.end(), proposal.begin(), proposal.end());
    d.insert(d.end(), snapshotBlock.begin(), snapshotBlock.begin() + 8);
    d.push_back(nChoice & 0xff);
    d.push_back(nChoice >> 8);
    return CScript() << OP_RETURN << d;
}

bool CreateVaultTransaction(CWallet* pwallet, const CVaultTxRequest& req, CMutableTransaction& mtx, CAmount& nFee,
                            int& nCode, std::string& strError)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    mtx = CMutableTransaction();
    nFee = 0;

    std::map<std::string, std::vector<COutput>> mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);
    std::vector<CTxOut> vFixed; // outputs other than the coin change
    std::set<COutPoint> setUsed;

    // The owner token goes back to where it is
    if (!req.strOwnerToken.empty()) {
        auto it = mapAssetCoins.find(req.strOwnerToken);
        const COutput* pTok = nullptr;
        if (it != mapAssetCoins.end())
            for (const COutput& out : it->second)
                if (Signable(pwallet, out)) { pTok = &out; break; }
        if (!pTok)
            return Err(nCode, strError, RPC_INVALID_REQUEST, "Wallet doesn't have the owner token " + req.strOwnerToken + " (on an address it can sign for)");
        mtx.vin.emplace_back(COutPoint(pTok->tx->GetHash(), pTok->i));
        setUsed.insert(mtx.vin.back().prevout);
        vFixed.emplace_back(0, TransferScript(VaultHolderOf(pTok->tx->tx->vout[pTok->i].scriptPubKey), req.strOwnerToken, OWNER_ASSET_AMOUNT));
    }

    // Vault units: melted ones come from the wallet with change back to the first holder
    if (req.nMelted > 0) {
        auto it = mapAssetCoins.find(req.strVault);
        if (it == mapAssetCoins.end())
            return Err(nCode, strError, RPC_WALLET_INSUFFICIENT_FUNDS, "Wallet doesn't hold " + req.strVault);
        std::vector<COutput> coins;
        for (const COutput& out : it->second)
            if (Signable(pwallet, out))
                coins.push_back(out);
        std::sort(coins.begin(), coins.end(), [](const COutput& a, const COutput& b) { return a.nDepth > b.nDepth; });
        CAmount nHave = 0;
        CScript changeBase;
        for (const COutput& out : coins) {
            if (nHave >= req.nMelted)
                break;
            const CScript& script = out.tx->tx->vout[out.i].scriptPubKey;
            std::string strName;
            CAmount nAmount = 0;
            if (!GetAssetInfoFromScript(script, strName, nAmount, true) || strName != req.strVault)
                continue;
            mtx.vin.emplace_back(COutPoint(out.tx->GetHash(), out.i));
            setUsed.insert(mtx.vin.back().prevout);
            nHave += nAmount;
            if (changeBase.empty())
                changeBase = VaultHolderOf(script);
        }
        if (nHave < req.nMelted)
            return Err(nCode, strError, RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Wallet holds only %s of %s", FormatMoney(nHave), req.strVault));
        if (nHave > req.nMelted)
            vFixed.emplace_back(0, TransferScript(changeBase, req.strVault, nHave - req.nMelted));
    }

    // A ballot counts for the holders whose inputs it spends, with what they held after the snapshot block (VV-5).
    // Each address of this wallet with a weight signs with one of its coins, which goes back to it (so that it can
    // vote again). An address that held units at the snapshot but has none now still votes,
    // if it has any coin.
    if (req.fBallot) {
        CVaultState st;
        if (!GetVaultForNextBlock(req.strVault, st))
            return Err(nCode, strError, RPC_INVALID_ADDRESS_OR_KEY, "Unknown vault: " + req.strVault);
        std::vector<COutput> vPlain;
        pwallet->AvailableCoins(vPlain, true);
        auto itUnits = mapAssetCoins.find(req.strVault);
        int nWeighted = 0;
        for (auto it = vaultRegistry.mapHolders.lower_bound(CVaultHolderKey(req.strVault, CScript()));
             it != vaultRegistry.mapHolders.end() && it->first.first == req.strVault; ++it) {
            const CScript& holder = it->first.second;
            if (it->second.Weight(st.nEpoch) <= 0 || holder.IsPayToAssetAuthHash() || pwallet->IsMine(CTxOut(0, holder)) != ISMINE_SPENDABLE)
                continue;
            nWeighted++;
            bool fDone = false;
            if (itUnits != mapAssetCoins.end()) {
                for (const COutput& out : itUnits->second) {
                    const CScript& script = out.tx->tx->vout[out.i].scriptPubKey;
                    std::string strName;
                    CAmount nAmount = 0;
                    if (!Signable(pwallet, out) || VaultHolderOf(script) != holder || !GetAssetInfoFromScript(script, strName, nAmount, true))
                        continue;
                    mtx.vin.emplace_back(COutPoint(out.tx->GetHash(), out.i));
                    setUsed.insert(mtx.vin.back().prevout);
                    vFixed.emplace_back(0, TransferScript(holder, req.strVault, nAmount));
                    fDone = true;
                    break;
                }
            }
            for (size_t c = 0; !fDone && c < vPlain.size(); c++) {
                const COutput& out = vPlain[c];
                if (!out.fSpendable || out.tx->tx->vout[out.i].scriptPubKey != holder)
                    continue;
                mtx.vin.emplace_back(COutPoint(out.tx->GetHash(), out.i));
                setUsed.insert(mtx.vin.back().prevout);
                vFixed.emplace_back(out.tx->tx->vout[out.i].nValue, holder); // back to the holder, for a later ballot
                fDone = true;
            }
        }
        if (mtx.vin.empty())
            return Err(nCode, strError, RPC_WALLET_INSUFFICIENT_FUNDS, nWeighted ?
                "The addresses of this wallet that held " + req.strVault + " after the snapshot have no coin to sign with; send a little coin to one of them" :
                "No address of this wallet held " + req.strVault + " after the snapshot block");
    }

    if (req.nCreated > 0)
        vFixed.emplace_back(0, TransferScript(req.createdTo, req.strVault, req.nCreated));
    if (!req.dataScript.empty())
        vFixed.emplace_back(req.nDataValue, req.dataScript);
    const size_t nFirstExtra = vFixed.size();
    for (const CTxOut& out : req.vOutputs)
        vFixed.push_back(out);

    // Coin change
    CScript changeScript;
    if (IsValidDestination(req.changeDest))
        changeScript = GetScriptForDestination(req.changeDest);
    else if (!VaultNewWalletScript(pwallet, changeScript, strError))
        return Err(nCode, strError, RPC_WALLET_KEYPOOL_RAN_OUT, strError);

    std::vector<COutput> vCoins;
    pwallet->AvailableCoins(vCoins, true);
    std::sort(vCoins.begin(), vCoins.end(), [](const COutput& a, const COutput& b) {
        return a.tx->tx->vout[a.i].nValue > b.tx->tx->vout[b.i].nValue;
    });
    const std::vector<CTxIn> vinFixed = mtx.vin;
    CCoinControl coinControl;
    CAmount nFeeNeeded = 0;
    for (int nRound = 0; nRound < 20; nRound++) {
        mtx.vin = vinFixed;
        mtx.vout = vFixed;
        CAmount nOut = 0;
        for (const CTxOut& out : mtx.vout)
            nOut += out.nValue;
        // The fee from the payout, if asked and enough is left
        if (req.nPayoutOutput >= 0) {
            CTxOut& payout = mtx.vout[nFirstExtra + req.nPayoutOutput];
            CTxOut reduced = payout;
            reduced.nValue -= nFeeNeeded;
            if (reduced.nValue > 0 && !IsDust(reduced, ::dustRelayFee)) {
                payout.nValue = reduced.nValue;
                nOut -= nFeeNeeded;
            }
        }
        CAmount nIn = req.nRelease;
        for (const CTxIn& in : mtx.vin) {
            const CWalletTx* wtx = pwallet->GetWalletTx(in.prevout.hash);
            if (wtx)
                nIn += wtx->tx->vout[in.prevout.n].nValue;
        }
        // The fee is left over in any case; taken from the payout, nOut is already lower by it
        const CAmount nNeed = nOut + nFeeNeeded;
        for (const COutput& c : vCoins) {
            if (nIn >= nNeed)
                break;
            const COutPoint op(c.tx->GetHash(), c.i);
            if (setUsed.count(op) || !c.fSpendable)
                continue;
            mtx.vin.emplace_back(op);
            nIn += c.tx->tx->vout[c.i].nValue;
        }
        if (nIn < nNeed)
            return Err(nCode, strError, RPC_WALLET_INSUFFICIENT_FUNDS, strprintf("Insufficient funds: %s needed, %s available", FormatMoney(nNeed), FormatMoney(nIn)));
        CTxOut change(nIn - nNeed, changeScript);
        if (change.nValue > 0 && !IsDust(change, ::dustRelayFee))
            mtx.vout.push_back(change);

        if (!pwallet->SignTransaction(mtx))
            return Err(nCode, strError, RPC_WALLET_ERROR, "Signing the transaction failed");
        const unsigned int nBytes = ::GetSerializeSize(mtx, SER_NETWORK, PROTOCOL_VERSION);
        const CAmount nFeeMin = GetMinimumFee(nBytes, coinControl, ::mempool, ::feeEstimator, nullptr);
        CAmount nPaid = nIn;
        for (const CTxOut& out : mtx.vout)
            nPaid -= out.nValue;
        if (nPaid >= nFeeMin) {
            nFee = nPaid;
            break;
        }
        nFeeNeeded = nFeeMin;
        if (nRound == 19)
            return Err(nCode, strError, RPC_WALLET_ERROR, "Could not settle the fee");
    }

    // The node's own vault checks, against the state of the next block
    return CheckVaultTransaction(CTransaction(mtx), nCode, strError);
}

bool CheckVaultTransaction(const CTransaction& tx, int& nCode, std::string& strError)
{
    AssertLockHeld(cs_main);
    std::vector<Coin> vSpent;
    {
        LOCK(mempool.cs);
        CCoinsViewMemPool viewMempool(pcoinsTip, mempool);
        for (const CTxIn& in : tx.vin) {
            Coin coin;
            if (!viewMempool.GetCoin(in.prevout, coin))
                return Err(nCode, strError, RPC_WALLET_ERROR, "An input is not available");
            vSpent.push_back(coin);
        }
    }
    CVaultView view(&vaultRegistry);
    CVaultTxEffects fx;
    std::string strReject;
    if (!VaultProcessTx(tx, vSpent, chainActive.Tip(), chainActive.Height() + 1, GetAssetsV2Height(chainActive.Tip()), passets, view, fx, strReject))
        return Err(nCode, strError, RPC_VERIFY_REJECTED, strReject);
    uint256 pending;
    if (fx.fPayload && GetPendingVaultOperation(fx.payload.strName, pending))
        return Err(nCode, strError, RPC_VERIFY_REJECTED, strprintf("vault-op-already-in-mempool: %s has an unconfirmed operation, %s. A vault takes one at "
            "a time, as each is checked against its state at the next block: wait until it is mined", fx.payload.strName, pending.GetHex()));
    return true;
}

bool SendVaultTransaction(CWallet* pwallet, const CVaultTxRequest& req, std::string& txid, CAmount& nFee, int& nCode, std::string& strError)
{
    CMutableTransaction mtx;
    if (!CreateVaultTransaction(pwallet, req, mtx, nFee, nCode, strError))
        return false;
    return CommitVaultTransaction(pwallet, std::move(mtx), txid, nCode, strError);
}

bool CommitVaultTransaction(CWallet* pwallet, CMutableTransaction&& mtx, std::string& txid, int& nCode, std::string& strError)
{
    CWalletTx wtx;
    wtx.fTimeReceivedIsTxTime = true;
    wtx.BindWallet(pwallet);
    wtx.SetTx(MakeTransactionRef(std::move(mtx)));
    CReserveKey reservekey(pwallet);
    CValidationState state;
    if (!pwallet->CommitTransaction(wtx, reservekey, g_connman.get(), state))
        return Err(nCode, strError, RPC_VERIFY_REJECTED, state.GetRejectReason().empty() ? "the transaction was rejected" : state.GetRejectReason());
    if (state.IsInvalid())
        return Err(nCode, strError, RPC_VERIFY_REJECTED, state.GetRejectReason());
    txid = wtx.GetHash().GetHex();
    return true;
}

#endif // ENABLE_WALLET
