// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREWALLETINFO_H
#define RAVEN_QT_COREWALLETINFO_H

#include "corepsbtbackend.h"
#include "walletinfodialog.h"

class CWallet;
class PlatformStyle;
class WalletModel;

/** Wallet information from getwalletinfo and the wallet itself */
class CoreWalletInfoBackend : public WalletInfoBackend
{
public:
    CoreWalletInfoBackend(CWallet* wallet, const CoreCaller& caller);
    bool info(WalletInfoData& data, QString& error) override;
    /** What getwalletinfo says, read into the data */
    static void fromWalletInfo(const UniValue& result, WalletInfoData& data);

private:
    CWallet* wallet;
    CoreCaller call;
};

WalletInfoDialog* OpenWalletInfoDialog(const PlatformStyle* platformStyle, WalletModel* walletModel, QWidget* parent);

#endif // RAVEN_QT_COREWALLETINFO_H
