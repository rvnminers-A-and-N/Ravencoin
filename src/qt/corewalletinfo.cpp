// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corewalletinfo.h"

#include "corejson.h"
#include "walletmodel.h"

#include "chainparams.h"
#include "util.h"
#include "wallet/wallet.h"

using namespace CoreJson;

CoreWalletInfoBackend::CoreWalletInfoBackend(CWallet* _wallet, const CoreCaller& caller) : wallet(_wallet), call(caller)
{
}

void CoreWalletInfoBackend::fromWalletInfo(const UniValue& result, WalletInfoData& data)
{
    data.name = str(result, "walletname");
    data.version = integer(result, "walletversion");
    data.transactions = integer(result, "txcount");
    data.keypool = integer(result, "keypoolsize");
    data.keypoolInternal = find_value(result, "keypoolsize_hd_internal").isNum() ? integer(result, "keypoolsize_hd_internal") : -1;
    data.keypoolOldest = integer64(result, "keypoololdest");
    const UniValue& unlocked = find_value(result, "unlocked_until");
    data.fEncrypted = unlocked.isNum();
    data.unlockedUntil = unlocked.isNum() ? unlocked.get_int64() : 0;
    data.seedId = str(result, "hdseedid");
    if (data.seedId.isEmpty())
        data.seedId = str(result, "hdmasterkeyid");
    data.kind = data.seedId.isEmpty() ? WalletInfoData::NotHD : WalletInfoData::HD;
}

bool CoreWalletInfoBackend::info(WalletInfoData& data, QString& error)
{
    UniValue result;
    if (!call("getwalletinfo", UniValue(UniValue::VARR), result, error))
        return false;
    fromWalletInfo(result, data);
    data.coinType = GetParams().ExtCoinType();
    if (wallet) {
        LOCK(wallet->cs_wallet);
        if (data.kind == WalletInfoData::HD && wallet->IsBip44Enabled())
            data.kind = WalletInfoData::HD44;
        data.fWatchOnly = wallet->HaveWatchOnly();
        data.file = QString::fromStdString((GetDataDir() / wallet->GetName()).string());
    }
    return true;
}

WalletInfoDialog* OpenWalletInfoDialog(const PlatformStyle* platformStyle, WalletModel* walletModel, QWidget* parent)
{
    WalletInfoDialog* dialog = new WalletInfoDialog(platformStyle, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    CoreWalletInfoBackend* backend = new CoreWalletInfoBackend(wallet, CoreCallerFor(wallet));
    QObject::connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    dialog->setBackend(backend);
    if (walletModel)
        QObject::connect(walletModel, SIGNAL(encryptionStatusChanged()), dialog, SLOT(refresh()));
    dialog->show();
    return dialog;
}
