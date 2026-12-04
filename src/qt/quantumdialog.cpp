// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "quantumdialog.h"

#include "ravenunits.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QEventLoop>
#include <QHBoxLayout>
#include <QLineEdit>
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

    // Post-quantum outputs (pq_v2): built now, added as a tab only while active (regtest and devnet)
    pqPage = new QWidget(this);
    QVBoxLayout* pv = new QVBoxLayout(pqPage);
    pqExplain = new QLabel(pqPage);
    pqExplain->setWordWrap(true);
    pqExplain->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pv->addWidget(pqExplain);
    QHBoxLayout* ph = new QHBoxLayout();
    pqWrapped = new QCheckBox(tr("For &assets (P2SH-wrapped)"), pqPage);
    pqWrapped->setToolTip(tr("Assets can only be sent to the P2SH-wrapped form; coin can go to either."));
    btnNewPQ = new QPushButton(tr("&New post-quantum address"), pqPage);
    btnNewPQ->setAccessibleName(tr("Create a new post-quantum receiving address"));
    ph->addWidget(pqWrapped);
    ph->addStretch(1);
    ph->addWidget(btnNewPQ);
    pv->addLayout(ph);
    QHBoxLayout* pa = new QHBoxLayout();
    pqAddress = new QLineEdit(pqPage);
    pqAddress->setReadOnly(true);
    pqAddress->setAccessibleName(tr("New post-quantum address"));
    pqAddress->setPlaceholderText(tr("A new address appears here; give it to the sender."));
    btnCopyPQ = new QPushButton(tr("Cop&y"), pqPage);
    btnCopyPQ->setAccessibleName(tr("Copy the post-quantum address"));
    btnCopyPQ->setEnabled(false);
    pa->addWidget(pqAddress, 1);
    pa->addWidget(btnCopyPQ);
    pv->addLayout(pa);
    pv->addStretch(1);
    QLabel* migrateText = new QLabel(tr("The migration helper moves everything on exposed addresses: each asset to its own new "
                                        "P2SH-wrapped post-quantum address (ownership tokens first), then all coin to one new "
                                        "post-quantum address. It shows the exact size and fee before anything is sent."), pqPage);
    migrateText->setWordWrap(true);
    pv->addWidget(migrateText);
    QHBoxLayout* pm = new QHBoxLayout();
    btnMigrate = new QPushButton(tr("Mi&grate exposed coins and assets..."), pqPage);
    btnMigrate->setAccessibleName(tr("Move everything on exposed addresses to new post-quantum addresses"));
    pm->addStretch(1);
    pm->addWidget(btnMigrate);
    pv->addLayout(pm);
    pqPage->hide();
    connect(btnNewPQ, SIGNAL(clicked()), this, SLOT(newPQClicked()));
    connect(btnMigrate, SIGNAL(clicked()), this, SLOT(migrateClicked()));
    connect(btnCopyPQ, &QPushButton::clicked, this, [this]() { QApplication::clipboard()->setText(pqAddress->text()); });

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

void QuantumDialog::updatePQ()
{
    const QuantumBackend::PQState st = backend->pqState();
    if (!st.active) {
        // Hidden until active: nothing about post-quantum outputs shows on main net, testnet, or before activation
        if (pqTabIndex >= 0) {
            tabs->removeTab(pqTabIndex);
            pqTabIndex = -1;
            pqPage->hide();
        }
        return;
    }
    if (pqTabIndex < 0)
        pqTabIndex = tabs->addTab(pqPage, tr("&Post-quantum"));
    QString text = tr("Post-quantum addresses are locked by ML-DSA-44 keys, with an SLH-DSA key as a backup, derived from this "
                      "wallet's seed: a backup of the seed (or of this wallet) restores them, and a rescan finds their coins.");
    text += "<br><br>" + tr("<b>Size and fees.</b> Paying to one costs about the same as paying to any address (an output of %1 bytes). "
                            "Spending from one is what costs more: the signature and key take %2 bytes of witness, about %3 virtual "
                            "bytes per input, where a normal address needs about %4. At the same fee rate, spending a post-quantum "
                            "coin costs about %5 times as much. With the backup key the witness is %6 bytes.")
                            .arg(st.outputBytes).arg(st.spendWitness).arg(st.spendVBytes).arg(st.legacySpendVBytes)
                            .arg(st.legacySpendVBytes ? QString::number(double(st.spendVBytes) / st.legacySpendVBytes, 'f', 1) : QString("?"))
                            .arg(st.spendWitnessBackup);
    text += "<br><br>" + tr("Fewer, larger coins keep the cost down. %n post-quantum address(es) handed out so far.", "", st.handedOut);
    pqExplain->setText(text);
}

void QuantumDialog::refresh()
{
    updatePQ();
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

/** Wait cursor and a line of text while a slow wallet call runs (SLH-DSA key generation takes about 0.3 s per key) */
class BusyNote
{
public:
    BusyNote(QLineEdit* field, const QString& text) : f(field), old(field->placeholderText())
    {
        f->setPlaceholderText(text);
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    ~BusyNote()
    {
        QApplication::restoreOverrideCursor();
        f->setPlaceholderText(old);
    }
private:
    QLineEdit* f;
    QString old;
};

void QuantumDialog::newPQClicked()
{
    QString error;
    QString address;
    {
        BusyNote busy(pqAddress, tr("Deriving keys: the wallet keeps 20 post-quantum addresses ready, and each needs an SLH-DSA key, "
                                    "which takes a moment..."));
        address = backend->newPQAddress(pqWrapped->isChecked(), error);
    }
    if (address.isEmpty()) {
        inform(tr("New post-quantum address"), error, true);
        return;
    }
    pqAddress->setText(address);
    btnCopyPQ->setEnabled(true);
    updatePQ();
}

QString QuantumDialog::migrationConfirmationText(const QuantumBackend::Migration& plan, const QuantumBackend::PQState& st) const
{
    QString text = tr("Move everything on exposed addresses to new post-quantum addresses of this wallet?");
    if (!plan.assets.isEmpty())
        text += "<br><br>" + tr("Assets, one transaction each, to their own P2SH-wrapped post-quantum address: %1. Each pays its own "
                                "fee from the wallet's coin.").arg(plan.assets.join(", "));
    if (plan.coin.utxos > 0)
        text += "<br><br>" + tr("Coin: %1 from %n output(s) in one transaction of %2 bytes (%3 virtual bytes). Fee: %4, taken from the "
                                "amount, so %5 arrives at one post-quantum address.", "", plan.coin.utxos)
                                 .arg(formatAmount(plan.coin.amount)).arg(plan.coin.bytes).arg(plan.coin.vbytes)
                                 .arg(formatAmount(plan.coin.fee)).arg(formatAmount(plan.coin.amount - plan.coin.fee));
    text += "<br><br>" + tr("Later, spending from a post-quantum address takes about %1 virtual bytes per input instead of about %2, "
                            "so fees for those spends are higher.").arg(st.spendVBytes).arg(st.legacySpendVBytes);
    text += "<br><br>" + tr("The transactions link these addresses to each other: anyone can see they belong to one wallet.");
    return text;
}

void QuantumDialog::migrateClicked()
{
    const QString title = tr("Migrate to post-quantum addresses");
    QuantumBackend::Migration plan;
    {
        BusyNote busy(pqAddress, tr("Working out the migration..."));
        plan = backend->planMigration();
    }
    if (!plan.ok) {
        inform(title, plan.error.isEmpty() ? tr("Nothing to move.") : plan.error, true);
        return;
    }
    if (plan.assets.isEmpty() && plan.coin.utxos == 0) {
        inform(title, tr("Nothing sits on exposed addresses."), false);
        return;
    }
    if (!confirm(title, migrationConfirmationText(plan, backend->pqState())))
        return;
    QuantumBackend::Migration done;
    {
        BusyNote busy(pqAddress, tr("Sending; new post-quantum keys are derived first..."));
        done = backend->migrate();
    }
    QStringList lines;
    for (int i = 0; i < done.assets.size(); i++)
        lines << tr("%1: %2").arg(done.assets[i], i < done.assetResults.size() ? done.assetResults[i] : QString());
    if (done.coin.utxos > 0)
        lines << (done.coin.txid.isEmpty() ? tr("Coin: not sent: %1").arg(done.error.isEmpty() ? done.coin.error : done.error)
                                           : tr("Coin: %1 to %2, transaction %3").arg(formatAmount(done.coin.amount - done.coin.fee), done.coin.to, done.coin.txid));
    if (lines.isEmpty())
        lines << (done.error.isEmpty() ? tr("Nothing was sent.") : tr("Nothing was sent: %1").arg(done.error));
    inform(title, lines.join("<br>"), !done.ok);
    refresh();
}
