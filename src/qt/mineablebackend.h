// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_MINEABLEBACKEND_H
#define RAVEN_QT_MINEABLEBACKEND_H

#include "assetpage.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** What an issuer registers. */
struct MineableTerms
{
    QString name;           //!< with the leading "&"
    qint64 total = 0;
    qint64 perPayout = 0;
    int interval = 10;      //!< blocks from one payout to the next
    int units = 0;
    qint64 fundAmount = 0;  //!< part of a payout for the holder of the owner token
    QString hash;

    bool operator==(const MineableTerms& other) const
    {
        return name == other.name && total == other.total && perPayout == other.perPayout && interval == other.interval && units == other.units &&
               fundAmount == other.fundAmount && hash == other.hash;
    }
};

/** What the terms come to. */
struct MineableTestRun
{
    qint64 cost = 0;        //!< coins that the registration burns
    qint64 payouts = 0;
    qint64 blocks = 0;      //!< the shortest time that it can take
    qint64 seconds = 0;     //!< the same, with the block time of this chain
    qint64 toMiners = 0;
    qint64 toFund = 0;
};

/** A registered schedule and how far it is. */
struct MineableEntry
{
    MineableTerms terms;
    QString fundToken;
    QString fundAddress;    //!< where the fund share of the next claim goes
    bool fTokenHere = false;//!< this wallet holds the fund token
    int startHeight = 0;
    qint64 lastHeight = 0;
    qint64 nextHeight = -1; //!< the next payout matures here, -1 if none does
    qint64 payouts = 0;
    qint64 matured = 0;
    qint64 claimed = 0;
    qint64 backlog = 0;     //!< payouts that the next block could claim, and those left for later ones
    qint64 claimable = 0;   //!< payouts that the next block can claim
    bool fComplete = false;

    qint64 minted() const { return claimed * terms.perPayout; }
    qint64 remaining() const { return terms.total - minted(); }
};

/** A claim that paid this wallet. */
struct MineableClaim
{
    QString name;
    QString txid;
    qint64 time = 0;
    int height = 0;
    qint64 payouts = 0;
    qint64 mined = 0;       //!< to this wallet, as the miner
    qint64 funded = 0;      //!< to this wallet, as the holder of the owner token
    int units = 0;
    int blocksToMaturity = 0;
};

/** What the page of the mineable assets needs from the core and the wallet, see RewardsBackend. */
class MineableBackend : public QObject
{
    Q_OBJECT

public:
    explicit MineableBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    virtual int height() const = 0;
    /** The most payouts that one claim can be for */
    virtual int claimLimit() const = 0;
    /** The most assets that one block can claim */
    virtual int assetLimit() const = 0;
    virtual int minInterval() const = 0;
    virtual int maxInterval() const = 0;

    /** As read last; mineableChanged tells when there is something new */
    virtual QList<MineableEntry> entries() const = 0;
    virtual QList<MineableClaim> claims() const = 0;
    /** Names that can be registered with the owner tokens of this wallet, with the leading "&" */
    virtual QStringList names() const = 0;

    virtual bool checkHash(const QString& hash) const = 0;
    /** The owner tokens that a registration moves, and where the fund share goes; empty if they are not in this wallet */
    virtual QStringList requiredTokens(const QString& name) const = 0;
    virtual bool testRun(const MineableTerms& terms, MineableTestRun& result, QString& error) const = 0;

    /** Work in the background, one at a time. Returns false if there is work already. The signals tell the result. */
    virtual bool startPrepare(const MineableTerms& terms) = 0;  //!< needs an unlocked wallet
    virtual bool startRegister() = 0;                           //!< what was prepared last
    virtual bool isWorking() const = 0;

    virtual bool isWalletLocked() const = 0;
    /** Ask for the passphrase if it is needed. The wallet stays unlocked as long as the result lives; null if it was cancelled. */
    virtual std::shared_ptr<void> unlockWallet() = 0;
    virtual QString formatCoins(qint64 amount) const = 0;

Q_SIGNALS:
    void statusChanged();
    void mineableChanged();
    /** error is empty on success */
    void prepared(const MineableTerms& terms, qint64 fee, const QString& error);
    void registered(const MineableTerms& terms, const QString& txid, const QString& error);
};

#endif // RAVEN_QT_MINEABLEBACKEND_H
