// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "quantumdialog.h"

#include "ravenunits.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

QuantumDialog::QuantumDialog(QuantumBackend* _backend, QWidget* parent) :
    QDialog(parent), backend(_backend), unit(RavenUnits::RVN)
{
    setWindowTitle(tr("Quantum safety"));
    resize(900, 520);
    confirm = [this](const QString& title, const QString& text) {
        return QMessageBox::question(this, title, text, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
    };
    inform = [this](const QString& title, const QString& text, bool error) {
        if (error)
            QMessageBox::warning(this, title, text);
        else
            QMessageBox::information(this, title, text);
    };

    tabs = new QTabWidget(this);
    tabs->setAccessibleName(tr("Quantum safety"));

    QWidget* page = new QWidget(tabs);
    QVBoxLayout* v = new QVBoxLayout(page);
    QLabel* intro = new QLabel(tr("An address shows only a hash of its key until the key is used. These addresses have shown "
                                  "their public key: the wallet spent from them, signed a message with them, or the same key is "
                                  "exposed on the sister chain. Anyone who can derive a private key from a public key (for "
                                  "example with a large enough quantum computer) could spend what they still hold. An address "
                                  "that received more than once is reused: once it spends, all its payments are exposed."), page);
    intro->setWordWrap(true);
    v->addWidget(intro);

    table = new QTableWidget(0, 7, page);
    table->setHorizontalHeaderLabels({tr("Address"), tr("Label"), tr("Coin"), tr("Outputs"), tr("Assets"), tr("Exposed by"), tr("Payments received")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setAccessibleName(tr("Exposed addresses"));
    v->addWidget(table, 1);

    emptyText = new QLabel(tr("No coins or assets sit on exposed addresses."), page);
    emptyText->setAlignment(Qt::AlignCenter);
    v->addWidget(emptyText);

    summary = new QLabel(page);
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(summary);

    QHBoxLayout* h = new QHBoxLayout();
    btnRefresh = new QPushButton(tr("&Refresh"), page);
    btnRefresh->setAccessibleName(tr("Refresh the list"));
    btnMove = new QPushButton(tr("&Move to a fresh address..."), page);
    btnMove->setAccessibleName(tr("Move all coin on exposed addresses to a fresh address of this wallet"));
    btnMove->setToolTip(tr("Shows the exact size and fee first; nothing is sent before you confirm."));
    h->addWidget(btnRefresh);
    h->addStretch(1);
    h->addWidget(btnMove);
    v->addLayout(h);
    tabs->addTab(page, tr("&Exposed addresses"));

    QVBoxLayout* top = new QVBoxLayout(this);
    top->addWidget(tabs);
    QPushButton* close = new QPushButton(tr("&Close"), this);
    QHBoxLayout* bottom = new QHBoxLayout();
    bottom->addStretch(1);
    bottom->addWidget(close);
    top->addLayout(bottom);

    connect(btnRefresh, SIGNAL(clicked()), this, SLOT(refresh()));
    connect(btnMove, SIGNAL(clicked()), this, SLOT(moveClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(accept()));
    refresh();
}

void QuantumDialog::setDisplayUnit(int _unit)
{
    unit = _unit;
    refresh();
}

QString QuantumDialog::formatAmount(qint64 amount) const
{
    return RavenUnits::formatWithUnit(unit, amount);
}

void QuantumDialog::refresh()
{
    QList<QuantumBackend::ExposedAddress> rows;
    if (!backend->exposedAddresses(rows)) {
        // The node is busy (for example connecting a block); try again shortly
        summary->setText(tr("The wallet is busy; the list will update in a moment."));
        QTimer::singleShot(1000, this, SLOT(refresh()));
        return;
    }
    table->setRowCount(rows.size());
    qint64 total = 0;
    int outputs = 0, reused = 0;
    for (int i = 0; i < rows.size(); i++) {
        const QuantumBackend::ExposedAddress& a = rows[i];
        QStringList why;
        if (a.onChain) why << tr("spent from");
        if (a.signedMessage) why << tr("signed a message");
        if (a.sisterChain) why << tr("sister chain");
        QStringList cells = {a.address, a.label, formatAmount(a.amount), QString::number(a.utxos), a.assets.join(", "), why.join(", "),
                             a.received > 1 ? tr("%1 (reused)").arg(a.received) : QString::number(a.received)};
        for (int c = 0; c < cells.size(); c++) {
            QTableWidgetItem* item = new QTableWidgetItem(cells[c]);
            if (c == 2 || c == 3 || c == 6)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            table->setItem(i, c, item);
        }
        total += a.amount;
        outputs += a.utxos;
        if (a.received > 1)
            reused++;
    }
    table->resizeColumnsToContents();
    table->setVisible(!rows.isEmpty());
    emptyText->setVisible(rows.isEmpty());
    btnMove->setEnabled(total > 0);
    if (rows.isEmpty())
        summary->setText(QString());
    else
        summary->setText(tr("%n address(es) with %1 in coin and %2 output(s) in all.", "", rows.size()).arg(formatAmount(total)).arg(outputs) +
                         (reused ? " " + tr("%n of them reused.", "", reused) : QString()));
}

QString QuantumDialog::moveConfirmationText(const QuantumBackend::MovePlan& plan) const
{
    QString text = tr("Move %1 from %n output(s) on exposed addresses to one fresh address of this wallet?", "", plan.utxos).arg(formatAmount(plan.amount));
    text += "<br><br>" + tr("One transaction of %1 bytes (%2 virtual bytes). Fee: %3, taken from the amount, so %4 arrives.")
                             .arg(plan.bytes).arg(plan.vbytes).arg(formatAmount(plan.fee)).arg(formatAmount(plan.amount - plan.fee));
    text += "<br><br>" + tr("The transaction links these addresses to each other: anyone can see they belong to one wallet.");
    if (plan.assetUtxos > 0)
        text += "<br><br>" + tr("%n asset output(s) stay where they are; send them with Transfer Assets.", "", plan.assetUtxos);
    return text;
}

void QuantumDialog::moveClicked()
{
    QuantumBackend::MovePlan plan = backend->planMove();
    if (!plan.ok) {
        inform(tr("Move to a fresh address"), plan.error.isEmpty() ? tr("Nothing to move.") : plan.error, plan.utxos > 0);
        return;
    }
    if (!confirm(tr("Move to a fresh address"), moveConfirmationText(plan)))
        return;
    QuantumBackend::MovePlan done = backend->move();
    if (!done.ok)
        inform(tr("Move to a fresh address"), tr("Nothing was sent: %1").arg(done.error), true);
    else
        inform(tr("Move to a fresh address"), tr("Sent %1 to %2.<br>Transaction: %3").arg(formatAmount(done.amount - done.fee), done.to, done.txid), false);
    refresh();
}
