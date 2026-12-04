// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TRANSACTIONDETAIL_H
#define RAVEN_QT_TRANSACTIONDETAIL_H

#include <QList>
#include <QString>
#include <QWidget>

#include <functional>

class CWallet;

QT_BEGIN_NAMESPACE
class QLabel;
class QPlainTextEdit;
class QTableWidget;
QT_END_NAMESPACE

struct TxDetailInput
{
    QString outpoint;       //!< txid:n; empty for new coins of a block
    QString address;
    qint64 amount = -1;     //!< -1 if the spent output isn't known here
    QString asset;
    qint64 assetAmount = 0;
    bool fMine = false;
};

struct TxDetailOutput
{
    int n = 0;
    QString address;
    qint64 amount = 0;
    QString type;           //!< what it does: payment, transfer, issue, reissue, tag, data, ...
    QString asset;
    qint64 assetAmount = 0;
    bool fMine = false;
    bool fChange = false;
};

/** Every input and output of a transaction, its fee and its size. */
struct TxDetail
{
    QString txid;
    QString hex;
    int size = 0;
    qint64 fee = -1;        //!< -1 if an input isn't known
    int confirmations = 0;
    bool fCoinbase = false;
    QList<TxDetailInput> inputs;
    QList<TxDetailOutput> outputs;

    qint64 feeRate() const { return fee >= 0 && size > 0 ? fee * 1000 / size : -1; }
};

class TransactionDetailBackend
{
public:
    virtual ~TransactionDetailBackend() {}
    virtual bool detail(const QString& txid, TxDetail& detail, QString& error) = 0;
};

/** The transaction from the wallet; spent outputs from the wallet, the mempool, or -txindex */
class CoreTransactionDetailBackend : public TransactionDetailBackend
{
public:
    explicit CoreTransactionDetailBackend(CWallet* wallet);
    bool detail(const QString& txid, TxDetail& detail, QString& error) override;

private:
    CWallet* wallet;
};

/**
 * The inputs and outputs of a transaction with addresses, amounts and assets, the fee and size, and the raw transaction,
 * each with a copy button. A tab of the transaction details.
 */
class TransactionDetailWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TransactionDetailWidget(QWidget* parent = nullptr);

    void setCoinFormatter(const std::function<QString(qint64)>& formatter) { coinFormatter = formatter; }
    /** Read the transaction through the backend and show it */
    bool load(TransactionDetailBackend* backend, const QString& txid);
    void setDetail(const TxDetail& detail);
    const TxDetail& detail() const { return current; }
    /** A table as text, for tests */
    QString tableText(bool fInputs) const;

public Q_SLOTS:
    void copyTxid();
    void copyHex();
    void copySelected();

private:
    QString coins(qint64 amount) const;

    std::function<QString(qint64)> coinFormatter;
    TxDetail current;
    QLabel* summary;
    QTableWidget* inputs;
    QTableWidget* outputs;
    QPlainTextEdit* hex;
    QLabel* error;
};

#endif // RAVEN_QT_TRANSACTIONDETAIL_H
