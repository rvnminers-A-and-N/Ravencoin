// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "walletframe.h"
#include "walletmodel.h"

#include "ravengui.h"
#include "walletview.h"

#include <cassert>
#include <cstdio>

#include <QHBoxLayout>
#include <QLabel>

WalletFrame::WalletFrame(const PlatformStyle *_platformStyle, RavenGUI *_gui) :
    QFrame(_gui),
    gui(_gui),
    platformStyle(_platformStyle)
{
    // Leave HBox hook for adding a list view later
    QHBoxLayout *walletFrameLayout = new QHBoxLayout(this);
    setContentsMargins(0,0,0,0);
    walletStack = new QStackedWidget(this);
    walletFrameLayout->setContentsMargins(0,0,0,0);
    walletFrameLayout->addWidget(walletStack);

    QLabel *noWallet = new QLabel(tr("No wallet has been loaded."));
    noWallet->setAlignment(Qt::AlignCenter);
    walletStack->addWidget(noWallet);
}

WalletFrame::~WalletFrame()
{
}

void WalletFrame::setClientModel(ClientModel *_clientModel)
{
    this->clientModel = _clientModel;
}

bool WalletFrame::addWallet(WalletModel *walletModel)
{
    if (!gui || !clientModel || !walletModel) {
        return false;
    }

    const QString name = walletModel->getWalletName();
    if (mapWalletViews.count(name) > 0) {
        return false;
    }

    WalletView *walletView = new WalletView(platformStyle, this);
    walletView->setRavenGUI(gui);
    walletView->setClientModel(clientModel);
    walletView->setWalletModel(walletModel);
    walletView->showOutOfSyncWarning(bOutOfSync);

     /* TODO we should goto the currently selected page once dynamically adding wallets is supported */
    walletView->gotoOverviewPage();
    walletStack->addWidget(walletView);
    mapWalletViews[name] = walletView;

    // Ensure a walletView is able to show the main window
    connect(walletView, SIGNAL(showNormalIfMinimized()), gui, SLOT(showNormalIfMinimized()));

    connect(walletView, SIGNAL(outOfSyncWarningClicked()), this, SLOT(outOfSyncWarningClicked()));

    return true;
}

bool WalletFrame::setCurrentWallet(const QString& name)
{
    if (mapWalletViews.count(name) == 0)
        return false;

    WalletView *walletView = mapWalletViews.value(name);
    walletStack->setCurrentWidget(walletView);
    assert(walletView);
    walletView->updateEncryptionStatus();
    return true;
}

bool WalletFrame::removeWallet(const QString &name)
{
    if (mapWalletViews.count(name) == 0)
        return false;

    WalletView *walletView = mapWalletViews.take(name);
    walletStack->removeWidget(walletView);
    return true;
}

void WalletFrame::removeAllWallets()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        walletStack->removeWidget(i.value());
    mapWalletViews.clear();
}

bool WalletFrame::handlePaymentRequest(const SendCoinsRecipient &recipient)
{
    WalletView *walletView = currentWalletView();
    if (!walletView)
        return false;

    return walletView->handlePaymentRequest(recipient);
}

void WalletFrame::showOutOfSyncWarning(bool fShow)
{
    bOutOfSync = fShow;
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->showOutOfSyncWarning(fShow);
}

void WalletFrame::gotoOverviewPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoOverviewPage();
}

void WalletFrame::gotoHistoryPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoHistoryPage();
}

void WalletFrame::gotoReceiveCoinsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoReceiveCoinsPage();
}

void WalletFrame::gotoSendCoinsPage(QString addr)
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoSendCoinsPage(addr);
}

void WalletFrame::gotoSignMessageTab(QString addr)
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->gotoSignMessageTab(addr);
}

void WalletFrame::gotoVerifyMessageTab(QString addr)
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->gotoVerifyMessageTab(addr);
}

void WalletFrame::encryptWallet(bool status)
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->encryptWallet(status);
}

void WalletFrame::backupWallet()
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->backupWallet();
}

void WalletFrame::changePassphrase()
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->changePassphrase();
}

void WalletFrame::unlockWallet()
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->unlockWallet();
}

void WalletFrame::getMyWords()
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->getMyWords();
}


void WalletFrame::usedSendingAddresses()
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->usedSendingAddresses();
}

void WalletFrame::usedReceivingAddresses()
{
    WalletView *walletView = currentWalletView();
    if (walletView)
        walletView->usedReceivingAddresses();
}

WalletView *WalletFrame::currentWalletView()
{
    return qobject_cast<WalletView*>(walletStack->currentWidget());
}

void WalletFrame::outOfSyncWarningClicked()
{
    Q_EMIT requestedSyncWarningInfo();
}

/** RVN START */
void WalletFrame::gotoAssetsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoAssetsPage();
}

void WalletFrame::gotoCreateAssetsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoCreateAssetsPage();
}

void WalletFrame::gotoManageAssetsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoManageAssetsPage();
}

void WalletFrame::gotoRestrictedAssetsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoRestrictedAssetsPage();
}

void WalletFrame::gotoMessagingPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoMessagingPage();
}

void WalletFrame::gotoRewardsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoRewardsPage();
}

void WalletFrame::gotoVaultsPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoVaultsPage();
}

void WalletFrame::showAssetUpgrade()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showAssetUpgrade();
}

void WalletFrame::showPsbtDialog()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showPsbtDialog();
}

void WalletFrame::showAddressList()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showAddressList();
}

void WalletFrame::showLabels()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showLabels();
}

void WalletFrame::showSeedCheck()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showSeedCheck();
}

void WalletFrame::showSweep()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showSweep();
}

void WalletFrame::showSwaps()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showSwaps();
}

void WalletFrame::showMultisig()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showMultisig();
}

void WalletFrame::showHardwareWallet()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showHardwareWallet();
}

void WalletFrame::showEcies()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showEcies();
}

void WalletFrame::showConsolidate()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showConsolidate();
}

void WalletFrame::showTokenAddressOp()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showTokenAddressOp();
}

void WalletFrame::showTagLookup()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showTagLookup();
}

void WalletFrame::showUniqueBatch()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showUniqueBatch();
}

void WalletFrame::showWalletInfo()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showWalletInfo();
}

void WalletFrame::showInvoices()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showInvoices();
}

void WalletFrame::showWatchOnly()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showWatchOnly();
}

void WalletFrame::showAssetDetails()
{
    WalletView* walletView = currentWalletView();
    if (walletView)
        walletView->showAssetDetails();
}

void WalletFrame::gotoVotingPage()
{
    QMap<QString, WalletView*>::const_iterator i;
    for (i = mapWalletViews.constBegin(); i != mapWalletViews.constEnd(); ++i)
        i.value()->gotoVotingPage();
}
