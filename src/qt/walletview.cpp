// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "walletview.h"

#include "coreaddresslistbackend.h"
#include "corecall.h"
#include "corepsbtbackend.h"
#include "corewalletinfo.h"
#include "uniquebatchdialog.h"
#include "taglookupdialog.h"
#include "tokenaddressopdialog.h"
#include "consolidatedialog.h"
#include "eciesdialog.h"
#include "hardwarewalletdialog.h"
#include "multisigdialog.h"
#include "sweepdialog.h"
#include "httpswapsbackend.h"
#include "swapsdaemon.h"
#include "swapspage.h"
#include "seedcheckdialog.h"
#include "labelsdialog.h"
#include "invoicesdialog.h"
#include "watchonlydialog.h"

#include "addressbookpage.h"
#include "askpassphrasedialog.h"
#include "ravengui.h"
#include "clientmodel.h"
#include "assetdetailsdialog.h"
#include "assetupdatepage.h"
#include "assetupgrade.h"
#include "coreassetdetailsbackend.h"
#include "coreassetupdatebackend.h"
#include "coreassetupgrade.h"
#include "coremessagingbackend.h"
#include "coremineablebackend.h"
#include "corerewardsbackend.h"
#include "corevaultsbackend.h"
#include "corevotingbackend.h"
#include "guiutil.h"
#include "manageassetspage.h"
#include "messagingpage.h"
#include "mineablepage.h"
#include "rewardspage.h"
#include "optionsmodel.h"
#include "ravenunits.h"
#include "overviewpage.h"
#include "platformstyle.h"
#include "receivecoinsdialog.h"
#include "sendcoinsdialog.h"
#include "signverifymessagedialog.h"
#include "transactionrecord.h"
#include "transactiontablemodel.h"
#include "assettablemodel.h"
#include "transactionview.h"
#include "vaultspage.h"
#include "votingpage.h"
#include "walletmodel.h"
#include "assetsdialog.h"
#include "createassetdialog.h"
#include "reissueassetdialog.h"
#include "restrictedassetsdialog.h"
#include <validation.h>

#include "ui_interface.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QProgressDialog>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>


WalletView::WalletView(const PlatformStyle *_platformStyle, QWidget *parent):
    QStackedWidget(parent),
    clientModel(0),
    walletModel(0),
    platformStyle(_platformStyle)
{
    // Create tabs
    overviewPage = new OverviewPage(platformStyle);

    transactionsPage = new QWidget(this);
    QVBoxLayout *vbox = new QVBoxLayout();
    QHBoxLayout *hbox_buttons = new QHBoxLayout();
    transactionView = new TransactionView(platformStyle, this);
    vbox->addWidget(transactionView);
    QPushButton *exportButton = new QPushButton(tr("&Export"), this);
    exportButton->setToolTip(tr("Export the data in the current tab to a file"));
    if (platformStyle->getImagesOnButtons()) {
        exportButton->setIcon(platformStyle->SingleColorIcon(":/icons/export"));
    }
    hbox_buttons->addStretch();
    hbox_buttons->addWidget(exportButton);
    vbox->addLayout(hbox_buttons);
    transactionsPage->setLayout(vbox);
    receiveCoinsPage = new ReceiveCoinsDialog(platformStyle);
    sendCoinsPage = new SendCoinsDialog(platformStyle);

    assetsPage = new AssetsDialog(platformStyle);
    createAssetsPage = new CreateAssetDialog(platformStyle);
    manageAssetsPage = new ReissueAssetDialog(platformStyle);
    restrictedAssetsPage = new RestrictedAssetsDialog(platformStyle);
    messagingBackend = new CoreMessagingBackend(this);
    messagingPage = new MessagingPage(platformStyle);
    messagingPage->setBackend(messagingBackend);
    rewardsBackend = new CoreRewardsBackend(this);
    rewardsPage = new RewardsPage(platformStyle);
    rewardsPage->setBackend(rewardsBackend);
    assetDetailsBackend = new CoreAssetDetailsBackend(this);
    assetDetailsDialog = new AssetDetailsDialog(platformStyle, assetDetailsBackend, this);
    assetUpgradeBackend = new CoreAssetUpgradeBackend(this);
    vaultsBackend = new CoreVaultsBackend(this);
    vaultsPage = new VaultsPage(platformStyle);
    vaultsPage->setBackend(vaultsBackend);
    managePage = new ManageAssetsPage(platformStyle, manageAssetsPage);
    mineableBackend = new CoreMineableBackend(this);
    managePage->mineablePage()->setBackend(mineableBackend);
    assetUpdateBackend = new CoreAssetUpdateBackend(this);
    managePage->updatePage()->setBackend(assetUpdateBackend);
    votingBackend = new CoreVotingBackend(this);
    votingPage = new VotingPage(platformStyle);
    votingPage->setBackend(votingBackend);

    usedSendingAddressesPage = new AddressBookPage(platformStyle, AddressBookPage::ForEditing, AddressBookPage::SendingTab, this);
    usedReceivingAddressesPage = new AddressBookPage(platformStyle, AddressBookPage::ForEditing, AddressBookPage::ReceivingTab, this);

    addWidget(overviewPage);
    addWidget(transactionsPage);
    addWidget(receiveCoinsPage);
    addWidget(sendCoinsPage);

    /** RVN START */
    addWidget(assetsPage);
    addWidget(createAssetsPage);
    addWidget(managePage);
    addWidget(restrictedAssetsPage);
    addWidget(messagingPage);
    addWidget(rewardsPage);
    addWidget(vaultsPage);
    addWidget(votingPage);
    /** RVN END */

    // Clicking on a transaction on the overview pre-selects the transaction on the transaction history page
    connect(overviewPage, SIGNAL(transactionClicked(QModelIndex)), transactionView, SLOT(focusTransaction(QModelIndex)));
    connect(overviewPage, SIGNAL(outOfSyncWarningClicked()), this, SLOT(requestedSyncWarningInfo()));

    // Double-clicking on a transaction on the transaction history page shows details
    connect(transactionView, SIGNAL(doubleClicked(QModelIndex)), transactionView, SLOT(showDetails()));

    // Clicking on "Export" allows to export the transaction list
    connect(exportButton, SIGNAL(clicked()), transactionView, SLOT(exportClicked()));

    // Pass through messages from sendCoinsPage
    connect(sendCoinsPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    // Pass through messages from transactionView
    connect(transactionView, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));

    /** RVN START */
    connect(assetsPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    connect(createAssetsPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    connect(manageAssetsPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    connect(restrictedAssetsPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    connect(messagingPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    connect(votingPage, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));
    connect(messagingPage, SIGNAL(unreadCountChanged(int)), this, SIGNAL(unreadMessagesChanged(int)));
    connect(overviewPage, SIGNAL(assetDetailsClicked(QString)), this, SLOT(showAssetDetails(QString)));
    connect(transactionView, SIGNAL(assetDetailsClicked(QString)), this, SLOT(showAssetDetails(QString)));
    connect(rewardsPage, SIGNAL(assetDetailsRequested(QString)), this, SLOT(showAssetDetails(QString)));
    connect(assetDetailsDialog->page(), SIGNAL(snapshotRequested(QString)), this, SLOT(requestSnapshot(QString)));
    connect(assetDetailsDialog->page(), SIGNAL(updateRequested(QString,int)), this, SLOT(updateAsset(QString,int)));
    connect(managePage->mineablePage(), SIGNAL(assetDetailsRequested(QString)), this, SLOT(showAssetDetails(QString)));
    connect(vaultsPage, SIGNAL(assetDetailsRequested(QString)), this, SLOT(showAssetDetails(QString)));
    connect(assetUpgradeBackend, SIGNAL(activeChanged(bool)), this, SLOT(setAssetsV2Active(bool)));
    connect(overviewPage, SIGNAL(assetSendClicked(QModelIndex)), assetsPage, SLOT(focusAsset(QModelIndex)));
    connect(overviewPage, SIGNAL(assetIssueSubClicked(QModelIndex)), createAssetsPage, SLOT(focusSubAsset(QModelIndex)));
    connect(overviewPage, SIGNAL(assetIssueUniqueClicked(QModelIndex)), createAssetsPage, SLOT(focusUniqueAsset(QModelIndex)));
    connect(overviewPage, SIGNAL(assetReissueClicked(QModelIndex)), managePage, SLOT(showReissue()));
    connect(overviewPage, SIGNAL(assetReissueClicked(QModelIndex)), manageAssetsPage, SLOT(focusReissueAsset(QModelIndex)));
    /** RNV END */
}

WalletView::~WalletView()
{
}

void WalletView::setRavenGUI(RavenGUI *gui)
{
    if (gui)
    {
        // Clicking on a transaction on the overview page simply sends you to transaction history page
        connect(overviewPage, SIGNAL(transactionClicked(QModelIndex)), gui, SLOT(gotoHistoryPage()));

        // Clicking on a asset menu item Send
        connect(overviewPage, SIGNAL(assetSendClicked(QModelIndex)), gui, SLOT(gotoAssetsPage()));

        // Clicking on a asset menu item Issue Sub
        connect(overviewPage, SIGNAL(assetIssueSubClicked(QModelIndex)), gui, SLOT(gotoCreateAssetsPage()));

        // Clicking on a asset menu item Issue Unique
        connect(overviewPage, SIGNAL(assetIssueUniqueClicked(QModelIndex)), gui, SLOT(gotoCreateAssetsPage()));

        // Clicking on a asset menu item Reissue
        connect(overviewPage, SIGNAL(assetReissueClicked(QModelIndex)), gui, SLOT(gotoManageAssetsPage()));

        // Receive and report messages
        connect(this, SIGNAL(message(QString,QString,unsigned int)), gui, SLOT(message(QString,QString,unsigned int)));

        // Pass through encryption status changed signals
        connect(this, SIGNAL(encryptionStatusChanged()), gui, SLOT(updateWalletStatus()));

        // Pass through transaction notifications
        connect(this, SIGNAL(incomingTransaction(QString,CAmount,QString,QString,QString,QString,QString,QString)), gui, SLOT(incomingTransaction(QString,CAmount,QString,QString,QString,QString,QString,QString)));

        // Connect HD enabled state signal 
        connect(this, SIGNAL(hdEnabledStatusChanged()), gui, SLOT(updateWalletStatus()));

        // Pass through checkAssets calls to the GUI
        connect(this, SIGNAL(checkAssets()), gui, SLOT(checkAssets()));

        // The entries that need the next asset rules
        connect(this, SIGNAL(assetsV2ActiveChanged(bool)), gui, SLOT(setAssetsV2Active(bool)));
        gui->setAssetsV2Active(assetUpgradeBackend->state().isActive());

        // Another page asks for the manage assets page
        connect(this, SIGNAL(manageAssetsPageRequested()), gui, SLOT(gotoManageAssetsPage()));

        // Another page asks for the rewards page
        connect(this, SIGNAL(rewardsPageRequested()), gui, SLOT(gotoRewardsPage()));

        // Show the number of unread messages
        connect(this, SIGNAL(unreadMessagesChanged(int)), gui, SLOT(setUnreadMessages(int)));
        gui->setUnreadMessages(messagingPage->unreadCount());
    }
}

void WalletView::setClientModel(ClientModel *_clientModel)
{
    this->clientModel = _clientModel;

    overviewPage->setClientModel(_clientModel);
    sendCoinsPage->setClientModel(_clientModel);
    messagingBackend->setClientModel(_clientModel);
    rewardsBackend->setClientModel(_clientModel);
    assetDetailsBackend->setClientModel(_clientModel);
    vaultsBackend->setClientModel(_clientModel);
    mineableBackend->setClientModel(_clientModel);
    assetUpdateBackend->setClientModel(_clientModel);
    assetUpgradeBackend->setClientModel(_clientModel);
    votingBackend->setClientModel(_clientModel);
}

void WalletView::setWalletModel(WalletModel *_walletModel)
{
    this->walletModel = _walletModel;

    // Put transaction list in tabs
    transactionView->setModel(_walletModel);
    overviewPage->setWalletModel(_walletModel);
    receiveCoinsPage->setModel(_walletModel);
    sendCoinsPage->setModel(_walletModel);
    usedReceivingAddressesPage->setModel(_walletModel ? _walletModel->getAddressTableModel() : nullptr);
    usedSendingAddressesPage->setModel(_walletModel ? _walletModel->getAddressTableModel() : nullptr);

    /** RVN START */
    assetsPage->setModel(_walletModel);
    createAssetsPage->setModel(_walletModel);
    manageAssetsPage->setModel(_walletModel);
    restrictedAssetsPage->setModel(_walletModel);
    messagingBackend->setWalletModel(_walletModel);
    rewardsBackend->setWalletModel(_walletModel);
    assetDetailsBackend->setWalletModel(_walletModel);
    vaultsBackend->setWalletModel(_walletModel);
    mineableBackend->setWalletModel(_walletModel);
    assetUpdateBackend->setWalletModel(_walletModel);
    votingBackend->setWalletModel(_walletModel);

    if (_walletModel)
    {
        // Receive and pass through messages from wallet model
        connect(_walletModel, SIGNAL(message(QString,QString,unsigned int)), this, SIGNAL(message(QString,QString,unsigned int)));

        // Handle changes in encryption status
        connect(_walletModel, SIGNAL(encryptionStatusChanged()), this, SIGNAL(encryptionStatusChanged()));
        updateEncryptionStatus();

        // update HD status
        Q_EMIT hdEnabledStatusChanged();

        // Balloon pop-up for new transaction
        connect(_walletModel->getTransactionTableModel(), SIGNAL(rowsInserted(QModelIndex,int,int)),
                this, SLOT(processNewTransaction(QModelIndex,int,int)));

        // Ask for passphrase if needed
        connect(_walletModel, SIGNAL(requireUnlock()), this, SLOT(unlockWallet()));

        // Show progress dialog
        connect(_walletModel, SIGNAL(showProgress(QString,int)), this, SLOT(showProgress(QString,int)));
    }
}

void WalletView::processNewTransaction(const QModelIndex& parent, int start, int end)
{
    // Prevent balloon-spam when initial block download is in progress
    if (!walletModel || !clientModel || clientModel->inInitialBlockDownload())
        return;

    TransactionTableModel *ttm = walletModel->getTransactionTableModel();
    if (!ttm || ttm->processingQueuedTransactions())
        return;

    /** RVN START */
    // With the addition of asset transactions, there can be multiple transaction that need notifications
    // so we need to loop through all new transaction that were added to the transaction table and display
    // notifications for each individual transaction
    QString assetName = "";
    QString feeHash, feeText;
    for (int i = start; i <= end; i++) {
        // What an asset transaction cost is told with the assets, not as a payment to yourself
        const QModelIndex row = ttm->index(i, 0, parent);
        if (ttm->data(row, TransactionTableModel::TypeRole).toInt() == TransactionRecord::AssetFee) {
            feeHash = ttm->data(row, TransactionTableModel::TxHashRole).toString();
            feeText = ttm->data(row, TransactionTableModel::NamedAmountRole).toString();
            continue;
        }
        QString date = ttm->index(i, TransactionTableModel::Date, parent).data().toString();
        qint64 amount = ttm->index(i, TransactionTableModel::Amount, parent).data(Qt::EditRole).toULongLong();
        QString type = ttm->index(i, TransactionTableModel::Type, parent).data().toString();
        QModelIndex index = ttm->index(i, 0, parent);
        QString address = ttm->data(index, TransactionTableModel::AddressRole).toString();
        QString label = ttm->data(index, TransactionTableModel::LabelRole).toString();
        assetName = ttm->data(index, TransactionTableModel::AssetNameRole).toString();

        QString amountText = ttm->data(index, TransactionTableModel::NamedAmountRole).toString();
        if (!feeText.isEmpty() && ttm->data(index, TransactionTableModel::TxHashRole).toString() == feeHash)
            amountText += "\n" + tr("Fee: %1").arg(feeText);
        Q_EMIT incomingTransaction(date, amount, amountText, type, address, label, assetName, walletModel->getWalletName());
    }
    /** RVN END */

    /** Everytime we get an new transaction. We should check to see if assets are enabled or not */
    overviewPage->showAssets();
    transactionView->showAssets();
    Q_EMIT checkAssets();

    assetsPage->processNewTransaction();
    createAssetsPage->updateAssetList();
    manageAssetsPage->updateAssetsList();

}

void WalletView::gotoOverviewPage()
{
    setCurrentWidget(overviewPage);
    Q_EMIT checkAssets();
}

void WalletView::gotoHistoryPage()
{
    setCurrentWidget(transactionsPage);
}

void WalletView::gotoReceiveCoinsPage()
{
    setCurrentWidget(receiveCoinsPage);
}

void WalletView::gotoSendCoinsPage(QString addr)
{
    setCurrentWidget(sendCoinsPage);

    if (!addr.isEmpty())
        sendCoinsPage->setAddress(addr);
}

void WalletView::gotoSignMessageTab(QString addr)
{
    // calls show() in showTab_SM()
    SignVerifyMessageDialog *signVerifyMessageDialog = new SignVerifyMessageDialog(platformStyle, this);
    signVerifyMessageDialog->setAttribute(Qt::WA_DeleteOnClose);
    signVerifyMessageDialog->setModel(walletModel);
    signVerifyMessageDialog->showTab_SM(true);

    if (!addr.isEmpty())
        signVerifyMessageDialog->setAddress_SM(addr);
}

void WalletView::gotoVerifyMessageTab(QString addr)
{
    // calls show() in showTab_VM()
    SignVerifyMessageDialog *signVerifyMessageDialog = new SignVerifyMessageDialog(platformStyle, this);
    signVerifyMessageDialog->setAttribute(Qt::WA_DeleteOnClose);
    signVerifyMessageDialog->setModel(walletModel);
    signVerifyMessageDialog->showTab_VM(true);

    if (!addr.isEmpty())
        signVerifyMessageDialog->setAddress_VM(addr);
}

bool WalletView::handlePaymentRequest(const SendCoinsRecipient& recipient)
{
    // Kept as an invoice, so that it can be paid later and its status followed
    if (walletModel && !recipient.address.isEmpty() && !recipient.paymentRequest.IsInitialized()) {
        CoreInvoiceBackend invoices(walletModel->getWallet());
        InvoicesDialog store(platformStyle);
        store.setBackend(&invoices);
        store.addRequest(recipient);
    }
    return sendCoinsPage->handlePaymentRequest(recipient);
}

void WalletView::showWatchOnly()
{
    WatchOnlyDialog* dialog = new WatchOnlyDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    CoreAddressListBackend* addresses = new CoreAddressListBackend(wallet);
    CoreWatchOnlyBackend* backend = new CoreWatchOnlyBackend(addresses, CoreCallerFor(wallet));
    connect(dialog, &QObject::destroyed, [addresses, backend]() { delete backend; delete addresses; });
    WalletModel* model = walletModel;
    dialog->setCoinFormatter([model](qint64 amount) { return FormatCoins(model, amount); });
    dialog->setBackend(backend);
    if (walletModel) {
        dialog->setSettingsGroup(GUIUtil::walletSettingsGroup(walletModel->getWalletName()));
        connect(walletModel, SIGNAL(balanceChanged(CAmount, CAmount, CAmount, CAmount, CAmount, CAmount)), dialog, SLOT(refresh()));
    }
    dialog->show();
}

void WalletView::showInvoices()
{
    InvoicesDialog* dialog = new InvoicesDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreInvoiceBackend* backend = new CoreInvoiceBackend(walletModel ? walletModel->getWallet() : nullptr);
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    WalletModel* model = walletModel;
    dialog->setCoinFormatter([model](qint64 amount) { return FormatCoins(model, amount); });
    dialog->setBackend(backend);
    if (walletModel)
        connect(walletModel, SIGNAL(balanceChanged(CAmount, CAmount, CAmount, CAmount, CAmount, CAmount)), dialog, SLOT(refresh()));
    connect(dialog, &InvoicesDialog::payRequested, this, [this](const SendCoinsRecipient& request) {
        gotoSendCoinsPage();
        sendCoinsPage->pasteEntry(request);
    });
    dialog->show();
}

void WalletView::showOutOfSyncWarning(bool fShow)
{
    overviewPage->showOutOfSyncWarning(fShow);
}

void WalletView::updateEncryptionStatus()
{
    Q_EMIT encryptionStatusChanged();
}

void WalletView::encryptWallet(bool status)
{
    if(!walletModel)
        return;
    AskPassphraseDialog dlg(status ? AskPassphraseDialog::Encrypt : AskPassphraseDialog::Decrypt, this);
    dlg.setModel(walletModel);
    dlg.exec();

    updateEncryptionStatus();
}

void WalletView::backupWallet()
{
    QString filename = GUIUtil::getSaveFileName(this,
        tr("Backup Wallet"), QString(),
        tr("Wallet Data (*.dat)"), nullptr);

    if (filename.isEmpty())
        return;

    if (!walletModel->backupWallet(filename)) {
        Q_EMIT message(tr("Backup Failed"), tr("There was an error trying to save the wallet data to %1.").arg(filename),
            CClientUIInterface::MSG_ERROR);
        }
    else {
        Q_EMIT message(tr("Backup Successful"), tr("The wallet data was successfully saved to %1.").arg(filename),
            CClientUIInterface::MSG_INFORMATION);
    }
}

void WalletView::changePassphrase()
{
    AskPassphraseDialog dlg(AskPassphraseDialog::ChangePass, this);
    dlg.setModel(walletModel);
    dlg.exec();
}

void WalletView::unlockWallet()
{
    if(!walletModel)
        return;
    // Unlock wallet when requested by wallet model
    if (walletModel->getEncryptionStatus() == WalletModel::Locked)
    {
        AskPassphraseDialog dlg(AskPassphraseDialog::Unlock, this);
        dlg.setModel(walletModel);
        dlg.exec();
    }
}
void WalletView::getMyWords()
{
    // Create the box and set the default text.
    QMessageBox box;
    box.setWindowTitle(tr("Recovery information. (Will close after 5 min)"));
    box.setText(tr("No words available."));
    box.setStandardButtons(QMessageBox::Close);
    box.button(QMessageBox::Close)->animateClick(300000);

    // Check for HD-wallet and set text if not HD-wallet.
    if(!walletModel->hd44Enabled())
        box.setText(tr("This wallet is not a HD wallet, words not supported."));

    // Unlock wallet requested by wallet model
    WalletView::unlockWallet();

    // Make sure wallet is unlocked before trying to fetch the words.
    // When unlocked, set the text to 12words and passphrase.
    if (walletModel->getEncryptionStatus() != WalletModel::Locked)
        box.setText(walletModel->getMyWords());

    // Show the box
    box.exec();
}

void WalletView::usedSendingAddresses()
{
    if(!walletModel)
        return;

    usedSendingAddressesPage->show();
    usedSendingAddressesPage->raise();
    usedSendingAddressesPage->activateWindow();
}

void WalletView::usedReceivingAddresses()
{
    if(!walletModel)
        return;

    usedReceivingAddressesPage->show();
    usedReceivingAddressesPage->raise();
    usedReceivingAddressesPage->activateWindow();
}

void WalletView::showProgress(const QString &title, int nProgress)
{
    if (nProgress == 0)
    {
        progressDialog = new QProgressDialog(title, "", 0, 100);
        progressDialog->setWindowModality(Qt::ApplicationModal);
        progressDialog->setMinimumDuration(0);
        progressDialog->setCancelButton(0);
        progressDialog->setAutoClose(false);
        progressDialog->setValue(0);
    }
    else if (nProgress == 100)
    {
        if (progressDialog)
        {
            progressDialog->close();
            progressDialog->deleteLater();
        }
    }
    else if (progressDialog)
        progressDialog->setValue(nProgress);
}

void WalletView::requestedSyncWarningInfo()
{
    Q_EMIT outOfSyncWarningClicked();
}

bool fFirstVisit = true;
/** RVN START */
void WalletView::gotoAssetsPage()
{
    if (fFirstVisit){
        fFirstVisit = false;
        assetsPage->handleFirstSelection();
    }
    setCurrentWidget(assetsPage);
    assetsPage->focusAssetListBox();
}

void WalletView::gotoCreateAssetsPage()
{
    setCurrentWidget(createAssetsPage);
}

void WalletView::gotoManageAssetsPage()
{
    setCurrentWidget(managePage);
}

void WalletView::gotoRestrictedAssetsPage()
{
    setCurrentWidget(restrictedAssetsPage);
}

void WalletView::gotoMessagingPage()
{
    setCurrentWidget(messagingPage);
}

void WalletView::gotoRewardsPage()
{
    setCurrentWidget(rewardsPage);
}

void WalletView::gotoVaultsPage()
{
    setCurrentWidget(vaultsPage);
}

void WalletView::showAssetUpgrade()
{
    AssetUpgradeDialog* dialog = new AssetUpgradeDialog(assetUpgradeBackend, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void WalletView::setAssetsV2Active(bool fActive)
{
    createAssetsPage->setAssetsV2Active(fActive);
    manageAssetsPage->setAssetsV2Active(fActive);
    managePage->setActive(fActive);
    Q_EMIT assetsV2ActiveChanged(fActive);
}

void WalletView::updateAsset(const QString& name, int tab)
{
    Q_EMIT manageAssetsPageRequested();
    managePage->showUpdate(name, tab);
    assetDetailsDialog->hide();
}

void WalletView::showAssetDetails(const QString& name)
{
    assetDetailsDialog->showAsset(name);
}

void WalletView::showPsbtDialog(const QString& psbt)
{
    OpenPsbtDialog(platformStyle, walletModel, this, psbt);
}

void WalletView::showAddressList()
{
    OpenAddressListDialog(platformStyle, walletModel, this);
}

void WalletView::showLabels()
{
    LabelsDialog* dialog = new LabelsDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreLabelBackend* backend = new CoreLabelBackend(walletModel ? walletModel->getWallet() : nullptr);
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showSeedCheck()
{
    SeedCheckDialog* dialog = new SeedCheckDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreSeedBackend* backend = new CoreSeedBackend(walletModel);
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showSweep()
{
    SweepDialog* dialog = new SweepDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreSweepBackend* backend = new CoreSweepBackend(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    WalletModel* model = walletModel;
    dialog->setCoinFormatter([model](qint64 amount) { return FormatCoins(model, amount); });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showSwaps()
{
    // One window per wallet: a swap that is shown goes on being shown
    if (swapsPage) {
        swapsPage->show();
        swapsPage->raise();
        swapsPage->activateWindow();
        return;
    }
    SwapsPage* page = new SwapsPage(platformStyle, this);
    page->setAttribute(Qt::WA_DeleteOnClose);
    HttpSwapsBackend* backend = new HttpSwapsBackend(page);
    CoreSwapsWallet* wallet = new CoreSwapsWallet(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(page, &QObject::destroyed, [wallet]() { delete wallet; });
    QSettings settings;
    // The state directory of the daemon is expected under the data directory of the wallet
    const QString state = GUIUtil::boostPathToQString(GetDataDir() / "rvnlight-buyerd");
    page->setEndpoint(settings.value("swapsDaemonUrl", SwapsPage::defaultUrl()).toString(), settings.value("swapsCookieFile", state + "/.cookie").toString(), true);
    SwapsDaemonOptions options;
    options.nodePath = settings.value("swapsNodePath", "node").toString();
    options.daemonPath = settings.value("swapsDaemonPath").toString();
    options.relays = settings.value("swapsRelays").toString();
    options.stateDir = settings.value("swapsStateDir", state).toString();
    options.lightningFile = settings.value("swapsLightningFile").toString();
    options.fAutoStart = settings.value("swapsDaemonAutoStart", false).toBool();
    page->setDaemonOptions(options);
    if (!swapsDaemon) {
        // It belongs to the wallet, not to the window: closing the window leaves the swaps going
        swapsDaemon = new SwapsDaemon(this);
        connect(qApp, &QCoreApplication::aboutToQuit, swapsDaemon, &SwapsDaemon::stopAndWait);
    }
    page->setWallet(wallet);
    page->setBackend(backend);
    page->setDaemon(swapsDaemon);
    swapsPage = page;
    page->show();
    // Started by the wallet only when the user set that, or presses the button
    if (options.fAutoStart && !swapsDaemon->isRunning())
        page->startDaemonClicked();
    else
        page->connectClicked();
}

void WalletView::showMultisig()
{
    MultisigDialog* dialog = new MultisigDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreMultisigBackend* backend = new CoreMultisigBackend(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showHardwareWallet()
{
    HardwareWalletDialog* dialog = new HardwareWalletDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    dialog->setBackendFactory([wallet](const QString& command) -> HardwareBackend* {
        return new CoreHardwareBackend(wallet, CoreCallerFor(wallet), ExternalSigner::processRunner(command));
    });
    dialog->show();
}

void WalletView::showEcies()
{
    EciesDialog* dialog = new EciesDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreEciesBackend* backend = new CoreEciesBackend(walletModel);
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showConsolidate()
{
    ConsolidateDialog* dialog = new ConsolidateDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreConsolidateBackend* backend = new CoreConsolidateBackend(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    WalletModel* model = walletModel;
    dialog->setCoinFormatter([model](qint64 amount) { return FormatCoins(model, amount); });
    dialog->setAmountParser([model](const QString& text, qint64& amount) {
        CAmount value = 0;
        if (!model || !RavenUnits::parse(model->getOptionsModel()->getDisplayUnit(), text, &value))
            return false;
        amount = value;
        return true;
    });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showTokenAddressOp()
{
    TokenAddressOpDialog* dialog = new TokenAddressOpDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreTokenAddressOpBackend* backend = new CoreTokenAddressOpBackend(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    // The other holders sign in Vaults > Co-sign: show the prepared text there, reviewed
    connect(dialog, &TokenAddressOpDialog::cosignRequested, this, [this](const QString& text) {
        gotoVaultsPage();
        vaultsPage->showTab(VaultsPage::TAB_COSIGN);
        if (QPlainTextEdit* input = vaultsPage->findChild<QPlainTextEdit*>("cosignInput"))
            input->setPlainText(text);
        if (QPushButton* review = vaultsPage->findChild<QPushButton*>("buttonReview"))
            review->click();
    });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showTagLookup()
{
    TagLookupDialog* dialog = new TagLookupDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreTagBackend* backend = new CoreTagBackend(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showUniqueBatch()
{
    UniqueBatchDialog* dialog = new UniqueBatchDialog(platformStyle, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    CoreUniqueBatchBackend* backend = new CoreUniqueBatchBackend(CoreCallerFor(walletModel ? walletModel->getWallet() : nullptr));
    connect(dialog, &QObject::destroyed, [backend]() { delete backend; });
    WalletModel* model = walletModel;
    dialog->setCoinFormatter([model](qint64 amount) { return FormatCoins(model, amount); });
    dialog->setBackend(backend);
    dialog->show();
}

void WalletView::showWalletInfo()
{
    OpenWalletInfoDialog(platformStyle, walletModel, this);
}

void WalletView::requestSnapshot(const QString& name)
{
    Q_EMIT rewardsPageRequested();
    rewardsPage->focusAsset(name);
    assetDetailsDialog->hide();
}

void WalletView::gotoVotingPage()
{
    setCurrentWidget(votingPage);
}
/** RVN END */