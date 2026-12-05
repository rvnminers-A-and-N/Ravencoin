// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assettollfields.h"

#include "assetamount.h"
#include "assetwidgets.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

AssetTollFields::AssetTollFields(QWidget* parent) :
    QGroupBox(tr("Transfer toll"), parent)
{
    setObjectName("assetToll");
    setCheckable(true);
    setChecked(false);

    labelHelp = AssetWidgets::text("tollHelp", this);
    editAmount = AssetWidgets::line("tollAmountNew", QString(), this);
    editAddress = AssetWidgets::line("tollAddressNew", QString(), this);
    boxAmount = new QCheckBox(this);
    boxAmount->setObjectName("tollAmountMutable");
    boxAmount->setChecked(true);
    boxAddress = new QCheckBox(this);
    boxAddress->setObjectName("tollAddressMutable");
    boxAddress->setChecked(true);
    editBps = AssetWidgets::line("tollBpsNew", QString(), this);
    boxBps = new QCheckBox(this);
    boxBps->setObjectName("tollBpsMutable");
    boxBps->setChecked(true);
    setTexts();

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    QLabel* labelAmount = new QLabel(tr("Toll per unit:"), this);
    labelAmount->setBuddy(editAmount);
    QLabel* labelAddress = new QLabel(tr("Toll address:"), this);
    labelAddress->setBuddy(editAddress);
    form->addRow(labelAmount, editAmount);
    form->addRow(labelAddress, editAddress);
    labelBps = new QLabel(tr("Percentage toll (basis points):"), this);
    labelBps->setBuddy(editBps);
    form->addRow(labelBps, editBps);
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addWidget(labelHelp);
    layout->addLayout(form);
    layout->addWidget(boxAmount);
    layout->addWidget(boxAddress);
    layout->addWidget(boxBps);
    updatePercentage();

    connect(this, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
    connect(editAmount, SIGNAL(textChanged(QString)), this, SIGNAL(changed()));
    connect(editAddress, SIGNAL(textChanged(QString)), this, SIGNAL(changed()));
    connect(boxAmount, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
    connect(boxAddress, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
    connect(editBps, SIGNAL(textChanged(QString)), this, SIGNAL(changed()));
    connect(boxBps, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
}

void AssetTollFields::setPercentageAvailable(bool fAvailable)
{
    if (fPercentage == fAvailable)
        return;
    fPercentage = fAvailable;
    if (!fPercentage)
        editBps->clear();
    updatePercentage();
    Q_EMIT changed();
}

void AssetTollFields::updatePercentage()
{
    const bool fShow = fPercentage && !fChange;
    labelBps->setVisible(fShow);
    editBps->setVisible(fShow);
    boxBps->setVisible(fShow);
}

int AssetTollFields::bps() const
{
    if (!fPercentage || fChange || editBps->text().trimmed().isEmpty())
        return 0;
    bool fNumber = false;
    const int value = editBps->text().trimmed().toInt(&fNumber);
    return fNumber && value >= 1 && value <= 1000 ? value : -1;
}

bool AssetTollFields::isBpsMutable() const { return bps() > 0 && boxBps->isChecked(); }

void AssetTollFields::setTexts()
{
    if (!fChange) {
        setTitle(tr("Transfer toll"));
        labelHelp->setText(tr("Every transfer of the asset to a new holder then pays this many coins per unit to the toll address; units sent back to where they came from pay nothing. A toll is set now or never. Later it can only be lowered."));
        editAmount->setPlaceholderText(tr("Coins per unit, for example 0.1"));
        editAddress->setPlaceholderText(tr("Normal, script or token-controlled address that gets the tolls"));
        boxAmount->setText(tr("The toll can be lowered later"));
        boxAddress->setText(tr("The toll address can be changed later"));
        editBps->setPlaceholderText(tr("Optional: 1 to 1000 (100 = 1%) of what the seller receives, if more than the toll per unit"));
        boxBps->setText(tr("The percentage may be lowered later"));
        return;
    }
    setTitle(tr("Change the transfer toll"));
    QString help = tr("Every transfer now pays %1 per unit to %2.").arg(strCurrentFormatted, strCurrentAddress);
    help += " " + (fCurrentAmountMutable ? tr("The toll can be lowered, never raised; 0 ends it for good.") : tr("The toll amount is fixed."));
    help += " " + (fCurrentAddressMutable ? tr("The toll address can change.") : tr("The toll address is fixed."));
    labelHelp->setText(help);
    editAmount->setPlaceholderText(fCurrentAmountMutable ? tr("New toll per unit, not more than now; empty: unchanged") : tr("Fixed"));
    editAddress->setPlaceholderText(fCurrentAddressMutable ? tr("New toll address; empty: unchanged") : tr("Fixed"));
    boxAmount->setText(tr("The toll can still be lowered later"));
    boxAddress->setText(tr("The toll address can still be changed later"));
}

void AssetTollFields::clear()
{
    // Not with blocked signals: QGroupBox disables its fields through its own toggled() signal
    const bool fWasChecked = isChecked();
    {
        const bool fBlocked = blockSignals(true);
        editAmount->clear();
        editAddress->clear();
        boxAmount->setChecked(fChange ? fCurrentAmountMutable : true);
        boxAddress->setChecked(fChange ? fCurrentAddressMutable : true);
        editBps->clear();
        boxBps->setChecked(true);
        blockSignals(fBlocked);
    }
    setChecked(false);
    if (!fWasChecked)
        Q_EMIT changed();
}

void AssetTollFields::setRecord(qint64 amount, const QString& address, bool fAmountMutable, bool fAddressMutable, const QString& formatted)
{
    fChange = true;
    nCurrent = amount;
    strCurrentAddress = address;
    fCurrentAmountMutable = fAmountMutable;
    fCurrentAddressMutable = fAddressMutable;
    strCurrentFormatted = formatted;
    editAmount->setEnabled(fAmountMutable);
    editAddress->setEnabled(fAddressMutable);
    boxAmount->setEnabled(fAmountMutable);
    boxAddress->setEnabled(fAddressMutable);
    setTexts();
    updatePercentage();
    setChecked(true); // clear() then disables the fields, a right given up stays disabled
    clear();
}

void AssetTollFields::setNew()
{
    fChange = false;
    for (QWidget* w : std::initializer_list<QWidget*>{editAmount, editAddress, boxAmount, boxAddress, editBps, boxBps})
        w->setEnabled(true);
    setTexts();
    updatePercentage();
    setChecked(true);
    clear();
}

bool AssetTollFields::isChanged() const
{
    if (!fChange || !isOn())
        return false;
    return !editAmount->text().trimmed().isEmpty() || !address().isEmpty() ||
           (fCurrentAmountMutable && !boxAmount->isChecked()) || (fCurrentAddressMutable && !boxAddress->isChecked());
}

qint64 AssetTollFields::amount() const
{
    qint64 value = -1;
    if (editAmount->text().trimmed().isEmpty())
        return -1;
    if (!AssetAmount::parse(editAmount->text().trimmed(), 8, value))
        return -1;
    return value;
}

QString AssetTollFields::address() const { return editAddress->text().trimmed(); }
bool AssetTollFields::isAmountMutable() const { return boxAmount->isChecked(); }
bool AssetTollFields::isAddressMutable() const { return boxAddress->isChecked(); }

QString AssetTollFields::problem(bool (*isValidAddress)(const QString&)) const
{
    if (!isOn())
        return QString();
    if (fChange) {
        if (!editAmount->text().trimmed().isEmpty() && amount() < 0)
            return tr("The new toll per unit is not an amount.");
        if (amount() > nCurrent)
            return tr("A toll can only be lowered: it is %1 now.").arg(strCurrentFormatted);
        if (!address().isEmpty() && !isValidAddress(address()))
            return tr("The toll address must be a normal, script or token-controlled address of this chain.");
        if (!isChanged())
            return tr("Enter a new toll or address, or give up a right, or switch the toll box off.");
        return QString();
    }
    if (amount() <= 0)
        return tr("Enter the toll per unit, more than 0.");
    if (address().isEmpty())
        return tr("Enter the toll address.");
    if (!isValidAddress(address()))
        return tr("The toll address must be a normal, script or token-controlled address of this chain.");
    if (bps() < 0)
        return tr("The percentage toll is 1 to 1000 basis points (0.01% to 10%), or empty for none.");
    return QString();
}

QStringList AssetTollFields::confirmLines(const QString& formatted) const
{
    QStringList lines;
    if (!isOn())
        return lines;
    if (fChange) {
        if (!isChanged())
            return lines;
        const qint64 nNew = amount();
        if (nNew == 0)
            lines << tr("<b>Toll:</b> ends for good; transfers will pay nothing, and no toll can be set again.");
        else if (nNew > 0)
            lines << tr("<b>Toll:</b> lowered from %1 to %2 per unit; it can never be raised again.").arg(strCurrentFormatted.toHtmlEscaped(), formatted.toHtmlEscaped());
        else
            lines << tr("<b>Toll:</b> stays %1 per unit.").arg(strCurrentFormatted.toHtmlEscaped());
        lines << tr("Toll address: %1").arg((address().isEmpty() ? strCurrentAddress : address()).toHtmlEscaped());
        if (fCurrentAmountMutable && !isAmountMutable())
            lines << tr("The toll amount becomes fixed for good. This right can't be had back.");
        if (fCurrentAddressMutable && !isAddressMutable())
            lines << tr("The toll address becomes fixed for good. This right can't be had back.");
        return lines;
    }
    lines << tr("<b>Toll:</b> every transfer pays %1 per unit to %2.").arg(formatted.toHtmlEscaped(), address().toHtmlEscaped());
    lines << (isAmountMutable() ? tr("The toll can be lowered later, never raised.") : tr("The toll amount can never change."));
    lines << (isAddressMutable() ? tr("The toll address can be changed later.") : tr("The toll address can never change."));
    if (bps() > 0) {
        lines << tr("Or %1% of the coins the seller receives in the same transaction, if that is more.").arg(QString::number(bps() / 100.0, 'f', 2));
        lines << (isBpsMutable() ? tr("The percentage can be lowered later, never raised.") : tr("The percentage can never change."));
    }
    return lines;
}
