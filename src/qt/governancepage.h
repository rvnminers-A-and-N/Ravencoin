// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_GOVERNANCEPAGE_H
#define RAVEN_QT_GOVERNANCEPAGE_H

#include "assetpage.h"
#include "governancebackend.h"

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
QT_END_NAMESPACE

/** Governance: where the asset fees go (burn, future-miner pool, community fund), the proposals to pay from the fund, and voting
 *  on them. docs/proposals/fee-split.md section 12. */
class GovernancePage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_PROPOSALS,
        TAB_PROPOSE,
        TAB_DONATE
    };

    explicit GovernancePage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(GovernanceBackend* backend);
    void showTab(int index);

    /** Seconds until a confirmation can be accepted; 0 in tests */
    int confirmDelay;

    /** A status of the rules in words */
    static QString statusText(const QString& status);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reload();
    void updateDetails();
    void updateForms();
    void voteClicked(const QString& choice);
    void executeClicked();
    void proposeClicked();
    void donateClicked();
    void vetoClicked(bool fVeto);
    void updateSplit();
    void finished(int action, const QString& result, const QString& error);

private:
    GovernanceBackend* backend;
    FeeSplitSummary summary;
    QList<FundProposalEntry> entries;
    std::shared_ptr<void> unlocked;

    QLabel* tileFund;
    QLabel* tileCap;
    QLabel* tilePool;
    QLabel* tileTotals;

    AssetListModel* proposalModel;
    AssetListProxy* proposalProxy;
    QComboBox* proposalFilter;
    AssetTableView* proposalView;
    QLabel* proposalHelp;
    QLabel* proposalDetails;
    QLabel* proposalResult;
    QPushButton* buttonYes;
    QPushButton* buttonNo;
    QPushButton* buttonAbstain;
    QPushButton* buttonExecute;
    QCheckBox* checkVeto;

    QLineEdit* formAmount;
    QLineEdit* formPayee;
    QLineEdit* formTitle;
    QLineEdit* formHash;
    QLabel* formText;
    QLabel* formWarning;
    QPushButton* buttonPropose;

    QComboBox* donateTarget;
    QLineEdit* donateAmount;
    QLabel* donateText;
    QPushButton* buttonDonate;
    QLineEdit* splitFee;
    QLabel* splitText;

    QWidget* createHeader();
    QWidget* createProposals();
    QWidget* createPropose();
    QWidget* createDonate();
    int selectedEntry() const;
    bool confirm(const QString& object, const QString& title, const QString& question, const QList<QPair<QString, QString> >& rows, const QStringList& notes);
    bool begin();
};

#endif // RAVEN_QT_GOVERNANCEPAGE_H
