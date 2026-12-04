// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETUPDATEBACKEND_H
#define RAVEN_QT_ASSETUPDATEBACKEND_H

#include "assetpage.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** What the chain says about an asset and what can still be changed. */
struct AssetRecord
{
    QString name;
    bool fKnown = false;
    bool fIssuedV2 = false;         //!< issued in the new form; otherwise what was promised when it was issued stays
    bool fRecordV2 = false;         //!< was changed in the new form at least once
    bool fReissuable = false;
    bool fMetadataMutable = false;  //!< in effect
    bool fRemintable = false;       //!< in effect
    bool fUnique = false;
    bool fBurnable = false;         //!< burning is counted for this kind of asset
    QString hash;
    QString permanentHash;
    qint64 total = 0;
    int units = 0;
    qint64 burnedTotal = 0;
    qint64 currentlyBurned = 0;     //!< the limit for reminting
    QString ownerToken;
    bool fOwner = false;            //!< a key of this wallet holds the owner token
    QString ownerVault;             //!< the owner token is in this vault
    qint64 balance = 0;             //!< of this wallet
    // Tolls: what every transfer pays, per unit, to the toll address
    bool fTollData = false;         //!< issued with a toll (the amount may have gone down to 0 since)
    qint64 tollAmount = 0;          //!< coins per unit; 0: no toll, for good
    QString tollAddress;
    bool fTollAmountMutable = false; //!< can still be lowered
    bool fTollAddressMutable = false;

    bool hasToll() const { return fTollData && tollAmount > 0; }

    qint64 remintedTotal() const { return burnedTotal - currentlyBurned; }
    qint64 circulating() const { return total - currentlyBurned; }
    /** Was sold as fixed: neither the units nor the metadata can change */
    bool isOldFixed() const { return !fIssuedV2 && !fReissuable; }
};

/** A change to an asset that can't be taken back. */
struct AssetChange
{
    enum Operation {
        Metadata,
        Burn,
        Remint,
        Toll
    };

    Operation operation = Metadata;
    QString name;
    QString hash;               //!< empty: unchanged
    QString permanentHash;      //!< empty: unchanged
    bool fFixMetadata = false;  //!< give up changing the metadata
    bool fFixRemint = false;    //!< give up reminting
    qint64 amount = 0;
    QString to;                 //!< where reminted units go
    qint64 tollAmount = -1;     //!< Toll: the new amount per unit, -1 unchanged
    QString tollAddress;        //!< Toll: empty: unchanged
    bool fFixTollAmount = false;
    bool fFixTollAddress = false;

    bool operator==(const AssetChange& other) const
    {
        return operation == other.operation && name == other.name && hash == other.hash && permanentHash == other.permanentHash &&
               fFixMetadata == other.fFixMetadata && fFixRemint == other.fFixRemint && amount == other.amount && to == other.to &&
               tollAmount == other.tollAmount && tollAddress == other.tollAddress && fFixTollAmount == other.fFixTollAmount &&
               fFixTollAddress == other.fFixTollAddress;
    }
};

/** What the page for metadata, burning and reminting needs from the core and the wallet, see RewardsBackend. */
class AssetUpdateBackend : public QObject
{
    Q_OBJECT

public:
    explicit AssetUpdateBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    /** Are tolls active (for the next block)? */
    virtual bool tollsActive() const { return false; }
    /** Assets that this wallet controls or holds */
    virtual QStringList assets() const = 0;
    virtual bool record(const QString& name, AssetRecord& record, QString& error) const = 0;
    /** The record after the change, or why it isn't allowed */
    virtual bool check(const AssetChange& change, AssetRecord& after, QString& error) const = 0;
    virtual bool checkHash(const QString& hash) const = 0;
    virtual bool isValidAddress(const QString& address) const = 0;
    /** Coins that the operation burns */
    virtual qint64 cost(AssetChange::Operation operation) const = 0;
    /** The address that burned units are sent to */
    virtual QString burnAddress() const = 0;

    /** Work in the background, one at a time. Returns false if there is work already. The signals tell the result. */
    virtual bool startPrepare(const AssetChange& change) = 0;   //!< needs an unlocked wallet
    virtual bool startSend() = 0;                               //!< what was prepared last
    virtual bool isWorking() const = 0;

    virtual bool isWalletLocked() const = 0;
    /** Ask for the passphrase if it is needed. The wallet stays unlocked as long as the result lives; null if it was cancelled. */
    virtual std::shared_ptr<void> unlockWallet() = 0;
    virtual QString formatCoins(qint64 amount) const = 0;

Q_SIGNALS:
    void statusChanged();
    void changed();
    /** error is empty on success */
    void prepared(const AssetChange& change, qint64 fee, const QString& error);
    void sent(const AssetChange& change, const QString& txid, const QString& error);
};

#endif // RAVEN_QT_ASSETUPDATEBACKEND_H
