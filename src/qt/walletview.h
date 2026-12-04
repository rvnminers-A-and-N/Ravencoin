// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_WALLETVIEW_H
#define RAVEN_QT_WALLETVIEW_H

#include "amount.h"

#include <QPointer>
#include <QStackedWidget>

class RavenGUI;
class ClientModel;
class OverviewPage;
class PlatformStyle;
class ReceiveCoinsDialog;
class SendCoinsDialog;
class SendCoinsRecipient;
class TransactionView;
class WalletModel;
class AddressBookPage;
class AssetsDialog;
class CreateAssetDialog;
class ReissueAssetDialog;
class RestrictedAssetsDialog;
class AssetDetailsDialog;
class CoreAssetUpdateBackend;
class CoreAssetUpgradeBackend;
class CoreMineableBackend;
class SwapsDaemon;
class SwapsPage;
class CoreVaultsBackend;
class ManageAssetsPage;
class VaultsPage;
class CoreAssetDetailsBackend;
class CoreMessagingBackend;
class CoreRewardsBackend;
class MessagingPage;
class RewardsPage;
class CoreVotingBackend;
class VotingPage;

QT_BEGIN_NAMESPACE
class QModelIndex;
class QProgressDialog;
QT_END_NAMESPACE

/*
  WalletView class. This class represents the view to a single wallet.
  It was added to support multiple wallet functionality. Each wallet gets its own WalletView instance.
  It communicates with both the client and the wallet models to give the user an up-to-date view of the
  current core state.
*/
class WalletView : public QStackedWidget
{
    Q_OBJECT

public:
    explicit WalletView(const PlatformStyle *platformStyle, QWidget *parent);
    ~WalletView();

    void setRavenGUI(RavenGUI *gui);
    /** Set the client model.
        The client model represents the part of the core that communicates with the P2P network, and is wallet-agnostic.
    */
    void setClientModel(ClientModel *clientModel);
    WalletModel *getWalletModel() { return walletModel; }
    /** Set the wallet model.
        The wallet model represents a raven wallet, and offers access to the list of transactions, address book and sending
        functionality.
    */
    void setWalletModel(WalletModel *walletModel);

    bool handlePaymentRequest(const SendCoinsRecipient& recipient);

    void showOutOfSyncWarning(bool fShow);

private:
    ClientModel *clientModel;
    WalletModel *walletModel;

    OverviewPage *overviewPage;
    QWidget *transactionsPage;
    ReceiveCoinsDialog *receiveCoinsPage;
    SendCoinsDialog *sendCoinsPage;
    AddressBookPage *usedSendingAddressesPage;
    AddressBookPage *usedReceivingAddressesPage;

    TransactionView *transactionView;

    QProgressDialog *progressDialog;
    const PlatformStyle *platformStyle;


    /** RVN START */
    AssetsDialog *assetsPage;
    CreateAssetDialog *createAssetsPage;
    ReissueAssetDialog *manageAssetsPage;
    RestrictedAssetsDialog *restrictedAssetsPage;
    CoreMessagingBackend *messagingBackend;
    MessagingPage *messagingPage;
    QPointer<SwapsPage> swapsPage;
    /** The swap daemon when this wallet started it; it is stopped with the wallet */
    SwapsDaemon *swapsDaemon = nullptr;
    CoreRewardsBackend *rewardsBackend;
    RewardsPage *rewardsPage;
    CoreAssetDetailsBackend *assetDetailsBackend;
    AssetDetailsDialog *assetDetailsDialog;
    ManageAssetsPage *managePage;
    CoreAssetUpgradeBackend *assetUpgradeBackend;
    CoreVaultsBackend *vaultsBackend;
    VaultsPage *vaultsPage;
    CoreMineableBackend *mineableBackend;
    CoreAssetUpdateBackend *assetUpdateBackend;
    CoreVotingBackend *votingBackend;
    VotingPage *votingPage;
    /** RVN END */

public Q_SLOTS:
    /** Switch to overview (home) page */
    void gotoOverviewPage();
    /** Switch to history (transactions) page */
    void gotoHistoryPage();
    /** Switch to receive coins page */
    void gotoReceiveCoinsPage();
    /** Switch to send coins page */
    void gotoSendCoinsPage(QString addr = "");

    /** Show Sign/Verify Message dialog and switch to sign message tab */
    void gotoSignMessageTab(QString addr = "");
    /** Show Sign/Verify Message dialog and switch to verify message tab */
    void gotoVerifyMessageTab(QString addr = "");

    /** Show incoming transaction notification for new transactions.

        The new items are those between start and end inclusive, under the given parent item.
    */
    void processNewTransaction(const QModelIndex& parent, int start, int end);
    /** Encrypt the wallet */
    void encryptWallet(bool status);
    /** Backup the wallet */
    void backupWallet();
    /** Change encrypted wallet passphrase */
    void changePassphrase();
    /** Ask for passphrase to unlock wallet temporarily */
    void unlockWallet();

    /** Show 12-words */
    void getMyWords();

    /** Show used sending addresses */
    void usedSendingAddresses();
    /** Show used receiving addresses */
    void usedReceivingAddresses();

    /** Re-emit encryption status signal */
    void updateEncryptionStatus();

    /** Show progress dialog e.g. for rescan */
    void showProgress(const QString &title, int nProgress);

    /** User has requested more information about the out of sync state */
    void requestedSyncWarningInfo();


    /** RVN START */
    /** Switch to assets page */

    void gotoAssetsPage();
    void gotoCreateAssetsPage();
    void gotoManageAssetsPage();
    void gotoRestrictedAssetsPage();

    /** Switch to the messages and channels page */
    void gotoMessagingPage();
    /** Switch to the snapshots and rewards page */
    void gotoRewardsPage();
    /** Switch to the vaults page */
    void gotoVaultsPage();
    /** Tell what the next asset rules bring and whether they are active */
    void showAssetUpgrade();
    /** Show the entries that need the next asset rules, or hide them */
    void setAssetsV2Active(bool fActive);
    /** Switch to the form that changes, burns or remints an asset */
    void updateAsset(const QString& name, int tab);
    /** Show what is known about an asset; the name may be empty */
    void showAssetDetails(const QString& name = QString());
    /** The PSBT dialog for this wallet */
    void showPsbtDialog(const QString& psbt = QString());
    /** Every address of this wallet */
    void showAddressList();
    /** Name, type, seed ID, paths, key pool, encryption and file of this wallet */
    void showWalletInfo();
    /** Issue several unique assets in one transaction (issueunique) */
    void showUniqueBatch();
    /** Look up the tags and freezes of restricted assets */
    void showTagLookup();
    void showTokenAddressOp();
    /** Merge small coins (consolidateutxos), with a preview */
    void showConsolidate();
    /** Encrypt or decrypt a message (ECIES, Electrum compatible) */
    void showEcies();
    /** Use a hardware wallet through an external signer */
    void showHardwareWallet();
    /** Make or add a multisig address */
    void showMultisig();
    /** Sweep a private key into this wallet */
    void showSweep();
    /** Buy coins or an asset with a Lightning payment (the swap daemon) */
    void showSwaps();
    /** Check the backup of the 12 words */
    void showSeedCheck();
    /** Export and import labels (BIP329) */
    void showLabels();
    /** Payment requests of others to pay */
    void showInvoices();
    /** Addresses watched without keys */
    void showWatchOnly();
    /** Switch to the snapshots and rewards page, with the name of an asset filled in */
    void requestSnapshot(const QString& name);

    /** Switch to the page of asset holder votes */
    void gotoVotingPage();

    /** RVN END */

Q_SIGNALS:
    /** The entries that need the next asset rules are to be shown or hidden */
    void assetsV2ActiveChanged(bool fActive);
    /** The manage assets page is wanted */
    void manageAssetsPageRequested();
    /** The snapshots and rewards page is wanted */
    void rewardsPageRequested();
    /** Number of unread messages on message channels */
    void unreadMessagesChanged(int count);
    /** Signal that we want to show the main window */
    void showNormalIfMinimized();
    /**  Fired when a message should be reported to the user */
    void message(const QString &title, const QString &message, unsigned int style);
    /** Encryption status of wallet changed */
    void encryptionStatusChanged();
    /** HD-Enabled status of wallet changed (only possible during startup) */
    void hdEnabledStatusChanged();
    /** Notify that a new transaction appeared */
    void incomingTransaction(const QString& date, const CAmount& amount, const QString& amountText, const QString& type, const QString& address, const QString& label, const QString& assetName, const QString& walletName);
    /** Notify that the out of sync warning icon has been pressed */
    void outOfSyncWarningClicked();
    /** Show the assets GUI */
    void checkAssets();
};

#endif // RAVEN_QT_WALLETVIEW_H
