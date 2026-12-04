// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "manageassetspage.h"

#include "assetupdatepage.h"
#include "mineablepage.h"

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
    assetUpdatePage->hide();
    assetMineablePage->hide();

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(tabs);
    tabs->tabBar()->hide(); // nothing to choose from
}

bool ManageAssetsPage::isActive() const
{
    return tabs->count() > 1;
}

void ManageAssetsPage::setActive(bool fActive)
{
    if (fActive == isActive())
        return;
    if (fActive) {
        tabs->addTab(assetUpdatePage, tr("Metadata, burning, reminting and tolls"));
        tabs->addTab(assetMineablePage, tr("Mineable assets"));
    } else {
        tabs->setCurrentIndex(0);
        for (QWidget* page : {(QWidget*)assetMineablePage, (QWidget*)assetUpdatePage}) {
            tabs->removeTab(tabs->indexOf(page));
            page->hide();
        }
    }
    tabs->tabBar()->setVisible(fActive);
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
