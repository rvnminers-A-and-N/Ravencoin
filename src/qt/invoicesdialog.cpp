// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "invoicesdialog.h"

#include "assetwidgets.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "psbtdialog.h"

#include "base58.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <sstream>

using namespace AssetWidgets;

QString Invoice::status(qint64 time) const
{
    if (isPaid())
        return QObject::tr("Paid");
    if (request.isExpired(time))
        return paid > 0 ? QObject::tr("Expired, partly paid") : QObject::tr("Expired");
    if (paid > 0)
        return QObject::tr("Partly paid");
    return QObject::tr("Unpaid");
}

CoreInvoiceBackend::CoreInvoiceBackend(CWallet* _wallet) : wallet(_wallet)
{
}

std::string CoreInvoiceBackend::toRecord(const Invoice& invoice)
{
    std::ostringstream record;
    record << invoice.id << "\n" << invoice.saved << "\n" << GUIUtil::formatRavenURI(invoice.request).toStdString();
    return record.str();
}

bool CoreInvoiceBackend::fromRecord(const std::string& record, Invoice& invoice)
{
    const QStringList parts = QString::fromStdString(record).split('\n');
    if (parts.size() != 3)
        return false;
    bool fId = false, fSaved = false;
    invoice.id = parts[0].toLongLong(&fId);
    invoice.saved = parts[1].toLongLong(&fSaved);
    return fId && fSaved && GUIUtil::parseRavenURI(parts[2], &invoice.request);
}

QList<Invoice> CoreInvoiceBackend::invoices()
{
    QList<Invoice> result;
    if (!wallet)
        return result;
    LOCK2(cs_main, wallet->cs_wallet);
    for (const std::string& record : wallet->GetDestValues("in")) {
        Invoice invoice;
        if (!fromRecord(record, invoice))
            continue;
        // What this wallet sent to the address since the invoice was saved (a minute earlier is allowed for the clock)
        const CScript script = GetScriptForDestination(DecodeDestination(invoice.request.address.toStdString()));
        for (const auto& item : wallet->mapWallet) {
            const CWalletTx& wtx = item.second;
            if (wtx.GetTxTime() + 60 < invoice.saved || wtx.GetDepthInMainChain() < 0 || !wtx.IsFromMe(ISMINE_ALL))
                continue;
            for (const CTxOut& out : wtx.tx->vout)
                if (out.scriptPubKey == script)
                    invoice.paid += out.nValue;
        }
        result << invoice;
    }
    std::sort(result.begin(), result.end(), [](const Invoice& a, const Invoice& b) { return a.id > b.id; });
    return result;
}

bool CoreInvoiceBackend::save(Invoice& invoice, QString& error)
{
    if (!wallet)
        return false;
    const CTxDestination dest = DecodeDestination(invoice.request.address.toStdString());
    if (!IsValidDestination(dest)) {
        error = QObject::tr("Not a valid address");
        return false;
    }
    LOCK(wallet->cs_wallet);
    qint64 nMax = 0;
    for (const std::string& record : wallet->GetDestValues("in")) {
        Invoice other;
        if (fromRecord(record, other))
            nMax = std::max(nMax, other.id);
    }
    invoice.id = nMax + 1;
    if (!wallet->AddDestData(dest, "in" + std::to_string(invoice.id), toRecord(invoice))) {
        error = QObject::tr("The wallet file can't be written");
        return false;
    }
    return true;
}

bool CoreInvoiceBackend::remove(const Invoice& invoice)
{
    if (!wallet)
        return false;
    LOCK(wallet->cs_wallet);
    return wallet->EraseDestData(DecodeDestination(invoice.request.address.toStdString()), "in" + std::to_string(invoice.id));
}

InvoicesDialog::InvoicesDialog(const PlatformStyle* platformStyle, QWidget* parent) :
    QDialog(parent),
    now([]() { return (qint64)QDateTime::currentDateTime().toTime_t(); })
{
    setObjectName("invoicesDialog");
    setWindowTitle(tr("Invoices"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("invoicesIntro", this);
    intro->setText(tr("Payment requests of others that this wallet is to pay. A request that is opened as a link is kept here. "
                      "The status counts what this wallet sent to the address since the request was saved."));
    layout->addWidget(intro);

    view = new QTableWidget(0, 6, this);
    view->setObjectName("invoiceTable");
    view->setAccessibleName(tr("Invoices"));
    view->setHorizontalHeaderLabels({tr("Saved"), tr("Pay to"), tr("Description"), tr("Amount"), tr("Expires"), tr("Status")});
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->verticalHeader()->hide();
    view->horizontalHeader()->setStretchLastSection(true);
    view->setWordWrap(false);
    layout->addWidget(view, 1);
    result = text("invoiceResult", this);
    layout->addWidget(result);

    QHBoxLayout* buttons = new QHBoxLayout();
    QPushButton* buttonAdd = button("buttonAddInvoice", tr("&Add from URI..."), tr("Save a payment request (a payment URI) to pay it later"), this);
    buttonPay = button("buttonPayInvoice", tr("&Pay..."), tr("Fill the Send page with the selected invoice"), this);
    buttonRemove = button("buttonRemoveInvoice", tr("&Remove"), tr("Remove the selected invoice from the list"), this);
    QPushButton* buttonClose = button("buttonCloseInvoices", tr("Close"), tr("Close this window"), this);
    if (platformStyle->getImagesOnButtons()) {
        buttonPay->setIcon(platformStyle->SingleColorIcon(":/icons/send"));
        buttonRemove->setIcon(platformStyle->SingleColorIcon(":/icons/remove"));
    }
    buttons->addWidget(buttonAdd);
    buttons->addWidget(buttonPay);
    buttons->addWidget(buttonRemove);
    buttons->addStretch();
    buttons->addWidget(buttonClose);
    layout->addLayout(buttons);
    connect(buttonAdd, SIGNAL(clicked()), this, SLOT(addFromUri()));
    connect(buttonPay, SIGNAL(clicked()), this, SLOT(paySelected()));
    connect(buttonRemove, SIGNAL(clicked()), this, SLOT(removeSelected()));
    connect(buttonClose, SIGNAL(clicked()), this, SLOT(reject()));
    connect(view, SIGNAL(itemSelectionChanged()), this, SLOT(selectionChanged()));
    connect(view, SIGNAL(doubleClicked(QModelIndex)), this, SLOT(paySelected()));
    resize(900, 420);
    selectionChanged();
}

void InvoicesDialog::setBackend(InvoiceBackend* _backend)
{
    backend = _backend;
    refresh();
}

QString InvoicesDialog::coins(qint64 amount) const
{
    return coinFormatter ? coinFormatter(amount) : PsbtDialog::formatAsset(amount);
}

void InvoicesDialog::refresh()
{
    const int selected = selectedRow();
    const qint64 selectedId = selected >= 0 && selected < list.size() ? list[selected].id : -1;
    list = backend ? backend->invoices() : QList<Invoice>();
    view->setRowCount(0);
    const qint64 time = now();
    for (int i = 0; i < list.size(); i++) {
        const Invoice& invoice = list[i];
        view->insertRow(i);
        auto cell = [this, i](int column, const QString& value) {
            QTableWidgetItem* item = new QTableWidgetItem(value);
            item->setToolTip(value);
            view->setItem(i, column, item);
        };
        cell(0, GUIUtil::dateTimeStr(invoice.saved));
        cell(1, invoice.request.address);
        QStringList description;
        if (!invoice.request.label.isEmpty())
            description << invoice.request.label;
        if (!invoice.request.message.isEmpty())
            description << invoice.request.message;
        cell(2, description.join(" - "));
        cell(3, invoice.request.amount ? coins(invoice.request.amount) : tr("(any amount)"));
        cell(4, invoice.request.nExpiry > 0 && invoice.request.nTime > 0 ? GUIUtil::dateTimeStr(invoice.request.nTime + invoice.request.nExpiry) : tr("never"));
        QString status = invoice.status(time);
        if (invoice.paid > 0 && !invoice.isPaid())
            status += " (" + coins(invoice.paid) + ")";
        cell(5, status);
        if (invoice.id == selectedId)
            view->selectRow(i);
    }
    view->resizeColumnsToContents();
    selectionChanged();
}

int InvoicesDialog::selectedRow() const
{
    const QList<QTableWidgetItem*> items = view->selectedItems();
    return items.isEmpty() ? -1 : items.first()->row();
}

void InvoicesDialog::selectionChanged()
{
    const bool fSelected = selectedRow() >= 0;
    buttonPay->setEnabled(fSelected);
    buttonRemove->setEnabled(fSelected);
}

bool InvoicesDialog::addRequest(const SendCoinsRecipient& request)
{
    if (!backend)
        return false;
    for (const Invoice& other : backend->invoices()) {
        if (other.request.address == request.address && other.request.amount == request.amount && other.request.message == request.message && other.request.nTime == request.nTime)
            return false;
    }
    Invoice invoice;
    invoice.saved = now();
    invoice.request = request;
    QString error;
    if (!backend->save(invoice, error)) {
        result->setText(tr("The invoice wasn't saved: %1").arg(error));
        result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
        return false;
    }
    result->setStyleSheet(QString());
    result->setText(request.isExpired(invoice.saved) ? tr("Saved, but this request has expired already.") : tr("Saved."));
    refresh();
    return true;
}

void InvoicesDialog::addFromUri()
{
    QInputDialog input(this);
    input.setObjectName("invoiceUriInput");
    input.setWindowTitle(tr("Add an invoice"));
    input.setLabelText(tr("Payment URI:"));
    const QString clip = QApplication::clipboard()->text().trimmed();
    if (clip.contains(':') && !clip.contains('\n'))
        input.setTextValue(clip);
    if (input.exec() != QDialog::Accepted)
        return;
    SendCoinsRecipient request;
    if (!GUIUtil::parseRavenURI(input.textValue().trimmed(), &request) || request.address.isEmpty()) {
        result->setText(tr("This is not a payment URI of this chain."));
        result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
        return;
    }
    if (!addRequest(request) && result->text().isEmpty())
        result->setText(tr("This invoice is in the list already."));
}

void InvoicesDialog::paySelected()
{
    const int row = selectedRow();
    if (row < 0 || row >= list.size())
        return;
    const Invoice& invoice = list[row];
    QString problem;
    if (invoice.isPaid())
        problem = tr("This invoice is paid already.");
    else if (invoice.request.isExpired(now()))
        problem = tr("This request expired on %1. The payee may not accept a payment any more.").arg(GUIUtil::dateTimeStr(invoice.request.nTime + invoice.request.nExpiry));
    if (!problem.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, tr("Pay the invoice"), problem, QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setObjectName("invoicePayQuestion");
        box.setInformativeText(tr("Pay it anyway?"));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes)
            return;
    }
    Q_EMIT payRequested(invoice.request);
}

void InvoicesDialog::removeSelected()
{
    const int row = selectedRow();
    if (row < 0 || row >= list.size() || !backend)
        return;
    backend->remove(list[row]);
    refresh();
}
