// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETDETAILSDIALOG_H
#define RAVEN_QT_ASSETDETAILSDIALOG_H

#include "assetdetailsbackend.h"
#include "assetpage.h"

#include <QDialog>
#include <QUrl>

#include <functional>

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
QT_END_NAMESPACE

/** What the chain and the wallet know about one asset. */
class AssetDetailsPage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_DETAILS,
        TAB_HOLDERS,
        TAB_HISTORY,
        TAB_COINS
    };

    explicit AssetDetailsPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(AssetDetailsBackend* backend);
    void showAsset(const QString& name);
    void showTab(int index);
    /** Ready for a name to be typed */
    void focusName();

    /** Opens a web address; tests replace it */
    std::function<void(const QUrl&)> urlOpener;

    static QString kindText(AssetDetails::Kind kind);

Q_SIGNALS:
    /** Fill in the form that requests a snapshot */
    void snapshotRequested(const QString& asset);
    /** Go to the form that changes, burns or remints; tab is one of AssetUpdatePage */
    void updateRequested(const QString& asset, int tab);

private Q_SLOTS:
    void updateStatus();
    void changed();
    void showClicked();
    void copyHash();
    void openWithGateway();
    void holdersClicked();
    void holdersReady(const QString& name, const QList<HolderEntry>& holders, int count, qint64 total, const QString& error);
    void taggedReady(const QString& name, const QList<HolderEntry>& holders, int count, const QString& error);
    void copyHolders();
    void copyTxid();
    void updateButtons();
    void toggleLock();

private:
    AssetDetailsBackend* backend;
    AssetDetails asset;
    bool fShown;        //!< there is an asset to show
    bool fTagged;       //!< the holders list has tagged addresses
    QList<AssetCoin> coins;

    QComboBox* nameBox;
    QPushButton* buttonShow;
    QLabel* problemText;

    QLabel* detailName;
    QLabel* detailKind;
    QLabel* detailAmount;
    QLabel* detailUnits;
    QLabel* detailReissuable;
    QLabel* detailHeight;
    QLabel* detailHash;
    QLabel* detailOwner;
    QLabel* detailRestrictions;
    QLabel* detailBalance;
    QLabel* detailPermanent;
    QLabel* detailMetadata;
    QLabel* detailBurned;
    QLabel* detailRemint;
    QLabel* detailToll;
    QLabel* detailConsume;
    QLabel* detailExpiry;
    QLabel* detailLocked;
    QLabel* detailControls;
    QWidget* recordButtons;
    QPushButton* buttonMetadata;
    QPushButton* buttonBurn;
    QPushButton* buttonRemint;
    QPushButton* buttonConsume;
    QFormLayout* detailForm;
    QPushButton* buttonCopyHash;
    QPushButton* buttonOpen;
    QPushButton* buttonSnapshot;

    AssetListModel* holderModel;
    AssetListProxy* holderProxy;
    QLabel* holdersTitle;
    QLineEdit* holdersText;
    QPushButton* buttonHolders;
    QPushButton* buttonTagged;
    QPushButton* buttonCopyHolders;

    AssetListModel* historyModel;
    AssetListProxy* historyProxy;
    AssetTableView* historyView;
    QPushButton* buttonCopyTxid;

    AssetListModel* coinModel;
    AssetListProxy* coinProxy;
    AssetTableView* coinView;
    QLabel* coinsTitle;
    QPushButton* buttonLock;

    void reload();
    void reloadWallet();
    QWidget* createDetails();
    QWidget* createHolders();
    QWidget* createHistory();
    QWidget* createCoins();
    QString amountText(qint64 amount) const;
    /** -1 if none is selected */
    int selectedCoin() const;
};

/** The window of the asset details. */
class AssetDetailsDialog : public QDialog
{
    Q_OBJECT

public:
    AssetDetailsDialog(const PlatformStyle* platformStyle, AssetDetailsBackend* backend, QWidget* parent = nullptr);

    AssetDetailsPage* page() { return detailsPage; }
    /** Show the window with this asset */
    void showAsset(const QString& name);

private:
    AssetDetailsPage* detailsPage;
};

#endif // RAVEN_QT_ASSETDETAILSDIALOG_H
