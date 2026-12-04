// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETRIGHTSFIELDS_H
#define RAVEN_QT_ASSETRIGHTSFIELDS_H

#include "assetupdatebackend.h"

#include <QGroupBox>
#include <QStringList>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QLabel;
class QLineEdit;
QT_END_NAMESPACE

/**
 * The fields that the next asset rules add to the forms that create and reissue an asset: the permanent hash, and the
 * rights of the owner one by one. Switched off, the form makes what it always made.
 */
class AssetRightsFields : public QGroupBox
{
    Q_OBJECT

public:
    explicit AssetRightsFields(QWidget* parent = nullptr);

    /** For a new asset; fSupply: not for unique assets, which have no units to mint again */
    void setNew(bool fSupply);
    /** For an asset there is. If its record has the new form there is no going back to the old one. */
    void setRecord(const AssetRecord& record);
    void clear();

    bool isOn() const { return isChecked() && !isHidden(); }
    QString permanentHash() const;
    bool isMetadataMutable() const;
    bool isRemintable() const;
    /** For an asset there is: something would change */
    bool isChanged() const;
    /** What can't be taken back, for the question before sending; as HTML lines */
    QStringList confirmLines() const;

Q_SIGNALS:
    void changed();

private Q_SLOTS:
    void update();

private:
    bool fNew;
    AssetRecord record;

    QLabel* labelHelp;
    QLineEdit* editPermanent;
    QCheckBox* boxMetadata;
    QCheckBox* boxRemint;
    QLabel* labelWarning;
};

#endif // RAVEN_QT_ASSETRIGHTSFIELDS_H
