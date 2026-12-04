// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETTOLLFIELDS_H
#define RAVEN_QT_ASSETTOLLFIELDS_H

#include <QGroupBox>
#include <QStringList>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QLabel;
class QLineEdit;
QT_END_NAMESPACE

/**
 * The toll of a new asset (tolls): coins that every transfer pays per unit to a toll address. Switched off, the asset
 * has no toll, and none can be added later. With setRecord() the box changes the toll of an asset that has one
 * (Reissue): a lower amount, another address, rights given up; empty fields stay as they are.
 */
class AssetTollFields : public QGroupBox
{
    Q_OBJECT

public:
    explicit AssetTollFields(QWidget* parent = nullptr);

    void clear();
    /** Change mode for an asset with a toll: its terms now, the amount formatted with its unit */
    void setRecord(qint64 amount, const QString& address, bool fAmountMutable, bool fAddressMutable, const QString& formatted);
    /** Back to the toll of a new asset */
    void setNew();
    bool isChangeMode() const { return fChange; }
    /** Change mode: does the box change anything? */
    bool isChanged() const;
    bool isOn() const { return isChecked() && !isHidden(); }
    /** Coins per unit in base units, -1 if the text isn't an amount (change mode: or is empty, unchanged) */
    qint64 amount() const;
    /** Change mode: empty is unchanged */
    QString address() const;
    bool isAmountMutable() const;
    bool isAddressMutable() const;
    /** assets_v3 (PT): offer a percentage toll for a new asset; hidden otherwise and in change mode */
    void setPercentageAvailable(bool fAvailable);
    /** New asset: basis points of the percentage toll, 0 for none, -1 if the text isn't 1 to 1000 */
    int bps() const;
    bool isBpsMutable() const;
    /** Empty if the fields make a toll (or are off); else what is wrong. isValidAddress checks the address */
    QString problem(bool (*isValidAddress)(const QString&)) const;
    /** For the question before sending; as HTML lines. formatted: the amount with its unit */
    QStringList confirmLines(const QString& formatted) const;

Q_SIGNALS:
    void changed();

private:
    void setTexts();

    bool fChange = false;
    qint64 nCurrent = 0;
    bool fCurrentAmountMutable = false;
    bool fCurrentAddressMutable = false;
    QString strCurrentAddress;
    QString strCurrentFormatted;
    QLabel* labelHelp;
    QLineEdit* editAmount;
    QLineEdit* editAddress;
    QCheckBox* boxAmount;
    QCheckBox* boxAddress;
    bool fPercentage = false;
    QLabel* labelBps;
    QLineEdit* editBps;
    QCheckBox* boxBps;
    void updatePercentage();
};

#endif // RAVEN_QT_ASSETTOLLFIELDS_H
