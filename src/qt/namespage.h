// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_NAMESPAGE_H
#define RAVEN_QT_NAMESPAGE_H

#include "assetpage.h"
#include "namesbackend.h"

#include <QPointer>

class AssetListModel;
class AssetListProxy;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
QT_END_NAMESPACE

/** Names (phase 1): the names of this wallet with where they point, setting a record, passing a name on, looking a name up and
 *  registering one. The send pages accept names too (NameLookup). */
class NamesPage : public AssetPage
{
    Q_OBJECT

public:
    enum Tab {
        TAB_MINE,
        TAB_LOOKUP,
        TAB_REGISTER
    };

    static const int OTHER_CHAINS = 3;  //!< rows for addresses on other chains in the record form

    explicit NamesPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(NamesBackend* backend);
    void showTab(int index);
    /** Select a name of the list (tests and links) */
    bool selectName(const QString& name);

    /** Seconds until the confirmation can be accepted; 0 in tests */
    int confirmDelay;

Q_SIGNALS:
    void assetDetailsRequested(const QString& asset);
    /** A payment request (link, QR code) for the name */
    void paymentRequestRequested(const QString& name);

private Q_SLOTS:
    void reload();
    void updateDetails();
    void updateRecordForm();
    void updateTransferForm();
    void updateRegisterForm();
    void lookupClicked();
    void resolved(const QString& text, const NameInfo& info, const QString& error);
    void saveRecordClicked();
    void transferClicked();
    void registerClicked();
    void newRecordAddressClicked();
    void done(const QString& action, const QString& name, const QString& txid, const QString& error);

private:
    QPointer<NamesBackend> backend;
    QList<NameInfo> names;
    std::shared_ptr<void> unlocked;

    AssetListModel* model;
    AssetListProxy* proxy;
    AssetTableView* view;
    QLabel* details;
    QLabel* detailsWarning;
    QPushButton* buttonCopy;
    QPushButton* buttonDetails;
    QPushButton* buttonRequest;

    QGroupBox* recordBox;
    QLineEdit* recordAddress;
    QPushButton* buttonNewAddress;
    QLineEdit* recordChain[OTHER_CHAINS];
    QLineEdit* recordOther[OTHER_CHAINS];
    QLineEdit* recordHash;
    QLabel* recordSize;
    QLabel* recordWarning;
    QPushButton* buttonSaveRecord;

    QGroupBox* transferBox;
    QLineEdit* transferAddress;
    QCheckBox* transferAsset;
    QLabel* transferWarning;
    QPushButton* buttonTransfer;

    QLineEdit* lookupName;
    QPushButton* buttonLookup;
    QLabel* lookupResult;
    QLabel* lookupWarning;
    QString lookupAsked;

    QLineEdit* registerName;
    QLineEdit* registerAddress;
    QLabel* registerInfo;
    QLabel* registerWarning;
    QPushButton* buttonRegister;
    QString registerAsked;      //!< what the availability check was for
    QString registerState;      //!< "free", "taken", "bad" or "" while it is checked
    QStringList registerLookAlikes;

    QWidget* createMine();
    QWidget* createLookup();
    QWidget* createRegister();
    int selectedName() const;
    NameRecordDraft recordDraft() const;
    QString canonicalRegisterName() const;
    QString detailsHtml(const NameInfo& info) const;
};

#endif // RAVEN_QT_NAMESPAGE_H
