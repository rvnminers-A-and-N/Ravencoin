// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREMINEABLEBACKEND_H
#define RAVEN_QT_COREMINEABLEBACKEND_H

#include "mineablebackend.h"

class AssetWorker;
class ClientModel;
class CWallet;
class WalletModel;

QT_BEGIN_NAMESPACE
class QDateTime;
class QTimer;
QT_END_NAMESPACE

/** The mineable assets of this node and one wallet. */
class CoreMineableBackend : public MineableBackend
{
    Q_OBJECT

public:
    explicit CoreMineableBackend(QObject* parent = nullptr);
    ~CoreMineableBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    int height() const override { return nCachedHeight; }
    int claimLimit() const override;
    int assetLimit() const override;
    int minInterval() const override;
    int maxInterval() const override;
    QList<MineableEntry> entries() const override { return cachedEntries; }
    QList<MineableClaim> claims() const override { return cachedClaims; }
    QStringList names() const override { return cachedNames; }
    bool checkHash(const QString& hash) const override;
    QStringList requiredTokens(const QString& name) const override;
    bool testRun(const MineableTerms& terms, MineableTestRun& result, QString& error) const override;
    bool startPrepare(const MineableTerms& terms) override;
    bool startRegister() override;
    bool isWorking() const override;
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;

    /** A reason of the rules, in words; as it is if there are none for it */
    static QString reasonText(const QString& reason);

private Q_SLOTS:
    void changed();
    void report();

private:
    struct Pending;

    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;    //!< for what the user asks for
    AssetWorker* reader;    //!< for the lists
    QTimer* reportTimer;
    bool fReload;
    std::shared_ptr<Pending> pending;

    mutable AssetFeatureStatus cachedStatus;
    int nCachedHeight;
    QList<MineableEntry> cachedEntries;
    QList<MineableClaim> cachedClaims;
    QStringList cachedNames;

    CWallet* wallet() const;
    void startReport();
};

#endif // RAVEN_QT_COREMINEABLEBACKEND_H
