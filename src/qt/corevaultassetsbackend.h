// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREVAULTASSETSBACKEND_H
#define RAVEN_QT_COREVAULTASSETSBACKEND_H

#include "vaultassetsbackend.h"

#include <univalue.h>

class AssetWorker;
class ClientModel;
class CWallet;
class WalletModel;

QT_BEGIN_NAMESPACE
class QTimer;
QT_END_NAMESPACE

/** The vault assets of this node and one wallet, through the RPC contract (rpc/vaults.cpp) */
class CoreVaultAssetsBackend : public VaultAssetsBackend
{
    Q_OBJECT

public:
    explicit CoreVaultAssetsBackend(QObject* parent = nullptr);
    ~CoreVaultAssetsBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    int height() const override { return nCachedHeight; }
    QList<VaultAssetEntry> entries() const override { return cachedEntries; }
    QStringList issuableNames() const override { return cachedNames; }
    QList<VaultAssetSource> sources() const override { return cachedSources; }
    bool schedule(const QString& name, int periods, QList<VaultAssetPeriod>& rows, QString& error) const override;
    bool checkHash(const QString& hash) const override;
    bool checkAddress(const QString& address) const override;
    QString actionHash(const VaultAssetRequest& request, QString& error) const override;
    bool startSend(const VaultAssetRequest& request) override;
    bool isWorking() const override;
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;
    QString formatUnits(qint64 amount, int units) const override;

    /** The RPC call and its arguments for a request (also used by the tests) */
    static bool RequestToCall(const VaultAssetRequest& request, std::string& method, UniValue& params, QString& error);
    /** A reason of the rules, in words; as it is if there is none for it */
    static QString reasonText(const QString& reason);

private Q_SLOTS:
    void changed();
    void report();

private:
    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;
    AssetWorker* reader;
    QTimer* reportTimer;
    bool fReload;
    mutable AssetFeatureStatus cachedStatus;
    int nCachedHeight;
    QList<VaultAssetEntry> cachedEntries;
    QStringList cachedNames;
    QList<VaultAssetSource> cachedSources;

    CWallet* wallet() const;
    void startReport();
};

#endif // RAVEN_QT_COREVAULTASSETSBACKEND_H
