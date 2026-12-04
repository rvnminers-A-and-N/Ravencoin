// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "manageassetspage.h"

#include "assetupdatepage.h"
#include "mineablepage.h"
#include "vaultassetspage.h"

#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

ManageAssetsPage::ManageAssetsPage(const PlatformStyle* platformStyle, QWidget* reissue, QWidget* parent) :
    QWidget(parent),
    reissuePage(reissue)
{
    tabs = new QTabWidget(this);
    tabs->setObjectName("manageTabs");
    tabs->setDocumentMode(true);
    reissue->setWindowFlags(Qt::Widget);
    tabs->addTab(reissue, tr("Reissue"));
    assetUpdatePage = new AssetUpdatePage(platformStyle, this);
    assetMineablePage = new MineablePage(platformStyle, this);
    assetVaultsPage = new VaultAssetsPage(platformStyle, this);
    assetUpdatePage->hide();
    assetMineablePage->hide();
    assetVaultsPage->hide();

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(tabs);
    tabs->tabBar()->hide(); // nothing to choose from
}

bool ManageAssetsPage::isActive() const
{
    return tabs->indexOf(assetUpdatePage) >= 0;
}

void ManageAssetsPage::setActive(bool fActive)
{
    if (fActive == isActive())
        return;
    if (fActive) {
        // Right after Reissue, so that Vault assets (shown by its own deployment) stays last whichever comes first
        tabs->insertTab(1, assetUpdatePage, tr("Metadata, burning, reminting and tolls"));
        tabs->insertTab(2, assetMineablePage, tr("Mineable assets"));
    } else {
        tabs->setCurrentIndex(0);
        for (QWidget* page : {(QWidget*)assetMineablePage, (QWidget*)assetUpdatePage}) {
            tabs->removeTab(tabs->indexOf(page));
            page->hide();
        }
    }
    tabs->tabBar()->setVisible(tabs->count() > 1);
}

void ManageAssetsPage::setVaultsActive(bool fActive)
{
    const bool fShown = tabs->indexOf(assetVaultsPage) >= 0;
    if (fActive == fShown)
        return;
    if (fActive) {
        tabs->addTab(assetVaultsPage, tr("Vault assets"));
    } else {
        if (tabs->currentWidget() == assetVaultsPage)
            tabs->setCurrentIndex(0);
        tabs->removeTab(tabs->indexOf(assetVaultsPage));
        assetVaultsPage->hide();
    }
    tabs->tabBar()->setVisible(tabs->count() > 1);
}

void ManageAssetsPage::showVaults()
{
    if (tabs->indexOf(assetVaultsPage) >= 0)
        tabs->setCurrentWidget(assetVaultsPage);
}

void ManageAssetsPage::showReissue()
{
    tabs->setCurrentWidget(reissuePage);
}

void ManageAssetsPage::showUpdate(const QString& name, int tab)
{
    if (!isActive())
        return;
    tabs->setCurrentWidget(assetUpdatePage);
    assetUpdatePage->showTab(tab);
    assetUpdatePage->showAsset(name);
}

void ManageAssetsPage::showMineable()
{
    if (isActive())
        tabs->setCurrentWidget(assetMineablePage);
}
