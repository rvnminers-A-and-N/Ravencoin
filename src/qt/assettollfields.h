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
 * has no toll, and none can be added later.
 */
class AssetTollFields : public QGroupBox
{
    Q_OBJECT

public:
    explicit AssetTollFields(QWidget* parent = nullptr);

    void clear();
    bool isOn() const { return isChecked() && !isHidden(); }
    /** Coins per unit in base units, -1 if the text isn't an amount */
    qint64 amount() const;
    QString address() const;
    bool isAmountMutable() const;
    bool isAddressMutable() const;
    /** Empty if the fields make a toll (or are off); else what is wrong. isValidAddress checks the address */
    QString problem(bool (*isValidAddress)(const QString&)) const;
    /** For the question before sending; as HTML lines. formatted: the amount with its unit */
    QStringList confirmLines(const QString& formatted) const;

Q_SIGNALS:
    void changed();

private:
    QLabel* labelHelp;
    QLineEdit* editAmount;
    QLineEdit* editAddress;
    QCheckBox* boxAmount;
    QCheckBox* boxAddress;
};

#endif // RAVEN_QT_ASSETTOLLFIELDS_H
