// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "wallet/pqmigrate.h"

#include "assets/assets.h"
#include "base58.h"
#include "chainparams.h"
#include "crypto/mldsa.h"
#include "crypto/slhdsa.h"
#include "net.h"
#include "script/pq.h"
#include "serialize.h"
#include "validation.h"
#include "wallet/coincontrol.h"

bool IsPQActiveForWallet()
{
    LOCK(cs_main);
    return IsPQV2Active(chainActive.Tip(), GetParams().GetConsensus());
}

bool IsPQDeploymentDefined()
{
    // Scheduled: a release has set its start (doc/deployments.md)
    const int64_t nStart = GetParams().GetConsensus().vDeployments[Consensus::DEPLOYMENT_PQ_V2].nStartTime;
    return nStart != Consensus::BIP9Deployment::NEVER_ACTIVE && nStart != Consensus::DEPLOYMENT_START_TBD;
}

bool NewPQDestination(CWallet* pwallet, bool fWrapped, const std::string& strLabel, CTxDestination& destOut, std::string& error)
{
    AssertLockHeld(pwallet->cs_wallet);
    if (!IsPQActiveForWallet()) {
        error = "Post-quantum outputs (pq_v2) are not active on this chain yet; until then an output to one could be spent by anyone";
        return false;
    }
    uint256 program;
    if (!pwallet->GetNewPQProgram(program, error))
        return false;
    if (fWrapped)
        destOut = CScriptID(CWallet::PQRedeemScript(program));
    else
        destOut = WitnessV2PQDestination(program);
    pwallet->SetAddressBook(destOut, strLabel, "receive");
    return true;
}

PQSizes GetPQSizes()
{
    PQSizes s;
    // 8-byte value, 1-byte script length, OP_2 and a 32-byte push
    s.nOutputBytes = 8 + 1 + 2 + pq::PROGRAM_SIZE;
    // stack count, then signature, public key and control (scheme byte + 32-byte sibling), each with its length
    s.nSpendWitness = 1 + GetSizeOfCompactSize(mldsa::SIGNATURE_BYTES) + mldsa::SIGNATURE_BYTES +
                      GetSizeOfCompactSize(mldsa::PUBLICKEY_BYTES) + mldsa::PUBLICKEY_BYTES + 1 + pq::CONTROL_SIZE_BRANCH;
    s.nSpendWitnessSlh = 1 + GetSizeOfCompactSize(slhdsa::SIGNATURE_BYTES) + slhdsa::SIGNATURE_BYTES +
                         1 + slhdsa::PUBLICKEY_BYTES + 1 + pq::CONTROL_SIZE_BRANCH;
    // outpoint, empty scriptSig, sequence; the witness counts a quarter
    s.nSpendVBytes = 32 + 4 + 1 + 4 + (s.nSpendWitness + 3) / 4;
    return s;
}

bool MigrateExposedToPQ(CWallet* pwallet, bool fDryRun, CPQMigration& result, CConnman* connman, std::string& error)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    result = CPQMigration();
    if (!IsPQActiveForWallet()) {
        error = "Post-quantum outputs (pq_v2) are not active on this chain yet; until then an output to one could be spent by anyone";
        return false;
    }
    if (!fDryRun && pwallet->IsLocked()) {
        error = "Unlock the wallet first";
        return false;
    }

    const std::set<CTxDestination> setExposed = pwallet->GetExposedDestinations();
    std::vector<COutput> vCoins;
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableCoinsAll(vCoins, mapAssetCoins, true, true, true, nullptr, 1, MAX_MONEY, MAX_MONEY, 0, 0, 9999999);

    // Assets on exposed addresses, ownership tokens first
    for (int pass = 0; pass < 2; pass++) {
        for (const auto& item : mapAssetCoins) {
            if (IsAssetNameAnOwner(item.first) != (pass == 0))
                continue;
            CPQMigration::Asset asset;
            asset.strName = item.first;
            CCoinControl ctrl;
            for (const COutput& out : item.second) {
                CTxDestination dest;
                CAssetOutputEntry data;
                if (out.fSpendable && ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest) && setExposed.count(dest) &&
                    GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data)) {
                    asset.nAmount += data.nAmount;
                    ctrl.SelectAsset(COutPoint(out.tx->GetHash(), out.i));
                }
            }
            if (asset.nAmount == 0)
                continue;
            ctrl.strAssetSelected = item.first;
            if (!fDryRun) {
                CTxDestination to;
                if (!NewPQDestination(pwallet, true, "", to, asset.strError)) {
                    result.vAssets.push_back(asset);
                    continue;
                }
                asset.strTo = EncodeDestination(to);
                std::vector<std::pair<CAssetTransfer, std::string> > vTransfers;
                vTransfers.emplace_back(CAssetTransfer(item.first, asset.nAmount), asset.strTo);
                CReserveKey reservekey(pwallet);
                CWalletTx transaction;
                CAmount nRequiredFee;
                std::pair<int, std::string> err;
                if (CreateTransferAssetTransaction(pwallet, ctrl, vTransfers, "", err, transaction, reservekey, nRequiredFee) &&
                    SendAssetTransaction(pwallet, transaction, reservekey, err, asset.strTxid)) {
                } else {
                    asset.strError = err.second;
                }
            }
            result.vAssets.push_back(asset);
        }
    }

    // All coin on exposed addresses to one new native PQ address. Coins the asset moves above spent for fees
    // are gone by now and drop out.
    CScript scriptTo;
    if (fDryRun) {
        // Same size as the real output
        scriptTo = GetScriptForDestination(WitnessV2PQDestination(uint256()));
    } else {
        CTxDestination to;
        if (!NewPQDestination(pwallet, false, "", to, error))
            return false;
        scriptTo = GetScriptForDestination(to);
    }
    if (!pwallet->MoveExposedCoins(scriptTo, fDryRun, result.coin, connman) && result.coin.nUtxos > 0) {
        error = result.coin.strError;
        return false;
    }
    return true;
}
