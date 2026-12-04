// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corequantumbackend.h"

#include "walletmodel.h"

#include "base58.h"
#include "net.h"
#include "utilmoneystr.h"
#include "validation.h"
#include "wallet/pqmigrate.h"
#include "wallet/wallet.h"

bool CoreQuantumBackend::exposedAddresses(QList<ExposedAddress>& out)
{
    out.clear();
    CWallet* pwallet = model ? model->getWallet() : nullptr;
    if (!pwallet)
        return true;
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return false;
    TRY_LOCK(pwallet->cs_wallet, lockWallet);
    if (!lockWallet)
        return false;
    for (const auto& item : pwallet->GetExposedHoldings(false)) {
        ExposedAddress a;
        a.address = QString::fromStdString(EncodeDestination(item.first));
        auto it = pwallet->mapAddressBook.find(item.first);
        if (it != pwallet->mapAddressBook.end())
            a.label = QString::fromStdString(it->second.name);
        a.amount = item.second.nAmount;
        a.utxos = item.second.nUtxos;
        for (const auto& asset : item.second.mapAssets)
            a.assets << QString::fromStdString(asset.first + " " + FormatMoney(asset.second));
        a.onChain = item.second.fOnChain;
        a.signedMessage = item.second.fSignedMessage;
        a.sisterChain = item.second.fSisterChain;
        a.received = item.second.nReceived;
        out << a;
    }
    return true;
}

int CoreQuantumBackend::addressUse(const QString& address, bool& exposed)
{
    exposed = false;
    CWallet* pwallet = model ? model->getWallet() : nullptr;
    CTxDestination dest = DecodeDestination(address.toStdString());
    if (!pwallet || !IsValidDestination(dest))
        return 0;
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return -1;
    TRY_LOCK(pwallet->cs_wallet, lockWallet);
    if (!lockWallet)
        return -1;
    exposed = pwallet->GetExposedDestinations().count(dest) > 0;
    const std::map<CTxDestination, int> counts = pwallet->GetReceiveCounts();
    auto it = counts.find(dest);
    return it == counts.end() ? 0 : it->second;
}

QuantumBackend::MovePlan CoreQuantumBackend::run(bool fDryRun)
{
    MovePlan plan;
    CWallet* pwallet = model ? model->getWallet() : nullptr;
    if (!pwallet) {
        plan.error = QObject::tr("No wallet");
        return plan;
    }
    LOCK2(cs_main, pwallet->cs_wallet);
    CScript scriptTo = GetScriptForDestination(CKeyID());
    CPubKey newKey;
    if (!fDryRun) {
        if (!pwallet->IsLocked())
            pwallet->TopUpKeyPool();
        if (!pwallet->GetKeyFromPool(newKey)) {
            plan.error = QObject::tr("The key pool ran out; unlock the wallet and try again");
            return plan;
        }
        pwallet->SetAddressBook(newKey.GetID(), "", "receive");
        scriptTo = GetScriptForDestination(newKey.GetID());
    }
    CExposedMove result;
    plan.ok = pwallet->MoveExposedCoins(scriptTo, fDryRun, result, g_connman.get());
    plan.error = QString::fromStdString(result.strError);
    plan.amount = result.nAmount;
    plan.utxos = result.nUtxos;
    plan.assetUtxos = result.nAssetUtxos;
    plan.fee = result.nFee;
    plan.bytes = result.nBytes;
    plan.vbytes = result.nVirtualBytes;
    if (plan.ok && !fDryRun) {
        plan.to = QString::fromStdString(result.strTo);
        plan.txid = QString::fromStdString(result.txid.GetHex());
    }
    return plan;
}

QuantumBackend::MovePlan CoreQuantumBackend::planMove()
{
    return run(true);
}

QuantumBackend::MovePlan CoreQuantumBackend::move()
{
    WalletModel::UnlockContext ctx(model->requestUnlock());
    if (!ctx.isValid()) {
        MovePlan plan;
        plan.error = QObject::tr("The wallet was not unlocked; nothing was sent");
        return plan;
    }
    return run(false);
}

QuantumBackend::PQState CoreQuantumBackend::pqState()
{
    PQState st;
    st.defined = IsPQDeploymentDefined();
    if (!st.defined)
        return st;
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return st; // busy: stays hidden until the next refresh
    st.active = IsPQActiveForWallet();
    const PQSizes sizes = GetPQSizes();
    st.outputBytes = sizes.nOutputBytes;
    st.spendWitness = sizes.nSpendWitness;
    st.spendVBytes = sizes.nSpendVBytes;
    st.spendWitnessBackup = sizes.nSpendWitnessSlh;
    CWallet* pwallet = model ? model->getWallet() : nullptr;
    if (pwallet) {
        TRY_LOCK(pwallet->cs_wallet, lockWallet);
        if (lockWallet)
            st.handedOut = pwallet->PQKeysUsed();
    }
    return st;
}

QString CoreQuantumBackend::newPQAddress(bool wrapped, QString& error)
{
    CWallet* pwallet = model ? model->getWallet() : nullptr;
    if (!pwallet) {
        error = QObject::tr("No wallet");
        return QString();
    }
    // Keys derive from the HD seed: an encrypted wallet must be unlocked
    WalletModel::UnlockContext ctx(model->requestUnlock());
    if (!ctx.isValid()) {
        error = QObject::tr("The wallet was not unlocked");
        return QString();
    }
    LOCK2(cs_main, pwallet->cs_wallet);
    CTxDestination dest;
    std::string err;
    if (!NewPQDestination(pwallet, wrapped, "", dest, err)) {
        error = QString::fromStdString(err);
        return QString();
    }
    return QString::fromStdString(EncodeDestination(dest));
}

bool CoreQuantumBackend::isPQAddress(const QString& address)
{
    CTxDestination dest = DecodeDestination(address.toStdString());
    return boost::get<WitnessV2PQDestination>(&dest) != nullptr;
}

QuantumBackend::Migration CoreQuantumBackend::runMigration(bool fDryRun)
{
    Migration m;
    CWallet* pwallet = model ? model->getWallet() : nullptr;
    if (!pwallet) {
        m.error = QObject::tr("No wallet");
        return m;
    }
    LOCK2(cs_main, pwallet->cs_wallet);
    CPQMigration result;
    std::string error;
    m.ok = MigrateExposedToPQ(pwallet, fDryRun, result, g_connman.get(), error);
    m.error = QString::fromStdString(error);
    for (const CPQMigration::Asset& a : result.vAssets) {
        m.assets << QString::fromStdString(a.strName + " " + FormatMoney(a.nAmount));
        if (!fDryRun)
            m.assetResults << (a.strTxid.empty() ? QObject::tr("not sent: %1").arg(QString::fromStdString(a.strError))
                                                 : QString::fromStdString(a.strTxid));
    }
    m.coin.ok = result.coin.nUtxos > 0 && (fDryRun || !result.coin.txid.IsNull());
    m.coin.error = QString::fromStdString(result.coin.strError);
    m.coin.amount = result.coin.nAmount;
    m.coin.utxos = result.coin.nUtxos;
    m.coin.assetUtxos = result.coin.nAssetUtxos;
    m.coin.fee = result.coin.nFee;
    m.coin.bytes = result.coin.nBytes;
    m.coin.vbytes = result.coin.nVirtualBytes;
    if (!result.coin.txid.IsNull()) {
        m.coin.to = QString::fromStdString(result.coin.strTo);
        m.coin.txid = QString::fromStdString(result.coin.txid.GetHex());
    }
    return m;
}

QuantumBackend::Migration CoreQuantumBackend::planMigration()
{
    return runMigration(true);
}

QuantumBackend::Migration CoreQuantumBackend::migrate()
{
    WalletModel::UnlockContext ctx(model->requestUnlock());
    if (!ctx.isValid()) {
        Migration m;
        m.error = QObject::tr("The wallet was not unlocked; nothing was sent");
        return m;
    }
    return runMigration(false);
}
