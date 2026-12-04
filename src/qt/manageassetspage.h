// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_MANAGEASSETSPAGE_H
#define RAVEN_QT_MANAGEASSETSPAGE_H

#include <QWidget>

class AssetUpdatePage;
class MineablePage;
class VaultAssetsPage;
class PlatformStyle;

QT_BEGIN_NAMESPACE
class QTabWidget;
QT_END_NAMESPACE

/** Manage Assets: the form that reissues, and, once their rules are active, the pages for metadata, burning, mineable assets and vault assets. */
class ManageAssetsPage : public QWidget
{
    Q_OBJECT

public:
    /** Takes the form over */
    ManageAssetsPage(const PlatformStyle* platformStyle, QWidget* reissue, QWidget* parent = nullptr);

    AssetUpdatePage* updatePage() { return assetUpdatePage; }
    MineablePage* mineablePage() { return assetMineablePage; }
    VaultAssetsPage* vaultAssetsPage() { return assetVaultsPage; }
    bool isActive() const;

public Q_SLOTS:
    /** Show the pages that need the next asset rules, or hide them */
    void setActive(bool fActive);
    void showReissue();
    /** tab: of AssetUpdatePage */
    void showUpdate(const QString& name, int tab);
    void showMineable();
    /** Show the page of the vault assets once vault_assets is active, or hide it */
    void setVaultsActive(bool fActive);
    void showVaults();

private:
    QTabWidget* tabs;
    QWidget* reissuePage;
    AssetUpdatePage* assetUpdatePage;
    MineablePage* assetMineablePage;
    VaultAssetsPage* assetVaultsPage;
};

#endif // RAVEN_QT_MANAGEASSETSPAGE_H
