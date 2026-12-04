// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETDETAILSBACKEND_H
#define RAVEN_QT_ASSETDETAILSBACKEND_H

#include "assetpage.h"
#include "assetupdatebackend.h" // AssetRecord
#include "rewardsbackend.h" // HolderEntry

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

/** What the chain and the wallet know about an asset, without types of the core. */
struct AssetDetails
{
    enum Kind {
        Root,
        Sub,
        Unique,
        Channel,
        Qualifier,
        SubQualifier,
        Restricted,
        Mineable,
        Owner,
        Other
    };

    QString name;
    Kind kind = Other;
    qint64 amount = 0;
    int units = 0;
    bool fReissuable = false;
    QString hash;           //!< IPFS hash or transaction ID, empty if there is none
    int height = 0;         //!< where it was issued or last reissued, 0 if that isn't known
    QString ownerToken;     //!< the token that controls it, empty if there is none
    bool fOwner = false;    //!< this wallet holds that token

    // Restricted assets
    QString verifier;
    bool fFrozen = false;   //!< for everyone

    // With the next asset rules
    bool fRecord = false;   //!< they are active, and this kind of asset has a record
    AssetRecord record;
    QStringList vaults;     //!< with something in them, opened by this token, as far as this wallet knows
    QString mineable;       //!< the schedule, for a mineable asset or its owner token; empty if there is none

    // In this wallet
    qint64 balance = 0;     //!< can be sent
    qint64 locked = 0;      //!< is locked by the user, or frozen
};

/** An unspent output of an asset in the wallet. */
struct AssetCoin
{
    QString txid;
    quint32 n = 0;
    QString address;
    qint64 amount = 0;
    int confirmations = 0;
    bool fLocked = false;   //!< by the user
    bool fFrozen = false;   //!< a restricted asset on a frozen address

    QString id() const { return txid + ":" + QString::number(n); }
};

/** A transaction of the wallet with an asset. */
struct AssetHistoryEntry
{
    QString txid;
    int n = 0;
    qint64 time = 0;
    QString type;
    QString address;
    qint64 amount = 0;
    bool fConfirmed = false;
};

/** What the asset details need from the core and the wallet, see RewardsBackend. */
class AssetDetailsBackend : public QObject
{
    Q_OBJECT

public:
    explicit AssetDetailsBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    /** Whether the node knows who holds an asset */
    virtual bool isIndexed() const = 0;
    /** Names of the assets in this wallet */
    virtual QStringList assets() const = 0;
    virtual bool details(const QString& name, AssetDetails& details, QString& error) const = 0;
    virtual QList<AssetHistoryEntry> history(const QString& name) const = 0;
    virtual QList<AssetCoin> coins(const QString& name) const = 0;
    virtual void setLocked(const AssetCoin& coin, bool fLocked) = 0;

    /** Work in the background, one at a time. Returns false if there is work already. The signals tell the result. */
    virtual bool startHolders(const QString& name) = 0;
    virtual bool startTagged(const QString& name) = 0; //!< the addresses with a qualifier; their amounts are 0
    virtual bool isWorking() const = 0;

    /** Address of the IPFS viewer of the user, with %s for the hash */
    virtual QString gatewayUrl() const = 0;

Q_SIGNALS:
    void statusChanged();
    void walletChanged();
    void chainChanged();
    /** count: how many there are, the list may be cut. error is empty on success. */
    void holdersReady(const QString& name, const QList<HolderEntry>& holders, int count, qint64 total, const QString& error);
    void taggedReady(const QString& name, const QList<HolderEntry>& holders, int count, const QString& error);
};

#endif // RAVEN_QT_ASSETDETAILSBACKEND_H
