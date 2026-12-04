// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_CPFPDIALOG_H
#define RAVEN_QT_CPFPDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QList>

#include <functional>

class CWallet;
class PlatformStyle;

QT_BEGIN_NAMESPACE
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
QT_END_NAMESPACE

/** An unconfirmed transaction and the outputs of this wallet in it that a child can spend. */
struct CpfpParent
{
    struct Output
    {
        int vout = 0;
        qint64 amount = 0;
        QString address;
    };

    QString txid;
    int size = 0;
    qint64 fee = -1;            //!< -1 if not known (an input of others whose transaction isn't here)
    int confirmations = 0;
    QList<Output> outputs;      //!< unspent coin outputs of this wallet (assets are not offered)
};

class CpfpBackend
{
public:
    virtual ~CpfpBackend() {}
    virtual bool parent(const QString& txid, CpfpParent& parent, QString& error) = 0;
    /** A fee rate per kB for the next blocks, as the wallet estimates it */
    virtual qint64 suggestedFeeRate() = 0;
    /** Spend the output to an address of this wallet, paying the fee. Returns the txid of the child. */
    virtual bool send(const QString& txid, int vout, qint64 amount, qint64 fee, QString& child, QString& error) = 0;
};

/** The parent from the wallet; the child through createrawtransaction, signrawtransaction and sendrawtransaction */
class CoreCpfpBackend : public CpfpBackend
{
public:
    CoreCpfpBackend(CWallet* wallet, const CoreCaller& caller);
    bool parent(const QString& txid, CpfpParent& parent, QString& error) override;
    qint64 suggestedFeeRate() override;
    bool send(const QString& txid, int vout, qint64 amount, qint64 fee, QString& child, QString& error) override;

    /** Whether the wallet has an unconfirmed transaction with an output that a child could spend */
    static bool canSpeedUp(CWallet* wallet, const QString& txid);

private:
    CWallet* wallet;
    CoreCaller call;
};

/**
 * Speed up an unconfirmed transaction with a child that pays for its parent (CPFP): the child spends an output of this wallet in
 * the stuck transaction back to the wallet, with a fee so high that both together have the chosen fee rate. Works for payments
 * that came in and for the change of payments that went out, without any change of the rules; miners that sort by the fee of a
 * package take both.
 */
class CpfpDialog : public QDialog
{
    Q_OBJECT

public:
    /** Bytes of a child with one key-hash input and one key-hash output */
    static const int CHILD_SIZE = 192;

    CpfpDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    /** The backend stays with the caller; false if the transaction can't be sped up */
    bool setTransaction(CpfpBackend* backend, const QString& txid);
    void setCoinFormatter(const std::function<QString(qint64)>& formatter) { coinFormatter = formatter; }

    /** Fee of the child so that parent and child together pay the rate (per kB), and the child at least pays it alone */
    static qint64 childFee(int parentSize, qint64 parentFee, qint64 feeRate, int childSize = CHILD_SIZE);

    qint64 currentChildFee() const;
    QString childTxid() const { return strChild; }

public Q_SLOTS:
    void update();
    void speedUp();

private:
    QString coins(qint64 amount) const;

    CpfpBackend* backend = nullptr;
    CpfpParent current;
    QString strChild;
    std::function<QString(qint64)> coinFormatter;
    QLabel* parentInfo;
    QComboBox* outputBox;
    QDoubleSpinBox* rateBox;
    QLabel* childInfo;
    QLabel* warning;
    QLabel* result;
    QPushButton* buttonSpeedUp;
};

#endif // RAVEN_QT_CPFPDIALOG_H
