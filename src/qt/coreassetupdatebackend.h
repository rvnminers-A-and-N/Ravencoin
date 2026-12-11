// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREASSETUPDATEBACKEND_H
#define RAVEN_QT_COREASSETUPDATEBACKEND_H

#include "assetupdatebackend.h"

#include <string>

class AssetWorker;
class ClientModel;
class CNewAsset;
class CReissueAsset;
class CWallet;
class WalletModel;

QT_BEGIN_NAMESPACE
class QDateTime;
class QTimer;
QT_END_NAMESPACE

/** The records of the assets of this node, and one wallet. */
class CoreAssetUpdateBackend : public AssetUpdateBackend
{
    Q_OBJECT

public:
    explicit CoreAssetUpdateBackend(QObject* parent = nullptr);
    ~CoreAssetUpdateBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    bool tollsActive() const override;
    bool assetsV3Active() const override;
    QString consumeAddress() const override;
    QStringList assets() const override;
    bool record(const QString& name, AssetRecord& record, QString& error) const override;
    bool check(const AssetChange& change, AssetRecord& after, QString& error) const override;
    bool checkHash(const QString& hash) const override;
    bool isValidAddress(const QString& address) const override;
    qint64 cost(AssetChange::Operation operation) const override;
    QString burnAddress() const override;
    QList<AssetLock> locks(const QString& name) const override;
    bool consumptions(const QString& name, QList<AssetConsumption>& out, QString& error) const override;
    qint64 renewCost(int blocks) const override;
    bool startPrepare(const AssetChange& change) override;
    bool startSend() override;
    bool isWorking() const override;
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;

    /** A reason of the rules, in words; as it is if there are none for it */
    static QString reasonText(const QString& reason);
    /** A hash as text of any form the new rules know, as it is kept; empty if it is none */
    static std::string hashFromText(const QString& text);

    /** The fields that the new rules add to the record, without the wallet */
    static void fillRecord(const CNewAsset& asset, AssetRecord& record);
    /** Units of the asset in outputs of the wallet that can't be spent before their height (NB-4) */
    static qint64 LockedAssetAmount(CWallet* pwallet, const std::string& name);
    /** The update that a change stands for */
    static CReissueAsset updateFromChange(const CNewAsset& asset, const AssetChange& change);

private Q_SLOTS:
    void somethingChanged();
    void report();

private:
    struct Pending;

    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;
    QTimer* reportTimer;
    std::shared_ptr<Pending> pending;
    mutable AssetFeatureStatus cachedStatus;

    CWallet* wallet() const;
    void startReport();
};

#endif // RAVEN_QT_COREASSETUPDATEBACKEND_H
