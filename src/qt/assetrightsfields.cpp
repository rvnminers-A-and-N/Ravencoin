// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetrightsfields.h"

#include "assetwidgets.h"
#include "guiutil.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

AssetRightsFields::AssetRightsFields(QWidget* parent) :
    QGroupBox(tr("Permanent file and separate rights"), parent),
    fNew(true)
{
    setObjectName("assetRights");
    setCheckable(true);
    setChecked(false);

    labelHelp = AssetWidgets::text("rightsHelp", this);
    editPermanent = AssetWidgets::line("rightsPermanent", tr("Optional: IPFS hash or transaction ID that can never be changed"), this);
    QLabel* labelPermanent = new QLabel(tr("Permanent hash:"), this);
    labelPermanent->setBuddy(editPermanent);
    boxMetadata = new QCheckBox(tr("The owner can change the metadata later"), this);
    boxMetadata->setObjectName("rightsMetadata");
    boxRemint = new QCheckBox(tr("The owner can mint burned units again"), this);
    boxRemint->setObjectName("rightsRemint");
    labelWarning = AssetWidgets::warning("rightsWarning", this);

    QHBoxLayout* line = new QHBoxLayout();
    line->addWidget(labelPermanent);
    line->addWidget(editPermanent, 1);
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addWidget(labelHelp);
    layout->addLayout(line);
    layout->addWidget(boxMetadata);
    layout->addWidget(boxRemint);
    layout->addWidget(labelWarning);

    connect(this, SIGNAL(toggled(bool)), this, SLOT(update()));
    connect(editPermanent, SIGNAL(textChanged(QString)), this, SLOT(update()));
    connect(boxMetadata, SIGNAL(toggled(bool)), this, SLOT(update()));
    connect(boxRemint, SIGNAL(toggled(bool)), this, SLOT(update()));
    setNew(true);
}

void AssetRightsFields::setNew(bool fSupply)
{
    fNew = true;
    record = AssetRecord();
    labelHelp->setText(tr("Without this, a reissuable asset lets its owner change the metadata and mint burned units again, and any other asset is final. With this, each right is given or not given. A right that is not given now can't be given later."));
    boxMetadata->setEnabled(true);
    boxRemint->setEnabled(true);
    boxRemint->setVisible(fSupply);
    if (!fSupply)
        boxRemint->setChecked(false);
    editPermanent->setEnabled(true);
    update();
}

void AssetRightsFields::setRecord(const AssetRecord& _record)
{
    fNew = false;
    record = _record;
    const bool fBlocked = blockSignals(true);
    labelHelp->setText(record.fRecordV2 ? tr("A right can be given up, but never had back.")
                                        : tr("Writes the rights of the owner down one by one. A right can be given up, but never had back. Afterwards the asset can only be changed in this form."));
    boxMetadata->setChecked(record.fMetadataMutable);
    boxMetadata->setEnabled(record.fMetadataMutable);
    boxRemint->setChecked(record.fRemintable);
    boxRemint->setEnabled(record.fRemintable);
    boxRemint->setVisible(record.fBurnable);
    editPermanent->setText(record.permanentHash);
    editPermanent->setEnabled(record.permanentHash.isEmpty());
    setChecked(record.fRecordV2);
    blockSignals(fBlocked);
    update();
}

void AssetRightsFields::clear()
{
    const bool fBlocked = blockSignals(true);
    record = AssetRecord();
    editPermanent->clear();
    editPermanent->setEnabled(true);
    boxMetadata->setChecked(false);
    boxRemint->setChecked(false);
    setChecked(false);
    blockSignals(fBlocked);
    update();
}

QString AssetRightsFields::permanentHash() const
{
    // What is there already isn't set again
    return isOn() && record.permanentHash.isEmpty() ? editPermanent->text().trimmed() : QString();
}

bool AssetRightsFields::isMetadataMutable() const
{
    return boxMetadata->isChecked();
}

bool AssetRightsFields::isRemintable() const
{
    return boxRemint->isChecked();
}

bool AssetRightsFields::isChanged() const
{
    return isOn() && (!permanentHash().isEmpty() || isMetadataMutable() != record.fMetadataMutable || isRemintable() != record.fRemintable);
}

QStringList AssetRightsFields::confirmLines() const
{
    QStringList lines;
    if (!isOn())
        return lines;
    if (!permanentHash().isEmpty())
        lines << GUIUtil::HtmlEscape(tr("Permanent hash: %1. It can never be changed or removed, by nobody.").arg(permanentHash()));
    if (fNew) {
        lines << GUIUtil::HtmlEscape(isMetadataMutable() ? tr("The owner can change the metadata until that right is given up.") : tr("The metadata can never be changed."));
        if (!boxRemint->isHidden())
            lines << GUIUtil::HtmlEscape(isRemintable() ? tr("The owner can mint burned units again, until that right is given up.") : tr("Burned units can never be minted again."));
    } else {
        if (record.fMetadataMutable && !isMetadataMutable())
            lines << GUIUtil::HtmlEscape(tr("The metadata can never be changed again. This right can't be had back."));
        if (record.fRemintable && !isRemintable())
            lines << GUIUtil::HtmlEscape(tr("Burned units can never be minted again. This right can't be had back."));
    }
    return lines;
}

void AssetRightsFields::update()
{
    // A record in the new form stays in it
    if (!fNew && record.fRecordV2 && !isChecked()) {
        const bool fBlocked = blockSignals(true);
        setChecked(true);
        blockSignals(fBlocked);
    }
    QStringList warnings;
    if (isChecked()) {
        if (record.permanentHash.isEmpty() && !editPermanent->text().trimmed().isEmpty())
            warnings << tr("The permanent hash can never be changed or removed, by nobody.");
        if (!fNew && record.fMetadataMutable && !isMetadataMutable())
            warnings << tr("The metadata can never be changed again.");
        if (!fNew && record.fRemintable && !isRemintable())
            warnings << tr("Burned units can never be minted again.");
    }
    AssetWidgets::setWarning(labelWarning, warnings.join(" "));
    Q_EMIT changed();
}
