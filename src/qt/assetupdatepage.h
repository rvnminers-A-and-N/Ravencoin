// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETUPDATEPAGE_H
#define RAVEN_QT_ASSETUPDATEPAGE_H

#include "assetpage.h"
#include "assetupdatebackend.h"

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
QT_END_NAMESPACE

/** Metadata and the permanent file, burning and reminting of one asset. */
class AssetUpdatePage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_METADATA,
        TAB_BURN,
        TAB_REMINT,
        TAB_TOLL,
        TAB_CONSUME,
        TAB_RENEW
    };

    explicit AssetUpdatePage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(AssetUpdateBackend* backend);
    void showTab(int index);
    void showAsset(const QString& name);

    /** Seconds until the confirmation can be accepted; 0 in tests */
    int confirmDelay;

    /** What may still change, in words; nothing is said about an old fixed asset that wasn't promised */
    static QString metadataText(const AssetRecord& record);
    static QString remintText(const AssetRecord& record);
    /** The toll in words: what every transfer pays, and what may still change */
    static QString tollText(const AssetRecord& record, const QString& amount);
    /** assets_v3: consumption and expiry in words; empty if the asset has neither */
    static QString consumeText(const AssetRecord& record, const QString& consumed);
    static QString expiryText(const AssetRecord& record);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reload();
    void updateForms();
    void changeClicked();
    void prepared(const AssetChange& change, qint64 fee, const QString& error);
    void sent(const AssetChange& change, const QString& txid, const QString& error);

private:
    AssetUpdateBackend* backend;
    AssetRecord record;
    QString recordError;
    std::shared_ptr<void> unlocked;

    QComboBox* nameBox;
    QLabel* recordText;
    QLabel* locksText;
    QList<AssetLock> recordLocks;
    QList<AssetConsumption> recordConsumptions;
    QString consumptionsError;

    QLabel* metadataState;
    QLineEdit* metadataHash;
    QLineEdit* permanentHash;
    QCheckBox* fixMetadata;
    QCheckBox* fixRemint;

    QLabel* burnState;
    QLineEdit* burnAmount;

    QLabel* remintState;
    QLineEdit* remintAmount;
    QLineEdit* remintTo;
    QCheckBox* remintLast;
    QLabel* tollState;
    QLineEdit* tollAmount;
    QLineEdit* tollAddress;
    QCheckBox* fixTollAmount;
    QCheckBox* fixTollAddress;
    QLineEdit* tollBps;
    QCheckBox* fixTollBps;

    QLabel* consumeState;
    QLineEdit* consumeAmount;
    QLineEdit* consumeMemo;
    QLabel* consumeHistory;

    QLabel* renewState;
    QLineEdit* renewBlocks;
    QLineEdit* renewTo;

    /** One per tab */
    QLabel* problemText[6];
    QLabel* warningText[6];
    QPushButton* buttons[6];

    QWidget* createMetadata();
    QWidget* createBurn();
    QWidget* createRemint();
    QWidget* createToll();
    QWidget* createConsume();
    QWidget* createRenew();
    static int tabOf(AssetChange::Operation operation);
    void addFooter(int tab, const QString& name, const QString& text, const QString& tip, QWidget* page, QLayout* layout);
    AssetChange formChange(int tab, QString& problem, QStringList& warnings) const;
    QString amountText(qint64 amount) const;
};

#endif // RAVEN_QT_ASSETUPDATEPAGE_H
