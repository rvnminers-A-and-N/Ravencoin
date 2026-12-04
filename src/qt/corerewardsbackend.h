// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREREWARDSBACKEND_H
#define RAVEN_QT_COREREWARDSBACKEND_H

#include "rewardsbackend.h"

#include <QMap>

#include <boost/signals2/connection.hpp>

class AssetWorker;
class ClientModel;
class WalletModel;

QT_BEGIN_NAMESPACE
class QTimer;
QT_END_NAMESPACE

/** The rewards backend of the node and the wallet that run in this process. */
class CoreRewardsBackend : public RewardsBackend
{
    Q_OBJECT

public:
    explicit CoreRewardsBackend(QObject* parent = nullptr);
    ~CoreRewardsBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    bool isSyncing() const override;
    int height() const override;
    QStringList assets() const override;
    int unitsOf(const QString& asset) const override;
    QList<SnapshotEntry> snapshots() const override;
    bool requestSnapshot(const QString& asset, int height, QString& error) override;
    bool cancelSnapshot(const QString& asset, int height, QString& error) override;
    bool purgeSnapshot(const QString& asset, int height, QString& error) override;
    int rewardHeight(int snapshotHeight) const override;
    QList<RewardSource> rewardSources() const override;
    QList<DistributionEntry> distributions() const override;
    bool cancelDistribution(const QString& id, QString& error) override;
    bool startHolders(const QString& asset, int height) override;
    bool startPreview(const RewardRequest& request) override;
    bool startFee(const RewardRequest& request) override;
    bool startDistribution(const RewardRequest& request) override;
    bool isWorking() const override;
    bool isValidAddress(const QString& address) const override;
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;

private Q_SLOTS:
    void coreRewardsChanged();
    void blocksChanged();
    void balanceChanged();
    void report();

private:
    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;

    // Changes are collected, so that a block or a sync doesn't reload the lists again and again
    QTimer* reportTimer;
    bool fRewardsChanged;
    bool fWalletChanged;
    mutable bool fRetry; //!< a lock was taken, what is shown is old

    mutable AssetFeatureStatus cachedStatus;
    mutable int nCachedHeight;
    mutable QStringList cachedAssets;
    mutable QList<RewardSource> cachedSources;
    mutable QList<SnapshotEntry> cachedSnapshots;
    mutable QList<DistributionEntry> cachedDistributions;
    mutable QMap<QString, int> mapTransactions; //!< how many transactions a distribution has

    boost::signals2::scoped_connection rewardsConnection;

    void startReport();
};

#endif // RAVEN_QT_COREREWARDSBACKEND_H
