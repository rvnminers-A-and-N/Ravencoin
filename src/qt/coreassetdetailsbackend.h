// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREASSETDETAILSBACKEND_H
#define RAVEN_QT_COREASSETDETAILSBACKEND_H

#include "assetdetailsbackend.h"

class AssetWorker;
class ClientModel;
class WalletModel;

QT_BEGIN_NAMESPACE
class QTimer;
QT_END_NAMESPACE

/** The asset details of the node and the wallet that run in this process. */
class CoreAssetDetailsBackend : public AssetDetailsBackend
{
    Q_OBJECT

public:
    explicit CoreAssetDetailsBackend(QObject* parent = nullptr);
    ~CoreAssetDetailsBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    bool isIndexed() const override;
    QStringList assets() const override;
    bool details(const QString& name, AssetDetails& details, QString& error) const override;
    QList<AssetHistoryEntry> history(const QString& name) const override;
    QList<AssetCoin> coins(const QString& name) const override;
    void setLocked(const AssetCoin& coin, bool fLocked) override;
    bool startHolders(const QString& name) override;
    bool startTagged(const QString& name) override;
    bool isWorking() const override;
    QString gatewayUrl() const override;

private Q_SLOTS:
    void blocksChanged();
    void balanceChanged();
    void report();

private:
    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;
    QTimer* reportTimer;
    bool fChainChanged;
    bool fWalletChanged;
    mutable AssetFeatureStatus cachedStatus;

    void startReport();
};

#endif // RAVEN_QT_COREASSETDETAILSBACKEND_H
