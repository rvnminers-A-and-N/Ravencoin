// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_LABELSDIALOG_H
#define RAVEN_QT_LABELSDIALOG_H

#include <QDialog>
#include <QList>
#include <QString>

class CWallet;
class PlatformStyle;

QT_BEGIN_NAMESPACE
class QLabel;
class QPushButton;
QT_END_NAMESPACE

/** One record of BIP329 (wallet labels export format): a JSON object per line */
struct Bip329Label
{
    QString type;         //!< tx, addr, pubkey, input, output, xpub
    QString ref;
    QString label;
    QString origin;
    int spendable = -1;   //!< outputs only: 0 or 1; -1 if not given

    bool operator==(const Bip329Label& other) const
    {
        return type == other.type && ref == other.ref && label == other.label && origin == other.origin && spendable == other.spendable;
    }
};

namespace Bip329 {
/** Reads the records; lines that are not a valid record are counted in skipped */
QList<Bip329Label> parse(const QString& text, int& skipped);
QString format(const QList<Bip329Label>& labels);
}

struct Bip329Counts
{
    int addresses = 0;
    int transactions = 0;
    int outputs = 0;
    int unknown = 0;     //!< records of this wallet's chain that it has nothing for (other addresses, transactions)
    int unsupported = 0; //!< types this wallet keeps no label for (pubkey, input, xpub)
};

class LabelBackend
{
public:
    virtual ~LabelBackend() {}
    virtual QList<Bip329Label> labels() = 0;
    virtual Bip329Counts apply(const QList<Bip329Label>& labels, bool fOverwrite) = 0;
};

/** Address labels from the address book, transaction labels as the comment of the transaction, frozen outputs as locked coins */
class CoreLabelBackend : public LabelBackend
{
public:
    explicit CoreLabelBackend(CWallet* wallet);
    QList<Bip329Label> labels() override;
    Bip329Counts apply(const QList<Bip329Label>& labels, bool fOverwrite) override;

private:
    CWallet* wallet;
};

/** Export and import labels in BIP329 format, so that they move to and from Electrum, Sparrow and other wallets */
class LabelsDialog : public QDialog
{
    Q_OBJECT

public:
    LabelsDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(LabelBackend* backend);

    bool exportTo(const QString& path);
    bool importFrom(const QString& path, bool fOverwrite);

public Q_SLOTS:
    void exportClicked();
    void importClicked();

private:
    void showResult(const QString& text, bool fError);

    LabelBackend* backend = nullptr;
    QLabel* summary;
    QLabel* result;
    QPushButton* buttonExport;
    QPushButton* buttonImport;
};

#endif // RAVEN_QT_LABELSDIALOG_H
