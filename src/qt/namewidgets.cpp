// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "namewidgets.h"

#include "guiconstants.h"
#include "guiutil.h"
#include "qvalidatedlineedit.h"
#include "ravenaddressvalidator.h"

#include "assets/names.h"

#include <QGridLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <QTimer>

static const int LOOKUP_DELAY = 400; // milliseconds after the last key

NameOrAddressCheckValidator::NameOrAddressCheckValidator(QObject* parent) : QValidator(parent) {}

QValidator::State NameOrAddressCheckValidator::validate(QString& input, int& pos) const
{
    if (names::LooksLikeName(input.toStdString()))
        return QValidator::Acceptable;
    RavenAddressCheckValidator address(nullptr);
    return address.validate(input, pos);
}

static bool TriesToLookLikeName(const std::string& text)
{
    if (names::LooksLikeName(text))
        return true;
    int nForeign = 0;
    const std::string look = names::AsciiLookalike(text, nForeign);
    return !look.empty() && names::LooksLikeName(look);
}

NameLookup::NameLookup(QValidatedLineEdit* _field, QWidget* parent) :
    QObject(parent),
    delay(LOOKUP_DELAY),
    field(_field)
{
    // A name has dots, underscores and letters that base58 lacks: take the address filter off the typing, check on leaving
    field->setValidator(nullptr);
    field->setCheckValidator(new NameOrAddressCheckValidator(field));
    infoLabel = new QLabel(parent);
    infoLabel->setObjectName("nameLookupInfo");
    infoLabel->setWordWrap(true);
    infoLabel->setTextFormat(Qt::RichText);
    infoLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop); // right under the field even when the row is taller than the text
    infoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    infoLabel->setAccessibleName(tr("Where the name points"));
    infoLabel->hide();
    timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, SIGNAL(timeout()), this, SLOT(lookup()));
    connect(field, SIGNAL(textChanged(QString)), this, SLOT(textChanged()));
}

void NameLookup::setBackend(NamesBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend)
        connect(backend, SIGNAL(resolved(QString,NameInfo,QString)), this, SLOT(resolved(QString,NameInfo,QString)));
    textChanged();
}

void NameLookup::placeUnder(QGridLayout* grid, QLayout* payToRow)
{
    for (int i = 0; i < grid->count(); i++) {
        if (grid->itemAt(i)->layout() != payToRow)
            continue;
        int row, column, rowSpan, columnSpan;
        grid->getItemPosition(i, &row, &column, &rowSpan, &columnSpan);
        grid->takeAt(i);
        QVBoxLayout* box = new QVBoxLayout();
        box->setSpacing(2);
        box->setAlignment(Qt::AlignTop); // the field stays at the top of the row, the text right under it
        box->addLayout(payToRow);
        box->addWidget(infoLabel);
        grid->addLayout(box, row, column, rowSpan, columnSpan);
        // the row label ("Pay To") next to the field, not in the middle of a row that grew with the text
        for (int c = 0; c < column; c++) {
            if (QLayoutItem* item = grid->itemAtPosition(row, c)) {
                item->setAlignment(Qt::AlignRight | Qt::AlignTop);
                if (QLabel* label = qobject_cast<QLabel*>(item->widget())) {
                    label->setMinimumHeight(field->sizeHint().height());
                    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                }
            }
        }
        infoLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        return;
    }
}

QString NameLookup::address() const
{
    if (isName())
        return isResolved() ? nameInfo.address : QString();
    return field->text();
}

bool NameLookup::isName() const
{
    return TriesToLookLikeName(field->text().trimmed().toStdString());
}

bool NameLookup::isResolved() const
{
    return isName() && lookedUp == field->text().trimmed() && nameError.isEmpty() && !nameInfo.address.isEmpty();
}

void NameLookup::textChanged()
{
    timer->stop();
    if (!isName()) {
        lookedUp.clear();
        nameInfo = NameInfo();
        nameError.clear();
        infoLabel->clear();
        infoLabel->hide();
        return;
    }
    if (!backend) {
        infoLabel->setText(tr("Names can't be looked up here."));
        infoLabel->show();
        return;
    }
    infoLabel->setText(tr("Looking up the name..."));
    infoLabel->show();
    if (delay <= 0)
        lookup();
    else
        timer->start(delay);
}

void NameLookup::lookup()
{
    if (backend && isName())
        backend->startResolve(field->text().trimmed());
}

void NameLookup::resolved(const QString& text, const NameInfo& info, const QString& error)
{
    if (text != field->text().trimmed())
        return; // an older answer
    lookedUp = text;
    nameInfo = info;
    nameError = error;
    show();
}

void NameLookup::show()
{
    if (!nameError.isEmpty()) {
        infoLabel->setText(QString("<span style='color:%1;'>%2</span>").arg(COLOR_NEGATIVE.name(), GUIUtil::HtmlEscape(nameError)));
        field->setValid(false);
    } else {
        QString html = tr("%1 points to %2 (%3).").arg("<b>" + GUIUtil::HtmlEscape(nameInfo.name) + "</b>",
            "<span style='font-family: monospace;'>" + GUIUtil::HtmlEscape(nameInfo.address) + "</span>", GUIUtil::HtmlEscape(NameTexts::sourceText(nameInfo)));
        const QStringList warnings = NameTexts::warnings(nameInfo, backend ? backend->knownNames() : QStringList());
        for (const QString& w : warnings)
            html += QString("<br /><span style='color:%1;'>%2</span>").arg(COLOR_NEGATIVE.name(), w);
        infoLabel->setText(html);
        field->setValid(true);
    }
    infoLabel->show();
}

namespace NameTexts {

QString sourceText(const NameInfo& info)
{
    if (info.fromRecord())
        return QObject::tr("set by the record of the holder of %1").arg(info.ownerToken);
    return QObject::tr("the holder of %1").arg(info.ownerToken);
}

QString markDifferences(const QString& name, const QString& other)
{
    QString out;
    for (int i = 0; i < name.size(); i++) {
        const QString c = GUIUtil::HtmlEscape(QString(name[i]));
        if (i >= other.size() || other[i] != name[i])
            out += "<u><b>" + c + "</b></u>";
        else
            out += c;
    }
    return out;
}

QStringList warnings(const NameInfo& info, const QStringList& knownNames)
{
    QStringList list;
    for (const QString& known : knownNames) {
        if (names::AreConfusable(known.toStdString(), info.name.toStdString()))
            list << QObject::tr("You sent to %1 before. This is %2: they look alike but are different names.").arg(GUIUtil::HtmlEscape(known), markDifferences(info.name, known));
    }
    for (const QString& w : info.warnings)
        list << GUIUtil::HtmlEscape(w);
    return list;
}

QString confirmHtml(const NameInfo& info, const QStringList& knownNames)
{
    QString html = QObject::tr("%1, which points to %2").arg("<b>" + GUIUtil::HtmlEscape(info.name) + "</b>",
        "<span style='font-family: monospace;'>" + GUIUtil::HtmlEscape(info.address) + "</span>");
    html += "<br /><span style='font-size:small;'>" + GUIUtil::HtmlEscape(QObject::tr("Where this comes from: %1.").arg(sourceText(info))) + "</span>";
    for (const QString& w : warnings(info, knownNames))
        html += QString("<br /><span style='color:%1;'>%2</span>").arg(COLOR_NEGATIVE.name(), w);
    return html;
}

QString checkText()
{
    return QObject::tr("I checked the name and the address it points to");
}

}
