// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TAGLOOKUPDIALOG_H
#define RAVEN_QT_TAGLOOKUPDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QStringList>

class AssetWorker;
class PlatformStyle;

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
QT_END_NAMESPACE

/** The tags (qualifiers, #NAME) and freezes of restricted assets ($NAME) that the chain keeps */
class TagBackend
{
public:
    virtual ~TagBackend() {}
    virtual bool addressesForTag(const QString& tag, QStringList& addresses, QString& error) = 0;
    virtual bool tagsForAddress(const QString& address, QStringList& tags, QString& error) = 0;
    virtual bool hasTag(const QString& address, const QString& tag, bool& fHas, QString& error) = 0;
    virtual bool isFrozen(const QString& address, const QString& restricted, bool& fFrozen, QString& error) = 0;
    virtual bool isGloballyFrozen(const QString& restricted, bool& fFrozen, QString& error) = 0;
};

/** listaddressesfortag, listtagsforaddress, checkaddresstag, checkaddressrestriction, checkglobalrestriction */
class CoreTagBackend : public TagBackend
{
public:
    explicit CoreTagBackend(const CoreCaller& caller);
    bool addressesForTag(const QString& tag, QStringList& addresses, QString& error) override;
    bool tagsForAddress(const QString& address, QStringList& tags, QString& error) override;
    bool hasTag(const QString& address, const QString& tag, bool& fHas, QString& error) override;
    bool isFrozen(const QString& address, const QString& restricted, bool& fFrozen, QString& error) override;
    bool isGloballyFrozen(const QString& restricted, bool& fFrozen, QString& error) override;

private:
    bool list(const char* method, const QString& arg, QStringList& out, QString& error);
    bool check(const char* method, const QStringList& args, bool& fResult, QString& error);
    CoreCaller call;
};

/**
 * Look up tags and freezes: a tag alone lists the addresses that have it, an address alone lists its tags, both say whether the
 * address has the tag or is frozen for the restricted asset, and a restricted asset alone says whether it is frozen for everyone.
 */
class TagLookupDialog : public QDialog
{
    Q_OBJECT

public:
    enum Query { None, AddressesForTag, TagsForAddress, CheckTag, CheckFreeze, CheckGlobalFreeze };

    TagLookupDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(TagBackend* backend);
    bool isWorking() const;
    /** What the fields ask for; an error for a name that is neither a tag nor a restricted asset */
    static Query queryFor(const QString& address, const QString& asset, QString& error);

public Q_SLOTS:
    void lookUp();
    void inputChanged();

private:
    TagBackend* backend = nullptr;
    AssetWorker* worker;
    QLineEdit* address;
    QLineEdit* asset;
    QLabel* hint;
    QLabel* result;
    QPlainTextEdit* list;
    QPushButton* buttonLookUp;
};

#endif // RAVEN_QT_TAGLOOKUPDIALOG_H
