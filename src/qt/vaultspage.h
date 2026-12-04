// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VAULTSPAGE_H
#define RAVEN_QT_VAULTSPAGE_H

#include "assetpage.h"
#include "vaultsbackend.h"

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** What a transaction takes out of which vaults, by which tokens, and where it goes. */
class VaultTransactionView : public QWidget
{
    Q_OBJECT

public:
    VaultTransactionView(const QString& name, QWidget* parent);

    void setTransaction(const VaultTransaction& transaction, const VaultsBackend* backend);
    void clear();

private:
    AssetListModel* model;
    AssetTableView* view;
    QLabel* summary;
};

/** Vaults: coins and assets that are opened by moving tokens. They are not part of the balance of the wallet. */
class VaultsPage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_VAULTS,
        TAB_CREATE,
        TAB_DEPOSIT,
        TAB_SPEND,
        TAB_COSIGN
    };

    enum Template {
        SINGLE_OWNER,
        COUNCIL,
        TREASURER
    };

    explicit VaultsPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(VaultsBackend* backend);
    void showTab(int index);

    /** Seconds until the confirmation can be accepted; 0 in tests */
    int confirmDelay;

    /** Where a token is, in words */
    static QString placeText(const VaultToken& token, bool fHoldersKnown);

Q_SIGNALS:
    /** Show what is known about an asset */
    void assetDetailsRequested(const QString& asset);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reload();

    void updateVaultDetails();
    void depositSelected();
    void spendSelected();
    void copyAddress();
    void copyBackup();
    void rescanClicked();
    void rescanned(const QString& error);

    void updateCreate();
    void addTokenClicked();
    void previewReady(int required, const QStringList& names, const QString& address, const QStringList& warnings, const QString& error);
    void createClicked();
    void added(const QString& address, const QString& error);

    void updateDeposit();
    void depositClicked();
    void depositReady(const VaultDeposit& deposit, qint64 fee, const QString& error);
    void depositSent(const VaultDeposit& deposit, const QString& txid, const QString& error);

    void updateSpend();
    void spendAllClicked();
    void reviewSpendClicked();
    void spendReady(const VaultSpend& spend, const VaultTransaction& transaction, const QString& error);
    void sendSpendClicked();
    void findTokensClicked();
    void tokensFound(const QMap<QString, QString>& places, const QString& error);
    void proposalClicked();
    void proposalReady(const VaultSpend& spend, const VaultTransaction& transaction, const QString& error);

    void updateCosign();
    void reviewClicked();
    void reviewReady(const VaultTransaction& transaction, const QString& error);
    void signClicked();
    void signedReady(const VaultTransaction& transaction, const QString& error);
    void combineClicked();
    void copyCosignText();
    void sendCosignClicked();
    void savePsbtClicked();
    void openPsbtClicked();
    void sent(const QString& txid, const QString& error);

private:
    VaultsBackend* backend;
    QList<VaultEntry> vaults;
    QList<VaultSource> sources;
    std::shared_ptr<void> unlocked;

    // What was prepared, and for what
    QString previewAddress;
    int previewRequired;
    QStringList previewNames;
    QStringList previewWarnings;
    QString previewError;
    VaultSpend preparedSpend;
    VaultTransaction preparedTransaction;
    VaultTransaction cosign;        //!< what is shown on the last tab
    bool fSendingSpend;             //!< which tab the transaction that is being sent is from

    // My vaults
    AssetListModel* vaultModel;
    AssetListProxy* vaultProxy;
    QLineEdit* vaultText;
    QCheckBox* showEmpty;
    AssetTableView* vaultView;
    QLabel* vaultDetails;
    QPushButton* buttonDepositVault;
    QPushButton* buttonSpendVault;
    QPushButton* buttonCopyAddress;
    QPushButton* buttonCopyBackup;
    QPushButton* buttonRescan;

    // Create
    QComboBox* createTemplate;
    QLabel* createHelp;
    QFormLayout* createForm;
    QComboBox* createToken;
    QPushButton* buttonAddToken;
    QPlainTextEdit* createTokens;
    QSpinBox* createRequired;
    QCheckBox* createWithOwner;
    QLineEdit* createLabel;
    QLabel* createAddress;
    QLabel* createWarning;
    QLabel* createText;
    QPushButton* buttonCreate;

    // Deposit
    QComboBox* depositVault;
    QComboBox* depositAsset;
    QLineEdit* depositAmount;
    QLabel* depositAvailable;
    QLabel* depositWarning;
    QLabel* depositText;
    QPushButton* buttonDeposit;

    // Spend
    QComboBox* spendVault;
    QComboBox* spendAsset;
    QLineEdit* spendAmount;
    QPushButton* buttonSpendAll;
    QLabel* spendAvailable;
    QLineEdit* spendTo;
    QCheckBox* spendFeeFromWallet;
    QCheckBox* spendPsbt;
    QGroupBox* spendMissing;
    QPlainTextEdit* spendRoots;
    QPushButton* buttonFindTokens;
    QPushButton* buttonReviewSpend;
    QPushButton* buttonProposal;
    QPushButton* buttonSendSpend;
    QLabel* spendText;
    QLabel* spendWarning;
    VaultTransactionView* spendView;

    // Co-sign
    QLabel* cosignKeys;
    QPushButton* buttonCopyKeys;
    QPlainTextEdit* cosignInput;
    QPushButton* buttonReview;
    QPushButton* buttonCombine;
    QPushButton* buttonOpenPsbt;
    VaultTransactionView* cosignView;
    QLabel* cosignWarning;
    QCheckBox* cosignConsent;
    QPushButton* buttonSign;
    QPushButton* buttonCopyCosign;
    QPushButton* buttonSavePsbt;
    QPushButton* buttonSendCosign;
    QLabel* cosignText;

    QWidget* createVaultsTab();
    QWidget* createCreateTab();
    QWidget* createDepositTab();
    QWidget* createSpendTab();
    QWidget* createCosignTab();

    const VaultEntry* findVault(const QString& address) const;
    const VaultEntry* selectedVault() const;
    static QString vaultName(const VaultEntry& vault);
    static QString contentText(const VaultContent& content, const VaultsBackend* backend);
    static QString opensText(const VaultEntry& vault);
    QString amountText(const QString& asset, int units, qint64 amount) const;
    /** The tokens of the form and how many are needed */
    QStringList formTokens(int& required, QString& problem) const;
    VaultDeposit formDeposit(QString& problem, QString& warning) const;
    VaultSpend formSpend(QString& problem, QStringList& missing) const;
    void dropPreparedSpend();
    void showCosign(const VaultTransaction& transaction);
    bool confirm(const QString& name, const QString& title, const QString& question);
    void fail(const QString& title, const QString& text);
    /** The list of what is taken out of vaults, for a question */
    QList<QPair<QString, QString> > takenRows(const VaultTransaction& transaction) const;
};

#endif // RAVEN_QT_VAULTSPAGE_H
