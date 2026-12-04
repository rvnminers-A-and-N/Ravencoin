// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_MULTISIGDIALOG_H
#define RAVEN_QT_MULTISIGDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QStringList>

class AssetWorker;
class PlatformStyle;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** A multisig address: M signatures of N keys */
struct MultisigSetup
{
    int required = 2;
    QStringList keys;       //!< hex public keys, in this order
    QString address;
    QString redeemScript;
    QString label;

    /** What every signer keeps: a JSON object that this dialog (and a person) can read back */
    QString toText() const;
    static bool fromText(const QString& text, MultisigSetup& setup, QString& error);
};

class MultisigBackend
{
public:
    virtual ~MultisigBackend() {}
    /** A new public key of this wallet, for the signer that this wallet is */
    virtual bool ownKey(QString& pubkey, QString& error) = 0;
    /** Make the address, keep its script in the wallet and watch it */
    virtual bool create(MultisigSetup& setup, bool fRescan, QString& error) = 0;
};

/** createmultisig to check, addmultisigaddress to keep the script, importaddress (script, P2SH) to see and spend its coins */
class CoreMultisigBackend : public MultisigBackend
{
public:
    explicit CoreMultisigBackend(const CoreCaller& caller);
    bool ownKey(QString& pubkey, QString& error) override;
    bool create(MultisigSetup& setup, bool fRescan, QString& error) override;

private:
    CoreCaller call;
};

/**
 * Make a multisig address with other signers, or add one that another signer made, and spend from it through PSBT: Send makes
 * the unsigned transaction (watch-only coins included), every signer signs it in File > Load PSBT, and the last one sends it.
 */
class MultisigDialog : public QDialog
{
    Q_OBJECT

public:
    MultisigDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(MultisigBackend* backend);
    bool isWorking() const;
    MultisigSetup setup() const { return current; }

    /** One key per line (or separated by commas or spaces); duplicates and empty entries are dropped */
    static QStringList parseKeys(const QString& text);

public Q_SLOTS:
    void addOwnKey();
    void pasteSetup();
    void createClicked();
    void copySetup();
    void inputChanged();

private:
    void showResult(const QString& text, bool fError);

    MultisigBackend* backend = nullptr;
    AssetWorker* worker;
    MultisigSetup current;
    QSpinBox* required;
    QPlainTextEdit* keys;
    QLineEdit* label;
    QCheckBox* rescan;
    QLabel* summary;
    QPlainTextEdit* setupText;
    QLabel* result;
    QPushButton* buttonOwnKey;
    QPushButton* buttonCreate;
    QPushButton* buttonCopy;
};

#endif // RAVEN_QT_MULTISIGDIALOG_H
