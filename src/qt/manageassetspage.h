// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_MANAGEASSETSPAGE_H
#define RAVEN_QT_MANAGEASSETSPAGE_H

#include <QWidget>

class AssetUpdatePage;
class MineablePage;
class PlatformStyle;

QT_BEGIN_NAMESPACE
class QTabWidget;
QT_END_NAMESPACE

/** Manage Assets: the form that reissues, and, once their rules are active, the pages for metadata, burning and mineable assets. */
class ManageAssetsPage : public QWidget
{
    Q_OBJECT

public:
    /** Takes the form over */
    ManageAssetsPage(const PlatformStyle* platformStyle, QWidget* reissue, QWidget* parent = nullptr);

    AssetUpdatePage* updatePage() { return assetUpdatePage; }
    MineablePage* mineablePage() { return assetMineablePage; }
    bool isActive() const;

public Q_SLOTS:
    /** Show the pages that need the next asset rules, or hide them */
    void setActive(bool fActive);
    void showReissue();
    /** tab: of AssetUpdatePage */
    void showUpdate(const QString& name, int tab);
    void showMineable();

private:
    QTabWidget* tabs;
    QWidget* reissuePage;
    AssetUpdatePage* assetUpdatePage;
    MineablePage* assetMineablePage;
};

#endif // RAVEN_QT_MANAGEASSETSPAGE_H
