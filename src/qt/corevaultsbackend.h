// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREVAULTSBACKEND_H
#define RAVEN_QT_COREVAULTSBACKEND_H

#include "vaultsbackend.h"

#include <boost/signals2/connection.hpp>

class AssetWorker;
class ClientModel;
class CWallet;
class WalletModel;

QT_BEGIN_NAMESPACE
class QDateTime;
class QTimer;
QT_END_NAMESPACE

/** The vaults page's view of this node and one wallet. */
class CoreVaultsBackend : public VaultsBackend
{
    Q_OBJECT

public:
    explicit CoreVaultsBackend(QObject* parent = nullptr);
    ~CoreVaultsBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    int maxTokens() const override;
    bool knowsHolders() const override;
    QList<VaultEntry> vaults() const override { return cachedVaults; }
    QList<VaultKey> keys() const override { return cachedKeys; }
    QList<VaultSource> sources() const override { return cachedSources; }
    bool isTokenName(const QString& name) const override;
    bool isValidAddress(const QString& address) const override;
    bool startPreview(int required, const QStringList& names) override;
    bool startAdd(int required, const QStringList& names, const QString& label) override;
    bool startDeposit(const VaultDeposit& deposit) override;
    bool startSendDeposit() override;
    bool startSpend(const VaultSpend& spend) override;
    bool startProposal(const VaultSpend& spend) override;
    bool startFindTokens(const QStringList& names) override;
    bool startReview(const QString& text) override;
    bool startSign(const VaultTransaction& transaction) override;
    bool startCombine(const VaultTransaction& transaction, const QString& text) override;
    bool startSend(const VaultTransaction& transaction) override;
    bool startRescan(int height) override;
    bool isWorking() const override;
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;
    bool hasPsbt() const override { return true; }
    bool toPsbt(const VaultTransaction& transaction, QByteArray& psbt, QString& error) const override;
    bool fromPsbt(const QByteArray& psbt, QString& text, QString& error) const override;

private Q_SLOTS:
    void blocksChanged();
    void balanceChanged();
    void report();

private:
    struct PendingDeposit;

    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;    //!< for what the user asks for
    AssetWorker* reader;    //!< for the lists
    QTimer* reportTimer;
    bool fReload;
    std::shared_ptr<PendingDeposit> pendingDeposit;

    mutable AssetFeatureStatus cachedStatus;
    QList<VaultEntry> cachedVaults;
    QList<VaultKey> cachedKeys;
    QList<VaultSource> cachedSources;

    CWallet* wallet() const;
    void startReport();
};

#endif // RAVEN_QT_COREVAULTSBACKEND_H
