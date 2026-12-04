// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VAULTASSETSPAGE_H
#define RAVEN_QT_VAULTASSETSPAGE_H

#include "assetpage.h"
#include "vaultassetsbackend.h"

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/**
 * Manage Assets > Vault assets: vault assets ^NAME (vault_assets). Vaults (list, face value, interest schedule, melt, top up,
 * reserve; for the owner unmelt, remint, withdraw), Issue, and Votes (the binding vote of a vault: propose, vote, execute).
 */
class VaultAssetsPage : public AssetPage
{
    Q_OBJECT

public:
    explicit VaultAssetsPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(VaultAssetsBackend* backend);
    /** Seconds the confirmation buttons stay disabled (0 in tests) */
    void setConfirmDelay(int seconds) { confirmDelay = seconds; }
    /** For tests: what the last confirmation asked, and answer the next one without a dialog */
    QString lastQuestion() const { return strLastQuestion; }
    void setAutoConfirm(int answer) { nAutoConfirm = answer; }
    /** For tests: the PSBT of the last operation that other holders still have to sign */
    QString lastPsbt() const { return strLastPsbt; }

    enum Tab { TabVaults, TabIssue, TabVotes };

public Q_SLOTS:
    void showTab(int index);
    void selectVault(const QString& name);

Q_SIGNALS:
    void assetDetailsRequested(const QString& name);
    /** Open this PSBT for co-signing (Token-controlled addresses > Co-sign) */
    void cosignRequested(const QString& psbt);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reload();
    void updateDetails();
    void updateIssueForm();
    void updateVoteForm();
    void sent(const VaultAssetRequest& request, const QString& txid, const QString& detail, const QString& error);
    void signaturesNeeded(const VaultAssetRequest& request, const QString& psbt, const QStringList& tokens, const QString& detail);

private:
    QWidget* createVaults();
    QWidget* createIssue();
    QWidget* createVotes();
    int selectedEntry() const;
    QString amountText(qint64 amount, int units) const;
    QString termsText(const VaultAssetEntry& entry) const;
    /** Parse an amount with the given decimals; -1 if it isn't one */
    static qint64 parseAmount(const QString& text, int decimals);
    bool confirm(const QString& title, const QList<QPair<QString, QString> >& rows, const QStringList& notes);
    void send(const VaultAssetRequest& request);
    void act(VaultAssetRequest::Operation op);
    /** The token-controlled addresses in a "from" box, keeping the selection */
    void fillSources(QComboBox* box);
    const VaultAssetSource* source(QComboBox* box) const;
    /** Where an operation comes from; false with a problem if the box of other holders' tokens doesn't parse */
    bool takeFrom(QComboBox* box, QLineEdit* roots, VaultAssetRequest& request, QString& problem) const;
    /** Shows the box of other holders' tokens only when this wallet's tokens aren't enough */
    void updateFrom(QComboBox* box, QLineEdit* roots, QLabel* note);

    int confirmDelay;
    int nAutoConfirm;
    QString strLastQuestion;
    QString strLastPsbt;
    QList<VaultAssetSource> sources;
    VaultAssetsBackend* backend;
    QList<VaultAssetEntry> entries;

    // Vaults
    AssetListModel* vaultModel;
    AssetListProxy* vaultProxy;
    AssetTableView* vaultView;
    QLineEdit* vaultSearch;
    QLabel* vaultDetails;
    QLabel* vaultWarning;
    AssetListModel* scheduleModel;
    AssetListProxy* scheduleProxy;
    AssetTableView* scheduleView;
    QLineEdit* actionAmount;
    QLineEdit* actionAddress;
    QComboBox* actionFrom;
    QLineEdit* actionRoots;
    QLabel* actionFromNote;
    QPushButton* buttonMelt;
    QPushButton* buttonTopUp;
    QPushButton* buttonReserve;
    QPushButton* buttonUnmelt;
    QPushButton* buttonRemint;
    QPushButton* buttonWithdraw;
    QPushButton* buttonDetails;
    QLabel* actionResult;

    // Issue
    QComboBox* issueName;
    QLineEdit* issueQty;
    QSpinBox* issueUnits;
    QLineEdit* issueFund;
    QLineEdit* issueReserve;
    QLineEdit* issueAddress;
    QCheckBox* issueRemintable;
    QCheckBox* issueUnmeltByVote;
    QCheckBox* issueZeroRemint;
    QCheckBox* issueTermsByVote;
    QCheckBox* issueMetadataMutable;
    QLineEdit* issueHash;
    QComboBox* issueKind;
    QSpinBox* issuePeriod;
    QLineEdit* issueRate;
    QLineEdit* issueFixed;
    QLineEdit* issueInterestAddress;
    QSpinBox* issueQuorum;
    QSpinBox* issueThreshold;
    QLabel* issueSummary;
    QLabel* issueWarning;
    QPushButton* buttonIssue;

    // Votes
    QLabel* voteDetails;
    QComboBox* voteFrom;
    QLineEdit* voteRoots;
    QLabel* voteFromNote;
    QComboBox* voteAction;
    QLineEdit* voteAmount;
    QSpinBox* votePeriod;
    QLineEdit* voteRate;
    QLineEdit* voteInterestAddress;
    QSpinBox* voteDelay;
    QSpinBox* voteDuration;
    QLabel* voteHash;
    QLabel* voteWarning;
    QPushButton* buttonPropose;
    QPushButton* buttonYes;
    QPushButton* buttonNo;
    QPushButton* buttonAbstain;
    QPushButton* buttonExecute;
};

#endif // RAVEN_QT_VAULTASSETSPAGE_H
