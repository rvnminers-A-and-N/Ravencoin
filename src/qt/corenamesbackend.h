// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_CORENAMESBACKEND_H
#define RAVEN_QT_CORENAMESBACKEND_H

#include "namesbackend.h"

#include <univalue.h>

class AssetWorker;
class ClientModel;
class CWallet;
class WalletModel;

/** Names of this node and one wallet, through the RPC calls of names phase 1 (the same as the console). */
class CoreNamesBackend : public NamesBackend
{
    Q_OBJECT

public:
    explicit CoreNamesBackend(QObject* parent = nullptr);
    ~CoreNamesBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    QString suffix() const override;
    QList<NameInfo> myNames() const override { return cachedNames; }
    QStringList knownNames() const override;
    bool resolveNow(const QString& text, NameInfo& info, QString& error) const override;
    void startResolve(const QString& text) override;
    bool checkAvailable(const QString& name, QString& canonical, bool& fFree, QStringList& lookAlikes, QString& error) const override;
    qint64 registerCost(const QString& name) const override;
    int recordSize(const NameRecordDraft& record, QString& error) const override;
    bool isAddress(const QString& text) const override;
    QString newAddress() override;
    bool startRegister(const QString& name, const QString& toAddress) override;
    bool startSetRecord(const QString& name, const NameRecordDraft& record) override;
    bool startTransfer(const QString& name, const QString& toAddress, bool withAsset) override;
    bool isWorking() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;

    /** The object of resolvename as a NameInfo */
    static NameInfo infoFromJSON(const UniValue& obj);
    static UniValue recordToJSON(const NameRecordDraft& record);

public Q_SLOTS:
    void refresh() override;

private Q_SLOTS:
    void changed();

private:
    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;    //!< what the user asks for
    AssetWorker* reader;    //!< the list
    AssetWorker* resolver;  //!< lookups while typing
    bool fReload;
    QString nextResolve;    //!< asked for while a lookup was running
    QList<NameInfo> cachedNames;

    CWallet* wallet() const;
    void runResolve(const QString& text);
    bool startAction(const QString& action, const QString& name, const std::string& method, const UniValue& params);
};

#endif // RAVEN_QT_CORENAMESBACKEND_H
