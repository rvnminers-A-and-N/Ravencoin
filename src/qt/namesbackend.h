// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_NAMESBACKEND_H
#define RAVEN_QT_NAMESBACKEND_H

#include <QList>
#include <QMetaType>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** Where a name points, as resolvename says (names phase 1, docs/proposals/names.md). */
struct NameInfo
{
    QString name;               //!< canonical, e.g. ALICE.RVN
    QString ownerToken;
    QString address;            //!< where it points
    QString holder;             //!< address holding the owner token
    QString source;             //!< "owner" or "record"
    QString recordStatus;       //!< none, valid, ignored_..., unverifiable, unknown_needs_addressindex
    QString recordDetail;
    bool fRecord = false;       //!< a record counts
    QString recordAddress;
    QMap<QString, QString> recordOther;  //!< CHAIN -> address on that chain
    QString recordHash;         //!< IPFS hash or txid of a longer record
    int confirmations = -1;     //!< of the owner-token output, -1 if not known
    bool fPendingMove = false;
    bool fMine = false;
    QStringList confusables;    //!< registered names that look alike
    QStringList warnings;

    bool fromRecord() const { return source == "record"; }
};

/** A record to set; empty fields are left out. */
struct NameRecordDraft
{
    QString address;
    QMap<QString, QString> other;
    QString hash;
};

/** What the names page and the send pages need from the core and the wallet. */
class NamesBackend : public QObject
{
    Q_OBJECT

public:
    explicit NamesBackend(QObject* parent = nullptr) : QObject(parent) {}

    /** ".RVN" or ".EVR" */
    virtual QString suffix() const = 0;
    /** The names whose owner token this wallet holds, as read last; namesChanged tells when there is something new */
    virtual QList<NameInfo> myNames() const = 0;
    /** Labels of the address book that are names (names this wallet sent to before) */
    virtual QStringList knownNames() const = 0;

    /** Resolves now (takes the node's lock: from a worker, or for the last check before sending) */
    virtual bool resolveNow(const QString& text, NameInfo& info, QString& error) const = 0;
    /** Resolves in the background; resolved() tells the result. A newer request replaces an older one. */
    virtual void startResolve(const QString& text) = 0;

    /** Whether a name can be registered: false and the reason if it is no name; fFree false if it exists. lookAlikes: registered
     *  names that look like it. Canonical form in `canonical`. */
    virtual bool checkAvailable(const QString& name, QString& canonical, bool& fFree, QStringList& lookAlikes, QString& error) const = 0;
    /** Coins burned to register this name (root or sub), 0 if it is no name */
    virtual qint64 registerCost(const QString& name) const = 0;
    /** Bytes the record takes, or -1 and the reason */
    virtual int recordSize(const NameRecordDraft& record, QString& error) const = 0;
    virtual bool isAddress(const QString& text) const = 0;
    /** A new receiving address of this wallet, for the holder or the record */
    virtual QString newAddress() = 0;

    /** Work in the background, one at a time; false if there is work already. done() tells the result. */
    virtual bool startRegister(const QString& name, const QString& toAddress) = 0;
    virtual bool startSetRecord(const QString& name, const NameRecordDraft& record) = 0;
    /** Sends the owner token (and the name asset, if this wallet holds it and withAsset) */
    virtual bool startTransfer(const QString& name, const QString& toAddress, bool withAsset) = 0;
    virtual bool isWorking() const = 0;

    virtual std::shared_ptr<void> unlockWallet() = 0;
    virtual QString formatCoins(qint64 amount) const = 0;

public Q_SLOTS:
    virtual void refresh() = 0;

Q_SIGNALS:
    void namesChanged();
    void resolved(const QString& text, const NameInfo& info, const QString& error);
    /** action: "register", "record" or "transfer"; error is empty on success */
    void done(const QString& action, const QString& name, const QString& txid, const QString& error);
};

Q_DECLARE_METATYPE(NameInfo)

#endif // RAVEN_QT_NAMESBACKEND_H
