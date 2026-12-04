// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "consolidatedialog.h"

#include "assetwidgets.h"
#include "assetworker.h"
#include "corejson.h"
#include "guiconstants.h"
#include "platformstyle.h"
#include "psbtdialog.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

static void warn(QLabel* label, const QString& text)
{
    label->setText(text);
    label->setStyleSheet(STRING_LABEL_COLOR_WARNING);
}

static const int CONSOLIDATE_BATCHES = 20;   // consolidateutxos takes up to 20 transactions at once

int ConsolidateResult::inputs() const
{
    int n = 0;
    for (const Batch& b : batches)
        n += b.inputs;
    return n;
}

qint64 ConsolidateResult::fee() const
{
    qint64 n = 0;
    for (const Batch& b : batches)
        n += b.fee;
    return n;
}

CoreConsolidateBackend::CoreConsolidateBackend(const CoreCaller& caller) : call(caller)
{
}

UniValue CoreConsolidateBackend::params(const ConsolidateRequest& request, bool fPreview)
{
    UniValue params(UniValue::VARR);
    params.push_back(request.address.trimmed().toStdString());
    params.push_back(request.minCoins);
    params.push_back(request.maxBatches);
    params.push_back(CoreJson::value(0));
    if (request.maxAmount >= 0)
        params.push_back(CoreJson::value(request.maxAmount));
    else
        params.push_back(NullUniValue);
    params.push_back(UniValue(request.fOtherAddresses));
    params.push_back(UniValue(fPreview));
    return params;
}

ConsolidateResult CoreConsolidateBackend::fromResult(const UniValue& value)
{
    ConsolidateResult result;
    const UniValue& transactions = find_value(value, "transactions");
    if (transactions.isArray()) {
        for (size_t i = 0; i < transactions.size(); i++) {
            ConsolidateResult::Batch batch;
            batch.txid = CoreJson::str(transactions[i], "txid");
            batch.inputs = CoreJson::integer(transactions[i], "inputs");
            batch.amount = CoreJson::amount(transactions[i], "amount", 0);
            batch.fee = CoreJson::amount(transactions[i], "fee", 0);
            result.batches << batch;
        }
    }
    result.remaining = CoreJson::integer(value, "remaining");
    result.fPreview = CoreJson::flag(value, "preview");
    return result;
}

bool CoreConsolidateBackend::consolidate(const ConsolidateRequest& request, bool fPreview, ConsolidateResult& result, QString& error)
{
    UniValue reply;
    if (!call("consolidateutxos", params(request, fPreview), reply, error))
        return false;
    result = fromResult(reply);
    return true;
}

bool CoreConsolidateBackend::busiestAddress(QString& address, int& coins, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    if (!call("listunspent", params, reply, error))
        return false;
    QMap<QString, int> count;
    for (size_t i = 0; i < reply.size(); i++) {
        if (!CoreJson::flag(reply[i], "spendable") || !CoreJson::str(reply[i], "asset_name").isEmpty())
            continue;
        const QString a = CoreJson::str(reply[i], "address");
        if (!a.isEmpty())
            count[a]++;
    }
    coins = 0;
    for (auto it = count.constBegin(); it != count.constEnd(); ++it) {
        if (it.value() > coins) {
            coins = it.value();
            address = it.key();
        }
    }
    if (coins == 0)
        error = QObject::tr("The wallet has no coins it can spend.");
    return coins > 0;
}

ConsolidateDialog::ConsolidateDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("consolidateDialog");
    setWindowTitle(tr("Merge small coins"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("consolidateIntro", this);
    intro->setText(tr("A wallet that receives many small payments, like that of a miner or a pool, gets slow and its payments get large "
                      "and expensive. Merging sends the smallest coins to one address of the wallet, at most 500 in one transaction; "
                      "the fee is taken from the coins. Asset coins, locked, unconfirmed and immature coins stay as they are."));
    layout->addWidget(intro);
    QFormLayout* form = new QFormLayout();
    address = line("consolidateAddress", tr("An address of this wallet"), this);
    addRow(form, tr("&Into address:"), address);
    otherAddresses = new QCheckBox(tr("Also merge the coins of &other addresses (shows that they belong together)"), this);
    otherAddresses->setObjectName("consolidateOtherAddresses");
    form->addRow(QString(), otherAddresses);
    minCoins = new QSpinBox(this);
    minCoins->setObjectName("consolidateMinCoins");
    minCoins->setRange(2, 100000);
    minCoins->setValue(2);
    minCoins->setToolTip(tr("Do nothing when there are fewer coins to merge"));
    addRow(form, tr("At &least this many coins:"), minCoins);
    maxBatches = new QSpinBox(this);
    maxBatches->setObjectName("consolidateBatches");
    maxBatches->setRange(1, CONSOLIDATE_BATCHES);
    maxBatches->setValue(1);
    maxBatches->setToolTip(tr("Each transaction merges up to 500 coins"));
    addRow(form, tr("At most this many &transactions:"), maxBatches);
    maxAmount = line("consolidateMaxAmount", tr("Any size"), this, false);
    maxAmount->setToolTip(tr("Only merge coins up to this value (empty: all)"));
    addRow(form, tr("Coins of at &most:"), maxAmount);
    layout->addLayout(form);
    preview = text("consolidatePreview", this);
    layout->addWidget(preview);
    result = text("consolidateResult", this);
    layout->addWidget(result);
    layout->addStretch();
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonPreview = button("buttonPreviewConsolidate", tr("&Preview"), tr("Say what would be merged and the fee, without sending"), this);
    buttonMerge = button("buttonConsolidate", tr("M&erge"), tr("Send the transactions of the preview"), this);
    QPushButton* close = button("buttonCloseConsolidate", tr("Close"), tr("Close this window"), this);
    if (platformStyle->getImagesOnButtons())
        buttonMerge->setIcon(platformStyle->SingleColorIcon(":/icons/send"));
    buttons->addWidget(buttonPreview);
    buttons->addStretch();
    buttons->addWidget(buttonMerge);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(address, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(maxAmount, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(minCoins, SIGNAL(valueChanged(int)), this, SLOT(inputChanged()));
    connect(maxBatches, SIGNAL(valueChanged(int)), this, SLOT(inputChanged()));
    connect(otherAddresses, SIGNAL(toggled(bool)), this, SLOT(inputChanged()));
    connect(buttonPreview, SIGNAL(clicked()), this, SLOT(previewClicked()));
    connect(buttonMerge, SIGNAL(clicked()), this, SLOT(mergeClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(640, 440);
    inputChanged();
}

void ConsolidateDialog::setBackend(ConsolidateBackend* _backend)
{
    backend = _backend;
    if (backend && address->text().isEmpty()) {
        // Start with the address that has the most coins
        ConsolidateBackend* b = backend;
        worker->start([b, this]() -> AssetWorker::Result {
            QString a, error;
            int n = 0;
            const bool fOk = b->busiestAddress(a, n, error);
            return [this, fOk, a, n, error]() {
                if (fOk && address->text().isEmpty()) {
                    address->setText(a);
                    result->setText(tr("%1 holds %2 coins, more than any other address of this wallet.").arg(a).arg(n));
                } else if (!fOk) {
                    result->setText(error);
                }
                inputChanged();
            };
        });
    }
    inputChanged();
}

bool ConsolidateDialog::isWorking() const
{
    return worker->isWorking();
}

QString ConsolidateDialog::coins(qint64 amount) const
{
    return coinFormatter ? coinFormatter(amount) : PsbtDialog::formatAsset(amount);
}

bool ConsolidateDialog::currentRequest(ConsolidateRequest& request, QString& error) const
{
    request.address = address->text().trimmed();
    request.minCoins = minCoins->value();
    request.maxBatches = maxBatches->value();
    request.fOtherAddresses = otherAddresses->isChecked();
    request.maxAmount = -1;
    if (request.address.isEmpty()) {
        error = tr("Enter an address of this wallet.");
        return false;
    }
    const QString max = maxAmount->text().trimmed();
    if (!max.isEmpty()) {
        qint64 amount = 0;
        if (!amountParser || !amountParser(max, amount) || amount <= 0) {
            error = tr("\"%1\" is not an amount.").arg(max);
            return false;
        }
        request.maxAmount = amount;
    }
    return true;
}

void ConsolidateDialog::inputChanged()
{
    const bool fIdle = backend && !worker->isWorking();
    ConsolidateRequest request;
    QString error;
    const bool fValid = currentRequest(request, error);
    if (fPreviewed && (!fValid || request != previewed)) {
        fPreviewed = false;
        preview->clear();
    }
    buttonPreview->setEnabled(fIdle && fValid);
    // Only what was previewed can be sent
    buttonMerge->setEnabled(fIdle && fValid && fPreviewed);
    if (!fValid && !maxAmount->text().trimmed().isEmpty() && !request.address.isEmpty()) {
        warn(result, error);
        fInputWarning = true;
    } else if (fValid && fInputWarning) {
        result->clear();
        result->setStyleSheet(QString());
        fInputWarning = false;
    }
}

QString ConsolidateDialog::describe(const ConsolidateResult& r) const
{
    QStringList lines;
    if (r.batches.isEmpty()) {
        lines << tr("Nothing to merge: there are fewer coins than asked for, or they are worth less than the fee to spend them.");
    } else {
        lines << tr("%n transaction(s) merge %1 coins, fee %2 in all.", "", r.batches.size()).arg(r.inputs()).arg(coins(r.fee()));
        for (int i = 0; i < r.batches.size(); i++) {
            const ConsolidateResult::Batch& b = r.batches.at(i);
            QString line = tr("%1. %2 coins, %3 after the fee of %4").arg(i + 1).arg(b.inputs).arg(coins(b.amount), coins(b.fee));
            if (!b.txid.isEmpty())
                line += " - " + b.txid;
            lines << line;
        }
    }
    if (r.remaining > 0)
        lines << tr("%1 coins are left to merge afterwards.").arg(r.remaining);
    return lines.join("\n");
}

void ConsolidateDialog::run(bool fPreview)
{
    ConsolidateRequest request;
    QString error;
    if (!backend || worker->isWorking())
        return;
    if (!currentRequest(request, error)) {
        warn(result, error);
        return;
    }
    ConsolidateBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(fPreview ? tr("Looking at the coins...") : tr("Sending..."));
    worker->start([b, request, fPreview, this]() -> AssetWorker::Result {
        ConsolidateResult r;
        QString error;
        const bool fOk = b->consolidate(request, fPreview, r, error);
        return [this, fOk, r, error, fPreview, request]() {
            if (!fOk) {
                warn(result, (fPreview ? tr("No preview: %1") : tr("Not sent: %1")).arg(error));
                fPreviewed = false;
            } else if (fPreview) {
                preview->setText(describe(r));
                fPreviewed = !r.batches.isEmpty();
                previewed = request;
                result->setStyleSheet(QString());
                result->setText(tr("Nothing is sent yet."));
            } else {
                preview->setText(describe(r));
                fPreviewed = false;
                result->setStyleSheet(QString());
                result->setText(tr("Sent %n transaction(s).", "", r.batches.size()));
            }
            inputChanged();
        };
    });
    inputChanged();
}

void ConsolidateDialog::previewClicked()
{
    run(true);
}

void ConsolidateDialog::mergeClicked()
{
    if (!fPreviewed)
        return;
    QMessageBox box(QMessageBox::Question, tr("Merge small coins"), tr("Send these transactions?"), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("consolidateQuestion");
    box.setInformativeText(preview->text());
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    run(false);
}
