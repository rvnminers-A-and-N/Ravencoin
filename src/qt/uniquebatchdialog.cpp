// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "uniquebatchdialog.h"

#include "assets/assets.h"
#include "assetwidgets.h"
#include "assetworker.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "psbtdialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

static const int MAX_UNIQUE_BATCH = 400;   // keeps the transaction well under the standard size

CoreUniqueBatchBackend::CoreUniqueBatchBackend(const CoreCaller& caller) : call(caller)
{
}

bool CoreUniqueBatchBackend::ownedRoots(QStringList& roots, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    params.push_back("*");     // a filter matches by prefix only; the owner tokens are picked below
    if (!call("listmyassets", params, reply, error))
        return false;
    roots.clear();
    if (reply.isObject()) {
        for (const std::string& name : reply.getKeys()) {
            if (name.empty() || name.back() != '!')
                continue;
            const std::string base = name.substr(0, name.size() - 1);
            AssetType type;
            if (IsAssetNameValid(base, type) && (type == AssetType::ROOT || type == AssetType::SUB))
                roots << QString::fromStdString(base);
        }
    }
    roots.sort();
    return true;
}

qint64 CoreUniqueBatchBackend::burnPerAsset()
{
    return GetBurnAmount(AssetType::UNIQUE);
}

QString CoreUniqueBatchBackend::checkTag(const QString& root, const QString& tag)
{
    if (!IsUniqueTagValid(tag.toStdString()))
        return QObject::tr("\"%1\" can't be a tag: letters, digits and @$%&*()[]{}_.?-:, up to the length of the name").arg(tag);
    std::string error;
    AssetType type;
    if (!IsAssetNameValid((root + "#" + tag).toStdString(), type, error))
        return QObject::tr("%1#%2: %3").arg(root, tag, QString::fromStdString(error));
    return QString();
}

UniValue CoreUniqueBatchBackend::params(const QString& root, const QList<UniqueTag>& tags, const QString& address)
{
    UniValue params(UniValue::VARR), names(UniValue::VARR), hashes(UniValue::VARR);
    bool fHashes = false;
    for (const UniqueTag& t : tags) {
        names.push_back(t.tag.toStdString());
        hashes.push_back(t.ipfs.toStdString());
        fHashes |= !t.ipfs.isEmpty();
    }
    params.push_back(root.toStdString());
    params.push_back(names);
    if (fHashes)
        params.push_back(hashes);
    else
        params.push_back(NullUniValue);
    params.push_back(address.trimmed().toStdString());
    return params;
}

bool CoreUniqueBatchBackend::issue(const QString& root, const QList<UniqueTag>& tags, const QString& address, QString& txid, QString& error)
{
    UniValue reply;
    if (!call("issueunique", params(root, tags, address), reply, error))
        return false;
    txid = reply.isArray() && reply.size() && reply[0].isStr() ? QString::fromStdString(reply[0].get_str()) : QString();
    return true;
}

UniqueBatchDialog::UniqueBatchDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("uniqueBatchDialog");
    setWindowTitle(tr("Issue several unique assets"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("uniqueBatchIntro", this);
    intro->setText(tr("Unique assets (ROOT#tag) are single, indivisible tokens, like tickets or serial numbers. Here many of one root "
                      "are issued in one transaction. Write one tag a line; an IPFS hash or a txid after a space attaches data to it "
                      "(then every tag needs one). Each unique asset burns a fee."));
    layout->addWidget(intro);
    QFormLayout* form = new QFormLayout();
    root = new QComboBox(this);
    root->setObjectName("uniqueBatchRoot");
    root->setToolTip(tr("The assets whose owner token this wallet holds"));
    addRow(form, tr("&Root asset:"), root);
    tagsEdit = new QPlainTextEdit(this);
    tagsEdit->setObjectName("uniqueBatchTags");
    tagsEdit->setFont(GUIUtil::fixedPitchFont());
    tagsEdit->setPlaceholderText(tr("SEAT-1\nSEAT-2 QmYwAPJzv5CZsnA625s3Xf2nemtYgPpHdWEz79ojWnPbdG"));
    tagsEdit->setTabChangesFocus(true);
    addRow(form, tr("&Tags:"), tagsEdit);
    address = line("uniqueBatchAddress", tr("A new address of this wallet"), this);
    addRow(form, tr("To &address:"), address);
    layout->addLayout(form, 1);
    summary = text("uniqueBatchSummary", this);
    layout->addWidget(summary);
    result = text("uniqueBatchResult", this);
    layout->addWidget(result);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonIssue = button("buttonIssueUniques", tr("&Issue"), tr("Issue all of them in one transaction"), this);
    QPushButton* close = button("buttonCloseUniqueBatch", tr("Close"), tr("Close this window"), this);
    if (platformStyle->getImagesOnButtons())
        buttonIssue->setIcon(platformStyle->SingleColorIcon(":/icons/send"));
    buttons->addStretch();
    buttons->addWidget(buttonIssue);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(root, SIGNAL(currentIndexChanged(int)), this, SLOT(inputChanged()));
    connect(tagsEdit, SIGNAL(textChanged()), this, SLOT(inputChanged()));
    connect(buttonIssue, SIGNAL(clicked()), this, SLOT(issueClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(620, 500);
    inputChanged();
}

void UniqueBatchDialog::setBackend(UniqueBatchBackend* _backend)
{
    backend = _backend;
    if (backend) {
        UniqueBatchBackend* b = backend;
        worker->start([b, this]() -> AssetWorker::Result {
            QStringList roots;
            QString error;
            const bool fOk = b->ownedRoots(roots, error);
            return [this, fOk, roots, error]() {
                root->clear();
                root->addItems(roots);
                if (!fOk)
                    result->setText(error);
                else if (roots.isEmpty())
                    result->setText(tr("This wallet holds no owner token of an asset, so it can't issue unique assets."));
                inputChanged();
            };
        });
    }
    inputChanged();
}

bool UniqueBatchDialog::isWorking() const
{
    return worker->isWorking();
}

QString UniqueBatchDialog::coins(qint64 amount) const
{
    return coinFormatter ? coinFormatter(amount) : PsbtDialog::formatAsset(amount);
}

bool UniqueBatchDialog::parseTags(const QString& text, QList<UniqueTag>& tags, QString& error)
{
    tags.clear();
    QSet<QString> seen;
    int nHashes = 0;
    for (const QString& rawLine : text.split('\n')) {
        const QStringList words = rawLine.simplified().split(' ', QString::SkipEmptyParts);
        if (words.isEmpty())
            continue;
        if (words.size() > 2) {
            error = tr("\"%1\": a tag and at most one hash a line.").arg(rawLine.trimmed());
            return false;
        }
        UniqueTag t;
        t.tag = words.at(0);
        t.ipfs = words.size() > 1 ? words.at(1) : QString();
        if (seen.contains(t.tag)) {
            error = tr("%1 is there twice.").arg(t.tag);
            return false;
        }
        seen.insert(t.tag);
        nHashes += !t.ipfs.isEmpty();
        tags << t;
    }
    if (nHashes > 0 && nHashes < tags.size()) {
        error = tr("Give a hash for every tag or for none.");
        return false;
    }
    if (tags.size() > MAX_UNIQUE_BATCH) {
        error = tr("At most %1 in one transaction.").arg(MAX_UNIQUE_BATCH);
        return false;
    }
    return true;
}

bool UniqueBatchDialog::currentTags(QList<UniqueTag>& tags, QString& error) const
{
    if (!parseTags(tagsEdit->toPlainText(), tags, error))
        return false;
    if (backend && !root->currentText().isEmpty()) {
        for (const UniqueTag& t : tags) {
            error = backend->checkTag(root->currentText(), t.tag);
            if (!error.isEmpty())
                return false;
        }
    }
    return true;
}

void UniqueBatchDialog::inputChanged()
{
    QList<UniqueTag> tags;
    QString error;
    const bool fValid = currentTags(tags, error);
    if (!fValid) {
        summary->setText(error);
        summary->setStyleSheet(STRING_LABEL_COLOR_WARNING);
    } else if (tags.isEmpty() || !backend || root->currentText().isEmpty()) {
        summary->clear();
        summary->setStyleSheet(QString());
    } else {
        const qint64 burn = backend->burnPerAsset();
        summary->setText(tr("%n unique asset(s) of %1, burning %2 (%3 each) plus the fee.", "", tags.size())
                             .arg(root->currentText(), coins(burn * tags.size()), coins(burn)));
        summary->setStyleSheet(QString());
    }
    buttonIssue->setEnabled(backend && !worker->isWorking() && fValid && !tags.isEmpty() && !root->currentText().isEmpty());
}

void UniqueBatchDialog::issueClicked()
{
    QList<UniqueTag> tags;
    QString error;
    if (!backend || worker->isWorking() || !currentTags(tags, error) || tags.isEmpty() || root->currentText().isEmpty())
        return;
    const QString r = root->currentText(), a = address->text().trimmed();
    QStringList names;
    for (const UniqueTag& t : tags)
        names << r + "#" + t.tag;
    QMessageBox box(QMessageBox::Question, tr("Issue unique assets"), summary->text(), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("uniqueBatchQuestion");
    box.setInformativeText(names.mid(0, 20).join("\n") + (names.size() > 20 ? "\n..." : QString()));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    UniqueBatchBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(tr("Sending..."));
    worker->start([b, r, tags, a, this]() -> AssetWorker::Result {
        QString txid, error;
        const bool fOk = b->issue(r, tags, a, txid, error);
        return [this, fOk, txid, error]() {
            if (!fOk) {
                result->setText(tr("Not sent: %1").arg(error));
                result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
            } else {
                result->setText(tr("Sent: %1").arg(txid));
                tagsEdit->clear();
            }
            inputChanged();
        };
    });
    inputChanged();
}
