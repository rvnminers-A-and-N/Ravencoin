// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_REWARDSPAGE_H
#define RAVEN_QT_REWARDSPAGE_H

#include "assetpage.h"
#include "rewardsbackend.h"

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** Snapshots of the holders of an asset, and the distribution of rewards to them. */
class RewardsPage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_SNAPSHOTS,
        TAB_HOLDERS,
        TAB_DISTRIBUTE,
        TAB_DISTRIBUTIONS
    };

    explicit RewardsPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(RewardsBackend* backend);
    void showTab(int index);

    /** Seconds until the confirmation can be accepted; 0 in tests */
    int confirmDelay;

public Q_SLOTS:
    /** Fill in the form that requests a snapshot */
    void focusAsset(const QString& asset);

Q_SIGNALS:
    /** Show what is known about an asset */
    void assetDetailsRequested(const QString& asset);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reloadRewards();
    void reloadWallet();

    void updateSnapshotButtons();
    void updateRequestForm();
    void requestClicked();
    void cancelSnapshotClicked();
    void purgeSnapshotClicked();
    void showHolders();
    void distributeSnapshot();
    void showSnapshotMenu(const QPoint& pos);
    void holdersReady(const QString& asset, int height, const QList<HolderEntry>& holders, const QString& error);
    void copyHolders();

    void updateForm();
    void previewClicked();
    void previewReady(const RewardRequest& request, const RewardPreview& preview, const QString& error);
    void distributeClicked();
    void feeReady(const RewardRequest& request, qint64 fee, const QString& error);
    void distributionStarted(const RewardRequest& request, const QString& error);

    void updateDistributionDetails();
    void cancelDistributionClicked();
    void copyTransactions();

private:
    RewardsBackend* backend;

    AssetListModel* snapshotModel;
    AssetListProxy* snapshotProxy;
    AssetListModel* holderModel;
    AssetListProxy* holderProxy;
    AssetListModel* paymentModel;
    AssetListProxy* paymentProxy;
    AssetListModel* distributionModel;
    AssetListProxy* distributionProxy;

    QList<SnapshotEntry> snapshots;
    QList<DistributionEntry> distributions;
    QList<RewardSource> sources;
    QString shownHolders;       //!< id of the snapshot whose holders are shown
    RewardRequest previewed;    //!< what the preview is about
    RewardPreview preview;
    bool fPreview;
    std::shared_ptr<void> unlocked;

    // Snapshots
    QLineEdit* snapshotText;
    AssetTableView* snapshotView;
    QPushButton* buttonHolders;
    QPushButton* buttonDistribute;
    QPushButton* buttonCancelSnapshot;
    QPushButton* buttonPurgeSnapshot;
    QComboBox* requestAsset;
    QSpinBox* requestHeight;
    QLabel* requestText;
    QPushButton* buttonRequest;

    // Holders
    QLabel* holdersTitle;
    QLineEdit* holdersText;
    AssetTableView* holderView;
    QPushButton* buttonCopyHolders;

    // Distribute
    QComboBox* formSnapshot;
    QComboBox* formReward;
    QLineEdit* formAmount;
    QLabel* formAmountText;
    QPlainTextEdit* formExceptions;
    QLineEdit* formChange;
    QPushButton* buttonPreview;
    AssetTableView* paymentView;
    QLabel* previewText;
    QPushButton* buttonReview;
    QLabel* formText;

    // Distributions
    AssetTableView* distributionView;
    QLabel* distributionText;
    QPushButton* buttonCopyTransactions;
    QPushButton* buttonCancelDistribution;

    QWidget* createSnapshots();
    QWidget* createHolders();
    QWidget* createDistribute();
    QWidget* createDistributions();

    static void fillHolders(AssetListModel* model, const QList<HolderEntry>& holders, int units);
    QString formatReward(const QString& reward, int units, qint64 amount) const;
    /** -1 if none is selected */
    int selectedSnapshot() const;
    int selectedDistribution() const;
    QString snapshotState(const SnapshotEntry& snapshot) const;
    static QString distributionState(const DistributionEntry& entry);
    QString distributionHelp(const DistributionEntry& entry) const;
    const RewardSource* selectedSource() const;
    /** What the form asks for. problem tells what is wrong with it, empty if nothing is. */
    RewardRequest formRequest(QString& problem) const;
};

#endif // RAVEN_QT_REWARDSPAGE_H
