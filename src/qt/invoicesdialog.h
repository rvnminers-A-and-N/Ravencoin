// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_INVOICESDIALOG_H
#define RAVEN_QT_INVOICESDIALOG_H

#include "walletmodel.h"

#include <QDialog>
#include <QList>

#include <functional>

class PlatformStyle;
class CWallet;

QT_BEGIN_NAMESPACE
class QLabel;
class QPushButton;
class QTableWidget;
QT_END_NAMESPACE

/** A payment request of somebody else that this wallet is to pay: Electrum's invoices. */
struct Invoice
{
    qint64 id = 0;
    qint64 saved = 0;           //!< when it was saved here, seconds since 1970
    SendCoinsRecipient request; //!< address, amount, label, message, time and expiry of the request
    qint64 paid = 0;            //!< what this wallet sent to the address since it was saved

    bool isPaid() const { return paid > 0 && paid >= request.amount; }
    QString status(qint64 now) const;
};

class InvoiceBackend
{
public:
    virtual ~InvoiceBackend() {}
    /** Every saved invoice, with what was paid */
    virtual QList<Invoice> invoices() = 0;
    /** Save; the id is given here. False if it can't be saved. */
    virtual bool save(Invoice& invoice, QString& error) = 0;
    virtual bool remove(const Invoice& invoice) = 0;
};

/** Invoices in the wallet file (destination data "in<id>"), paid amounts from the wallet's transactions */
class CoreInvoiceBackend : public InvoiceBackend
{
public:
    explicit CoreInvoiceBackend(CWallet* wallet);
    QList<Invoice> invoices() override;
    bool save(Invoice& invoice, QString& error) override;
    bool remove(const Invoice& invoice) override;

    /** The stored form: id, time it was saved, and the URI */
    static std::string toRecord(const Invoice& invoice);
    static bool fromRecord(const std::string& record, Invoice& invoice);

private:
    CWallet* wallet;
};

/** The invoices of the wallet: add one from a payment URI, see whether it was paid or has expired, pay it, remove it. */
class InvoicesDialog : public QDialog
{
    Q_OBJECT

public:
    InvoicesDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    /** The backend stays with the caller */
    void setBackend(InvoiceBackend* backend);
    void setCoinFormatter(const std::function<QString(qint64)>& formatter) { coinFormatter = formatter; }
    /** Seconds since 1970; tests set it */
    void setClock(const std::function<qint64()>& clock) { now = clock; }
    QTableWidget* table() const { return view; }

    /** Save a payment request as an invoice; false if it is already there or can't be saved */
    bool addRequest(const SendCoinsRecipient& request);

public Q_SLOTS:
    void refresh();
    void addFromUri();
    void paySelected();
    void removeSelected();

Q_SIGNALS:
    /** Fill the Send page with this request */
    void payRequested(const SendCoinsRecipient& request);

private Q_SLOTS:
    void selectionChanged();

private:
    int selectedRow() const;
    QString coins(qint64 amount) const;

    InvoiceBackend* backend = nullptr;
    QList<Invoice> list;
    std::function<QString(qint64)> coinFormatter;
    std::function<qint64()> now;
    QTableWidget* view;
    QLabel* result;
    QPushButton* buttonPay;
    QPushButton* buttonRemove;
};

#endif // RAVEN_QT_INVOICESDIALOG_H
