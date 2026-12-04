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
    labelHelp->setText(tr("Every transfer of the asset to a new holder then pays this many coins per unit to the toll address; units sent back to where they came from pay nothing. A toll is set now or never. Later it can only be lowered."));
    editAmount = AssetWidgets::line("tollAmountNew", tr("Coins per unit, for example 0.1"), this);
    editAddress = AssetWidgets::line("tollAddressNew", tr("Normal, script or token-controlled address that gets the tolls"), this);
    boxAmount = new QCheckBox(tr("The toll can be lowered later"), this);
    boxAmount->setObjectName("tollAmountMutable");
    boxAmount->setChecked(true);
    boxAddress = new QCheckBox(tr("The toll address can be changed later"), this);
    boxAddress->setObjectName("tollAddressMutable");
    boxAddress->setChecked(true);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    QLabel* labelAmount = new QLabel(tr("Toll per unit:"), this);
    labelAmount->setBuddy(editAmount);
    QLabel* labelAddress = new QLabel(tr("Toll address:"), this);
    labelAddress->setBuddy(editAddress);
    form->addRow(labelAmount, editAmount);
    form->addRow(labelAddress, editAddress);
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addWidget(labelHelp);
    layout->addLayout(form);
    layout->addWidget(boxAmount);
    layout->addWidget(boxAddress);

    connect(this, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
    connect(editAmount, SIGNAL(textChanged(QString)), this, SIGNAL(changed()));
    connect(editAddress, SIGNAL(textChanged(QString)), this, SIGNAL(changed()));
    connect(boxAmount, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
    connect(boxAddress, SIGNAL(toggled(bool)), this, SIGNAL(changed()));
}

void AssetTollFields::clear()
{
    const bool fBlocked = blockSignals(true);
    setChecked(false);
    editAmount->clear();
    editAddress->clear();
    boxAmount->setChecked(true);
    boxAddress->setChecked(true);
    blockSignals(fBlocked);
    Q_EMIT changed();
}

qint64 AssetTollFields::amount() const
{
    qint64 value = -1;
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
    if (amount() <= 0)
        return tr("Enter the toll per unit, more than 0.");
    if (address().isEmpty())
        return tr("Enter the toll address.");
    if (!isValidAddress(address()))
        return tr("The toll address must be a normal, script or token-controlled address of this chain.");
    return QString();
}

QStringList AssetTollFields::confirmLines(const QString& formatted) const
{
    QStringList lines;
    if (!isOn())
        return lines;
    lines << tr("<b>Toll:</b> every transfer pays %1 per unit to %2.").arg(formatted.toHtmlEscaped(), address().toHtmlEscaped());
    lines << (isAmountMutable() ? tr("The toll can be lowered later, never raised.") : tr("The toll amount can never change."));
    lines << (isAddressMutable() ? tr("The toll address can be changed later.") : tr("The toll address can never change."));
    return lines;
}
