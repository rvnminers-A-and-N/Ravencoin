// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_WATCHONLYDIALOG_H
#define RAVEN_QT_WATCHONLYDIALOG_H

#include "addresslistbackend.h"
#include "corepsbtbackend.h"

#include <QDialog>

#include <functional>

class AssetWorker;
class PlatformStyle;
class WalletAddressFilter;
class WalletAddressModel;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableView;
QT_END_NAMESPACE

/** An extended public key (xpub) that is watched: its receiving (m/0/i) and change (m/1/i) addresses */
struct XpubWatch
{
    QString xpub;
    QString label;
    int gap = 20;           //!< unused addresses kept ahead of the last used one, on each chain
    int receive = 0;        //!< receiving addresses imported
    int change = 0;         //!< change addresses imported
    int usedReceive = 0;    //!< receiving addresses up to the last used one
    int usedChange = 0;

    QString toSetting() const;
    static bool fromSetting(const QString& text, XpubWatch& watch);
};

/** What the watch-only dialog needs: importing and removing; the list comes from the address list. */
class WatchOnlyBackend : public AddressListBackend
{
public:
    /** An address, a public key (hex) or a script (hex). Rescanning can take long: called from a worker. */
    virtual bool importWatch(const QString& what, const QString& label, bool fRescan, QString& error) = 0;
    virtual bool removeWatch(const QString& address, QString& error) = 0;
    virtual bool isAddress(const QString& text) const = 0;
    virtual bool isXpub(const QString& text) const { return false; }
    /**
     * Import the addresses of an xpub, gap addresses past the last used one on each chain, and look for their payments
     * (fRescan) until no more are used. watch says how many are imported already; it is updated. Called from a worker.
     */
    virtual bool watchXpub(XpubWatch& watch, bool fRescan, QString& error)
    {
        error = QObject::tr("This wallet can't watch an xpub");
        return false;
    }
};

/** importaddress, importpubkey and removewatchonly through the RPC interface; the addresses from the wallet */
class CoreWatchOnlyBackend : public WatchOnlyBackend
{
public:
    CoreWatchOnlyBackend(AddressListBackend* addresses, const CoreCaller& caller);
    QList<WalletAddressEntry> addresses() override;
    bool setLabel(const QString& address, const QString& label, QString& error) override;
    bool importWatch(const QString& what, const QString& label, bool fRescan, QString& error) override;
    bool removeWatch(const QString& address, QString& error) override;
    bool isAddress(const QString& text) const override;
    bool isXpub(const QString& text) const override;
    bool watchXpub(XpubWatch& watch, bool fRescan, QString& error) override;

    /** Addresses from to to-1 of a chain of an xpub (0 receiving, 1 change) with their public keys (hex); empty if it isn't one */
    static QStringList deriveAddresses(const QString& xpub, int chain, int from, int to, QStringList* pubkeys = nullptr);
    /** importmulti requests for those addresses, watch-only, with their keys; change addresses without a label */
    static UniValue importRequests(const QStringList& addresses, const QStringList& pubkeys, bool fChange, const QString& label);

    /** The RPC and its arguments for what was typed */
    static UniValue importCall(const QString& what, const QString& label, bool fRescan, bool fAddress, std::string& method);

private:
    AddressListBackend* list;
    CoreCaller call;
};

/**
 * Addresses this wallet watches without having their keys: import one (address, public key or script) or the addresses of an
 * xpub with a gap limit, see what each holds in coins and assets, remove one. Electrum's watch-only wallets.
 */
class WatchOnlyDialog : public QDialog
{
    Q_OBJECT

public:
    WatchOnlyDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    /** The backend stays with the caller */
    void setBackend(WatchOnlyBackend* backend);
    void setCoinFormatter(const std::function<QString(qint64)>& formatter);
    /** Where the watched xpubs of this wallet are kept (QSettings group); none: they aren't kept */
    void setSettingsGroup(const QString& group);
    QList<XpubWatch> savedXpubs() const;
    bool isWorking() const;
    QTableView* view() const { return table; }

public Q_SLOTS:
    void refresh();
    void importClicked();
    void removeClicked();
    void extendClicked();

private Q_SLOTS:
    void inputChanged();

private:
    QString selectedAddress() const;
    void saveXpub(const XpubWatch& watch);
    void showXpubs();
    void runXpubs(const QList<XpubWatch>& watches, bool fRescan);

    WatchOnlyBackend* backend = nullptr;
    AssetWorker* worker;
    std::function<QString(qint64)> coinFormatter;
    WalletAddressModel* model;
    WalletAddressFilter* proxy;
    QLineEdit* input;
    QLineEdit* label;
    QCheckBox* rescan;
    QSpinBox* gap;
    QLabel* xpubs;
    QPushButton* buttonExtend;
    QString settingsGroup;
    QPushButton* buttonImport;
    QPushButton* buttonRemove;
    QTableView* table;
    QLabel* totals;
    QLabel* result;
};

#endif // RAVEN_QT_WATCHONLYDIALOG_H
