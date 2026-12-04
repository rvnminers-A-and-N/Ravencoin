// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_REWARDSBACKEND_H
#define RAVEN_QT_REWARDSBACKEND_H

#include "assetpage.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** A snapshot that was requested, without types of the core. */
struct SnapshotEntry
{
    enum State {
        Waiting,    //!< the block is still to come
        Taken,
        Missed      //!< the block has come, and there is no snapshot
    };

    QString asset;
    int height = 0;
    State state = Waiting;

    QString id() const { return QString::number(height) + ":" + asset; }
};

struct HolderEntry
{
    QString address;
    qint64 amount = 0;
};

/** Something that rewards can be paid with: the coin, or an asset of this wallet. */
struct RewardSource
{
    QString name;
    bool fCoin = false;
    int units = 8;
    qint64 available = 0;
};

/** A distribution to be made. */
struct RewardRequest
{
    QString asset;
    int height = 0;
    QString reward;
    qint64 amount = 0;
    QStringList exceptions;
    QString changeAddress;

    bool operator==(const RewardRequest& other) const
    {
        return asset == other.asset && height == other.height && reward == other.reward && amount == other.amount &&
               exceptions == other.exceptions && changeAddress == other.changeAddress;
    }
};

/** What a distribution would pay, to the last unit. */
struct RewardPreview
{
    struct Payment
    {
        QString address;
        qint64 holds = 0;
        qint64 amount = 0;
    };

    QList<Payment> payments;
    int holders = 0;
    int excluded = 0;
    QStringList unknown;    //!< exceptions that hold nothing
    qint64 total = 0;
    qint64 remainder = 0;   //!< what stays in the wallet because shares are rounded down
    int transactions = 0;
};

/** A distribution that was started. */
struct DistributionEntry
{
    enum State {
        UnderWay,
        Complete,
        NoFunds,        //!< not enough coins
        NoFee,
        NoRewards,      //!< not enough of the asset that is paid
        Conflict,       //!< a transaction conflicts with another one
        NoNetwork,
        NotCreated,
        NotSent,
        Failed
    };

    QString id;
    RewardRequest request;
    int units = 8;          //!< of what is paid
    QString wallet;
    State state = UnderWay;
    bool fActive = true;    //!< goes on with the next block
    int transactions = 0;   //!< how many there will be, 0 if that isn't known
    QStringList txids;      //!< what was sent
    int confirmed = 0;
};

/**
 * What the rewards page needs from the core and the wallet. The page only knows this interface, so it can be tested
 * without a node, and is the same on every chain.
 */
class RewardsBackend : public QObject
{
    Q_OBJECT

public:
    explicit RewardsBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    virtual bool isSyncing() const = 0;
    virtual int height() const = 0;

    /** Names of assets that a snapshot could be wanted of: those of this wallet */
    virtual QStringList assets() const = 0;
    /** Decimals of an asset, 8 if it isn't known */
    virtual int unitsOf(const QString& asset) const = 0;
    virtual QList<SnapshotEntry> snapshots() const = 0;
    virtual bool requestSnapshot(const QString& asset, int height, QString& error) = 0;
    virtual bool cancelSnapshot(const QString& asset, int height, QString& error) = 0;
    /** Deletes the holders of a snapshot that was taken, to free disk space (purgesnapshot) */
    virtual bool purgeSnapshot(const QString& asset, int height, QString& error) = 0;
    /** The block from which on the rewards of a snapshot can be distributed */
    virtual int rewardHeight(int snapshotHeight) const = 0;

    virtual QList<RewardSource> rewardSources() const = 0;
    virtual QList<DistributionEntry> distributions() const = 0;
    virtual bool cancelDistribution(const QString& id, QString& error) = 0;

    /** Work in the background, one at a time. Returns false if there is work already. The signals tell the result. */
    virtual bool startHolders(const QString& asset, int height) = 0;
    virtual bool startPreview(const RewardRequest& request) = 0;
    virtual bool startFee(const RewardRequest& request) = 0;            //!< needs an unlocked wallet
    virtual bool startDistribution(const RewardRequest& request) = 0;   //!< needs an unlocked wallet
    virtual bool isWorking() const = 0;

    virtual bool isValidAddress(const QString& address) const = 0;
    virtual bool isWalletLocked() const = 0;
    /** Ask for the passphrase if it is needed. The wallet stays unlocked as long as the result lives; null if it was cancelled. */
    virtual std::shared_ptr<void> unlockWallet() = 0;
    /** An amount of the coin, with its unit */
    virtual QString formatCoins(qint64 amount) const = 0;

Q_SIGNALS:
    void statusChanged();
    void rewardsChanged();      //!< snapshots or distributions
    void walletChanged();       //!< assets, balances
    /** error is empty on success */
    void holdersReady(const QString& asset, int height, const QList<HolderEntry>& holders, const QString& error);
    void previewReady(const RewardRequest& request, const RewardPreview& preview, const QString& error);
    void feeReady(const RewardRequest& request, qint64 fee, const QString& error);
    void distributionStarted(const RewardRequest& request, const QString& error);
};

#endif // RAVEN_QT_REWARDSBACKEND_H
