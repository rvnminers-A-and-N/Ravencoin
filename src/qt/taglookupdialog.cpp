// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "taglookupdialog.h"

#include "assetwidgets.h"
#include "assetworker.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

CoreTagBackend::CoreTagBackend(const CoreCaller& caller) : call(caller)
{
}

bool CoreTagBackend::list(const char* method, const QString& arg, QStringList& out, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    params.push_back(arg.toStdString());
    if (!call(method, params, reply, error))
        return false;
    out.clear();
    for (size_t i = 0; i < reply.size(); i++) {
        if (reply[i].isStr())
            out << QString::fromStdString(reply[i].get_str());
    }
    out.sort();
    return true;
}

bool CoreTagBackend::check(const char* method, const QStringList& args, bool& fResult, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    for (const QString& arg : args)
        params.push_back(arg.toStdString());
    if (!call(method, params, reply, error))
        return false;
    if (!reply.isBool()) {
        error = QObject::tr("Unexpected answer from %1").arg(method);
        return false;
    }
    fResult = reply.get_bool();
    return true;
}

bool CoreTagBackend::addressesForTag(const QString& tag, QStringList& addresses, QString& error)
{
    return list("listaddressesfortag", tag, addresses, error);
}

bool CoreTagBackend::tagsForAddress(const QString& address, QStringList& tags, QString& error)
{
    return list("listtagsforaddress", address, tags, error);
}

bool CoreTagBackend::hasTag(const QString& address, const QString& tag, bool& fHas, QString& error)
{
    return check("checkaddresstag", QStringList() << address << tag, fHas, error);
}

bool CoreTagBackend::isFrozen(const QString& address, const QString& restricted, bool& fFrozen, QString& error)
{
    return check("checkaddressrestriction", QStringList() << address << restricted, fFrozen, error);
}

bool CoreTagBackend::isGloballyFrozen(const QString& restricted, bool& fFrozen, QString& error)
{
    return check("checkglobalrestriction", QStringList() << restricted, fFrozen, error);
}

TagLookupDialog::TagLookupDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("tagLookupDialog");
    setWindowTitle(tr("Tags and freezes"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("tagLookupIntro", this);
    intro->setText(tr("Restricted assets ($NAME) can only be sent to addresses with the right tags (#NAME), and their issuer can freeze "
                      "them at an address or everywhere. Enter a tag to see which addresses have it, an address to see its tags, both "
                      "to check one address, or a restricted asset to see whether it is frozen for everyone."));
    layout->addWidget(intro);
    QFormLayout* form = new QFormLayout();
    address = line("tagLookupAddress", tr("Any address"), this);
    addRow(form, tr("&Address:"), address);
    asset = line("tagLookupAsset", tr("#TAG or $RESTRICTED"), this);
    addRow(form, tr("&Tag or restricted asset:"), asset);
    layout->addLayout(form);
    hint = text("tagLookupHint", this);
    layout->addWidget(hint);
    result = text("tagLookupResult", this);
    layout->addWidget(result);
    list = new QPlainTextEdit(this);
    list->setObjectName("tagLookupList");
    list->setReadOnly(true);
    list->setFont(GUIUtil::fixedPitchFont());
    list->setAccessibleName(tr("Addresses or tags found"));
    list->setVisible(false);
    layout->addWidget(list, 1);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonLookUp = button("buttonTagLookUp", tr("&Look up"), tr("Ask the chain"), this);
    QPushButton* close = button("buttonCloseTagLookup", tr("Close"), tr("Close this window"), this);
    buttonLookUp->setDefault(true);
    buttons->addStretch();
    buttons->addWidget(buttonLookUp);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(address, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(asset, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(buttonLookUp, SIGNAL(clicked()), this, SLOT(lookUp()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    Q_UNUSED(platformStyle);
    resize(620, 460);
    inputChanged();
}

void TagLookupDialog::setBackend(TagBackend* _backend)
{
    backend = _backend;
    inputChanged();
}

bool TagLookupDialog::isWorking() const
{
    return worker->isWorking();
}

TagLookupDialog::Query TagLookupDialog::queryFor(const QString& address, const QString& asset, QString& error)
{
    const QString a = address.trimmed(), n = asset.trimmed();
    if (!n.isEmpty() && !n.startsWith('#') && !n.startsWith('$')) {
        error = tr("A tag starts with # and a restricted asset with $.");
        return None;
    }
    if (a.isEmpty() && n.isEmpty())
        return None;
    if (n.isEmpty())
        return TagsForAddress;
    if (a.isEmpty())
        return n.startsWith('#') ? AddressesForTag : CheckGlobalFreeze;
    return n.startsWith('#') ? CheckTag : CheckFreeze;
}

void TagLookupDialog::inputChanged()
{
    QString error;
    const Query query = queryFor(address->text(), asset->text(), error);
    static const char* hints[] = {
        "",
        QT_TR_NOOP("Lists the addresses that have this tag."),
        QT_TR_NOOP("Lists the tags of this address."),
        QT_TR_NOOP("Says whether this address has the tag."),
        QT_TR_NOOP("Says whether the asset is frozen at this address."),
        QT_TR_NOOP("Says whether the asset is frozen for everyone.")};
    if (!error.isEmpty()) {
        hint->setText(error);
        hint->setStyleSheet(STRING_LABEL_COLOR_WARNING);
    } else {
        hint->setText(tr(hints[query]));
        hint->setStyleSheet(QString());
    }
    buttonLookUp->setEnabled(backend && !worker->isWorking() && query != None);
}

void TagLookupDialog::lookUp()
{
    QString error;
    const Query query = queryFor(address->text(), asset->text(), error);
    if (!backend || worker->isWorking() || query == None)
        return;
    const QString a = address->text().trimmed(), n = asset->text().trimmed().toUpper();
    TagBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(tr("Looking..."));
    list->clear();
    list->setVisible(false);
    worker->start([b, a, n, query, this]() -> AssetWorker::Result {
        QStringList items;
        QString error, text;
        bool fYes = false, fOk = false;
        switch (query) {
        case AddressesForTag:
            fOk = b->addressesForTag(n, items, error);
            text = items.isEmpty() ? tr("No address has %1.").arg(n) : tr("%n address(es) have %1:", "", items.size()).arg(n);
            break;
        case TagsForAddress:
            fOk = b->tagsForAddress(a, items, error);
            text = items.isEmpty() ? tr("%1 has no tags.").arg(a) : tr("%1 has %n tag(s):", "", items.size()).arg(a);
            break;
        case CheckTag:
            fOk = b->hasTag(a, n, fYes, error);
            text = fYes ? tr("%1 has the tag %2.").arg(a, n) : tr("%1 does not have the tag %2.").arg(a, n);
            break;
        case CheckFreeze:
            fOk = b->isFrozen(a, n, fYes, error);
            text = fYes ? tr("%1 is frozen at %2: it can't be sent from there.").arg(n, a) : tr("%1 is not frozen at %2.").arg(n, a);
            break;
        case CheckGlobalFreeze:
            fOk = b->isGloballyFrozen(n, fYes, error);
            text = fYes ? tr("%1 is frozen for everyone: nobody can send it.").arg(n) : tr("%1 is not frozen for everyone.").arg(n);
            break;
        case None:
            break;
        }
        return [this, fOk, items, error, text]() {
            if (!fOk) {
                result->setText(tr("No answer: %1").arg(error));
                result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
            } else {
                result->setText(text);
                list->setPlainText(items.join("\n"));
                list->setVisible(!items.isEmpty());
            }
            inputChanged();
        };
    });
    inputChanged();
}
