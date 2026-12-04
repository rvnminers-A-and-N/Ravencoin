// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "transactiondescdialog.h"
#include "ui_transactiondescdialog.h"

#include "transactiontablemodel.h"

#include "guiutil.h"
#include "transactiondetail.h"

#include <QModelIndex>
#include <QTabWidget>

TransactionDescDialog::TransactionDescDialog(const QModelIndex &idx, QWidget *parent) :
    QDialog(parent),
    ui(new Ui::TransactionDescDialog),
    detail(nullptr)
{
    ui->setupUi(this);
    txid = idx.data(TransactionTableModel::TxHashRole).toString();
    setWindowTitle(tr("Details for %1").arg(idx.data(TransactionTableModel::TxIDRole).toString()));
    // The summary and, when there is a wallet to read it from, every input and output
    tabWidget = new QTabWidget(this);
    tabWidget->setObjectName("transactionTabs");
    ui->verticalLayout->removeWidget(ui->detailText);
    tabWidget->addTab(ui->detailText, tr("Summary"));
    ui->verticalLayout->insertWidget(0, tabWidget);
    QString desc = idx.data(TransactionTableModel::LongDescriptionRole).toString();
    ui->detailText->setHtml(desc);

    ui->detailText->setFont(GUIUtil::getSubLabelFont());
}

TransactionDescDialog::~TransactionDescDialog()
{
    delete ui;
}

bool TransactionDescDialog::showInputsOutputs(TransactionDetailBackend *backend, const std::function<QString(qint64)> &formatter)
{
    if (!detail) {
        detail = new TransactionDetailWidget(this);
        detail->setCoinFormatter(formatter);
        tabWidget->addTab(detail, tr("Inputs and outputs"));
        resize(std::max(width(), 900), std::max(height(), 560));
    }
    return detail->load(backend, txid);
}
