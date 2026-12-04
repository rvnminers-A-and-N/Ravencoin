// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_NAMEWIDGETS_H
#define RAVEN_QT_NAMEWIDGETS_H

#include "namesbackend.h"

#include <QObject>
#include <QPointer>
#include <QValidator>

class QValidatedLineEdit;

QT_BEGIN_NAMESPACE
class QGridLayout;
class QLabel;
class QLayout;
class QTimer;
class QWidget;
QT_END_NAMESPACE

/** Accepts addresses and names in a pay-to field (the address check alone would mark a name as wrong). */
class NameOrAddressCheckValidator : public QValidator
{
    Q_OBJECT

public:
    explicit NameOrAddressCheckValidator(QObject* parent);
    State validate(QString& input, int& pos) const override;
};

/**
 * Looks up what is typed into a pay-to field when it is a name, and shows under the field where it points, where that comes
 * from and every warning. The send pages ask it whether the field holds a name and whether its address is known.
 */
class NameLookup : public QObject
{
    Q_OBJECT

public:
    /** Makes the field accept names and puts the label under it (the caller places the label) */
    NameLookup(QValidatedLineEdit* field, QWidget* parent);

    void setBackend(NamesBackend* backend);
    QLabel* label() const { return infoLabel; }
    /** Puts the label under the row of the pay-to field in a form made by Designer */
    void placeUnder(QGridLayout* grid, QLayout* payToRow);
    /** What to send to: the address the name points to, or the text as it is when it is no name */
    QString address() const;

    /** The field holds a name (or text that tries to look like one) */
    bool isName() const;
    /** The name was looked up for exactly what the field holds now, and it points somewhere */
    bool isResolved() const;
    const NameInfo& info() const { return nameInfo; }
    QString error() const { return nameError; }
    /** Milliseconds to wait after typing; 0 in tests */
    int delay;

public Q_SLOTS:
    void textChanged();

private Q_SLOTS:
    void lookup();
    void resolved(const QString& text, const NameInfo& info, const QString& error);

private:
    QValidatedLineEdit* field;
    QPointer<NamesBackend> backend;
    QLabel* infoLabel;
    QTimer* timer;
    QString lookedUp;       //!< text the last answer is for
    NameInfo nameInfo;
    QString nameError;
    void show();
};

/** Texts that the names page, the send pages and the confirmations share. */
namespace NameTexts {

/** "the holder of ALICE.RVN!" or "its record" */
QString sourceText(const NameInfo& info);
/** Every warning of the lookup, plus names of the address book that look alike; empty if there are none */
QStringList warnings(const NameInfo& info, const QStringList& knownNames);
/** The name with the characters that differ from `other` marked (HTML) */
QString markDifferences(const QString& name, const QString& other);
/** Lines for a send confirmation: the name, the address in full and where it comes from, and the warnings (HTML) */
QString confirmHtml(const NameInfo& info, const QStringList& knownNames);
/** Text of the box that has to be ticked before sending to a name */
QString checkText();

}

#endif // RAVEN_QT_NAMEWIDGETS_H
