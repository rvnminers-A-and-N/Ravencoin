// Copyright (c) 2011-2014 The Bitcoin Core developers
// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TRANSACTIONDESCDIALOG_H
#define RAVEN_QT_TRANSACTIONDESCDIALOG_H

#include <QDialog>

#include <functional>

class TransactionDetailBackend;
class TransactionDetailWidget;

namespace Ui {
    class TransactionDescDialog;
}

QT_BEGIN_NAMESPACE
class QModelIndex;
class QTabWidget;
QT_END_NAMESPACE

/** Dialog showing transaction details. */
class TransactionDescDialog : public QDialog
{
    Q_OBJECT

public:
    explicit TransactionDescDialog(const QModelIndex &idx, QWidget *parent = 0);
    ~TransactionDescDialog();

    /** Add the tab with every input and output, the fee, the size and the raw transaction. The backend stays with the caller. */
    bool showInputsOutputs(TransactionDetailBackend *backend, const std::function<QString(qint64)> &formatter);
    TransactionDetailWidget *detailWidget() const { return detail; }
    QTabWidget *tabs() const { return tabWidget; }

private:
    Ui::TransactionDescDialog *ui;
    QString txid;
    QTabWidget *tabWidget;
    TransactionDetailWidget *detail;
};

#endif // RAVEN_QT_TRANSACTIONDESCDIALOG_H
