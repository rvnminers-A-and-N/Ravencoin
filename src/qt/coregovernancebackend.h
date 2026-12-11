// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREGOVERNANCEBACKEND_H
#define RAVEN_QT_COREGOVERNANCEBACKEND_H

#include "governancebackend.h"

class AssetWorker;
class ClientModel;
class CWallet;
class UniValue;
class WalletModel;

QT_BEGIN_NAMESPACE
class QTimer;
QT_END_NAMESPACE

/** fee_split of this node and one wallet, through the RPC calls of docs/proposals/fee-split.md section 11. */
class CoreGovernanceBackend : public GovernanceBackend
{
    Q_OBJECT

public:
    explicit CoreGovernanceBackend(QObject* parent = nullptr);
    ~CoreGovernanceBackend();

    void setClientModel(ClientModel* clientModel);
    void setWalletModel(WalletModel* walletModel);

    AssetFeatureStatus status() const override;
    FeeSplitSummary summary() const override { return cachedSummary; }
    QList<FundProposalEntry> proposals() const override { return cachedProposals; }
    bool checkAddress(const QString& address) const override;
    bool startPropose(qint64 amount, const QString& payee, const QString& title, const QString& documentHash) override;
    bool startVote(const QString& txid, const QString& choice) override;
    bool startExecute(const QString& txid) override;
    bool startDonate(const QString& target, qint64 amount) override;
    bool isWorking() const override;
    QStringList vetoes() const override;
    bool setVeto(const QString& txid, bool fVeto, QString& error) override;
    bool feeSplit(qint64 fee, qint64& burn, qint64& pool, qint64& fund) const override;
    bool isWalletLocked() const override;
    std::shared_ptr<void> unlockWallet() override;
    QString formatCoins(qint64 amount) const override;

    /** The answers of the calls, read into what the page shows */
    static FeeSplitSummary SummaryFromJSON(const UniValue& info, const UniValue& fund);
    static FundProposalEntry ProposalFromJSON(const UniValue& proposal);
    /** A reason of the rules, in words; as it is if there are none for it */
    static QString reasonText(const QString& reason);

private Q_SLOTS:
    void reload();
    void report();

private:
    ClientModel* clientModel;
    WalletModel* walletModel;
    AssetWorker* worker;
    AssetWorker* reader;
    QTimer* reportTimer;
    bool fReload;
    bool fWasActive;

    mutable AssetFeatureStatus cachedStatus;
    FeeSplitSummary cachedSummary;
    QList<FundProposalEntry> cachedProposals;
    QStringList cachedVetoes;

    CWallet* wallet() const;
    void startReport();
    bool startCall(int action, const std::string& method, const UniValue& params);
};

#endif // RAVEN_QT_COREGOVERNANCEBACKEND_H
