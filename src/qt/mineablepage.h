// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_MINEABLEPAGE_H
#define RAVEN_QT_MINEABLEPAGE_H

#include "assetpage.h"
#include "mineablebackend.h"

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** Mineable assets: schedules and their backlog, the registration of a new one, and the claims that paid this wallet. */
class MineablePage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_SCHEDULES,
        TAB_REGISTER,
        TAB_CLAIMS
    };

    explicit MineablePage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(MineableBackend* backend);
    void showTab(int index);

    /** Seconds until the confirmation can be accepted; 0 in tests */
    int confirmDelay;

    /** A time in days, months or years */
    static QString durationText(qint64 seconds);

Q_SIGNALS:
    /** Show what is known about an asset */
    void assetDetailsRequested(const QString& asset);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reload();
    void updateDetails();
    void updateForm();
    void registerClicked();
    void prepared(const MineableTerms& terms, qint64 fee, const QString& error);
    void registered(const MineableTerms& terms, const QString& txid, const QString& error);

private:
    MineableBackend* backend;
    QList<MineableEntry> entries;
    QList<MineableClaim> claims;
    std::shared_ptr<void> unlocked;

    AssetListModel* scheduleModel;
    AssetListProxy* scheduleProxy;
    QLineEdit* scheduleText;
    AssetTableView* scheduleView;
    QLabel* scheduleHelp;
    QLabel* scheduleDetails;
    QLabel* scheduleWarning;
    QPushButton* buttonDetails;

    QComboBox* formName;
    QLineEdit* formTotal;
    QLineEdit* formPayout;
    QSpinBox* formInterval;
    QSpinBox* formUnits;
    QLineEdit* formFund;
    QLineEdit* formHash;
    QLabel* formRun;
    QLabel* formText;
    QLabel* formWarning;
    QPushButton* buttonRegister;

    AssetListModel* claimModel;
    AssetListProxy* claimProxy;
    AssetTableView* claimView;
    QLabel* claimHelp;

    QWidget* createSchedules();
    QWidget* createRegister();
    QWidget* createClaims();
    int selectedEntry() const;
    MineableTerms formTerms(QString& problem) const;
    QList<QPair<QString, QString> > runRows(const MineableTerms& terms, const MineableTestRun& run) const;
};

#endif // RAVEN_QT_MINEABLEPAGE_H
