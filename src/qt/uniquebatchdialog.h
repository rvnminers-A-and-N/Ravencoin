// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_UNIQUEBATCHDIALOG_H
#define RAVEN_QT_UNIQUEBATCHDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QList>
#include <QStringList>

#include <functional>

class AssetWorker;
class PlatformStyle;
class UniValue;

QT_BEGIN_NAMESPACE
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
QT_END_NAMESPACE

/** One unique asset to issue: ROOT#tag, with an optional IPFS hash or txid */
struct UniqueTag
{
    QString tag;
    QString ipfs;
};

class UniqueBatchBackend
{
public:
    virtual ~UniqueBatchBackend() {}
    /** The assets whose owner token this wallet holds, which can have unique assets (roots and sub-assets) */
    virtual bool ownedRoots(QStringList& roots, QString& error) = 0;
    /** The burn for one unique asset */
    virtual qint64 burnPerAsset() = 0;
    /** An error for a tag that can't be used under the root, empty if it can */
    virtual QString checkTag(const QString& root, const QString& tag) = 0;
    virtual bool issue(const QString& root, const QList<UniqueTag>& tags, const QString& address, QString& txid, QString& error) = 0;
};

/** listmyassets, IsAssetNameValid/IsUniqueTagValid and issueunique with all tags in one transaction */
class CoreUniqueBatchBackend : public UniqueBatchBackend
{
public:
    explicit CoreUniqueBatchBackend(const CoreCaller& caller);
    bool ownedRoots(QStringList& roots, QString& error) override;
    qint64 burnPerAsset() override;
    QString checkTag(const QString& root, const QString& tag) override;
    bool issue(const QString& root, const QList<UniqueTag>& tags, const QString& address, QString& txid, QString& error) override;
    static UniValue params(const QString& root, const QList<UniqueTag>& tags, const QString& address);

private:
    CoreCaller call;
};

/**
 * Issue several unique assets (ROOT#tag) of one root in one transaction, as issueunique can: one tag a line, optionally followed by
 * an IPFS hash. Shows the burn for all of them before asking.
 */
class UniqueBatchDialog : public QDialog
{
    Q_OBJECT

public:
    UniqueBatchDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(UniqueBatchBackend* backend);
    void setCoinFormatter(const std::function<QString(qint64)>& formatter) { coinFormatter = formatter; }
    bool isWorking() const;
    /** The tags of the text, one a line ("tag" or "tag hash"); an error for a duplicate, a bad tag or hashes for only some */
    static bool parseTags(const QString& text, QList<UniqueTag>& tags, QString& error);

public Q_SLOTS:
    void inputChanged();
    void issueClicked();

private:
    bool currentTags(QList<UniqueTag>& tags, QString& error) const;
    QString coins(qint64 amount) const;

    UniqueBatchBackend* backend = nullptr;
    AssetWorker* worker;
    std::function<QString(qint64)> coinFormatter;
    QComboBox* root;
    QPlainTextEdit* tagsEdit;
    QLineEdit* address;
    QLabel* summary;
    QLabel* result;
    QPushButton* buttonIssue;
};

#endif // RAVEN_QT_UNIQUEBATCHDIALOG_H
