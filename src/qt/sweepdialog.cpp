// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "sweepdialog.h"

#include "addresslistdialog.h"
#include "assetwidgets.h"
#include "assetworker.h"
#include "corejson.h"
#include "guiconstants.h"
#include "platformstyle.h"
#include "psbtdialog.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

CoreSweepBackend::CoreSweepBackend(const CoreCaller& caller) : call(caller)
{
}

SweepResult CoreSweepBackend::fromResult(const UniValue& value)
{
    SweepResult result;
    result.txid = CoreJson::str(value, "txid");
    result.address = CoreJson::str(value, "address");
    result.inputs = CoreJson::integer(value, "inputs");
    result.amount = CoreJson::amount(value, "amount", 0);
    result.fee = CoreJson::amount(value, "fee", 0);
    result.remaining = CoreJson::integer(value, "remaining");
    result.fPreview = CoreJson::flag(value, "preview");
    const UniValue& assets = find_value(value, "assets");
    if (assets.isObject()) {
        for (const std::string& name : assets.getKeys())
            result.assets[QString::fromStdString(name)] = CoreJson::amount(assets, name.c_str(), 0);
    }
    const UniValue& skipped = find_value(value, "skipped");
    if (skipped.isObject()) {
        for (const std::string& name : skipped.getKeys())
            result.skipped[QString::fromStdString(name)] = CoreJson::str(skipped, name.c_str());
    }
    return result;
}

bool CoreSweepBackend::sweep(const QString& key, const QString& address, bool fPreview, SweepResult& result, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    params.push_back(key.trimmed().toStdString());
    params.push_back(address.trimmed().toStdString());
    params.push_back(UniValue(fPreview));
    if (!call("sweepprivkey", params, reply, error))
        return false;
    result = fromResult(reply);
    return true;
}

SweepDialog::SweepDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("sweepDialog");
    setWindowTitle(tr("Sweep a private key"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("sweepIntro", this);
    intro->setText(tr("Moves everything a private key holds, coins and assets, to this wallet in one transaction, for example from a "
                      "paper wallet. The key is not kept, so nothing stays on a key that someone else may know. Looking for its "
                      "coins goes through all unspent outputs and takes a while."));
    layout->addWidget(intro);
    QFormLayout* form = new QFormLayout();
    key = line("sweepKey", tr("The private key (WIF), as dumpprivkey shows it"), this);
    key->setEchoMode(QLineEdit::Password);
    addRow(form, tr("Private &key:"), key);
    address = line("sweepAddress", tr("A new address of this wallet"), this);
    addRow(form, tr("&To address:"), address);
    layout->addLayout(form);
    preview = text("sweepPreview", this);
    layout->addWidget(preview);
    result = text("sweepResult", this);
    layout->addWidget(result);
    layout->addStretch();
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonPreview = button("buttonPreviewSweep", tr("&Look up"), tr("Find what the key holds and what the transaction would be, without sending"), this);
    buttonSweep = button("buttonSweep", tr("&Sweep"), tr("Send everything the key holds to this wallet"), this);
    QPushButton* close = button("buttonCloseSweep", tr("Close"), tr("Close this window and forget the key"), this);
    if (platformStyle->getImagesOnButtons())
        buttonSweep->setIcon(platformStyle->SingleColorIcon(":/icons/receiving_addresses"));
    buttons->addWidget(buttonPreview);
    buttons->addStretch();
    buttons->addWidget(buttonSweep);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(key, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(address, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(buttonPreview, SIGNAL(clicked()), this, SLOT(previewClicked()));
    connect(buttonSweep, SIGNAL(clicked()), this, SLOT(sweepClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(620, 380);
    inputChanged();
}

SweepDialog::~SweepDialog()
{
    key->clear();
}

void SweepDialog::setBackend(SweepBackend* _backend)
{
    backend = _backend;
    inputChanged();
}

bool SweepDialog::isWorking() const
{
    return worker->isWorking();
}

QString SweepDialog::coins(qint64 amount) const
{
    return coinFormatter ? coinFormatter(amount) : PsbtDialog::formatAsset(amount);
}

void SweepDialog::inputChanged()
{
    const bool fIdle = backend && !worker->isWorking();
    const QString current = key->text().trimmed() + "\n" + address->text().trimmed();
    if (!previewed.isEmpty() && previewed != current) {
        previewed.clear();
        preview->clear();
    }
    buttonPreview->setEnabled(fIdle && !key->text().trimmed().isEmpty());
    // Only what was looked up can be sent
    buttonSweep->setEnabled(fIdle && !previewed.isEmpty());
}

QString SweepDialog::describe(const SweepResult& r) const
{
    QStringList lines;
    lines << tr("%1 outputs of the key: %2 to %3, fee %4.").arg(r.inputs).arg(coins(r.amount), r.address.isEmpty() ? tr("a new address of this wallet") : r.address, coins(r.fee));
    if (!r.assets.isEmpty())
        lines << tr("Assets: %1.").arg(WalletAddressModel::assetsText(r.assets));
    for (auto it = r.skipped.constBegin(); it != r.skipped.constEnd(); ++it)
        lines << tr("%1 stays with the key: %2.").arg(it.key(), it.value());
    if (r.remaining > 0)
        lines << tr("%1 more outputs need another sweep afterwards.").arg(r.remaining);
    return lines.join("\n");
}

void SweepDialog::run(bool fPreview)
{
    if (!backend || worker->isWorking())
        return;
    const QString k = key->text().trimmed();
    const QString a = address->text().trimmed();
    SweepBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(fPreview ? tr("Looking for the outputs of the key...") : tr("Sending..."));
    worker->start([b, k, a, fPreview, this]() -> AssetWorker::Result {
        SweepResult r;
        QString error;
        const bool fOk = b->sweep(k, a, fPreview, r, error);
        return [this, fOk, r, error, fPreview, k, a]() {
            if (!fOk) {
                result->setText((fPreview ? tr("Nothing to sweep: %1") : tr("Not sent: %1")).arg(error));
                result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
            } else if (fPreview) {
                preview->setText(describe(r));
                previewed = k + "\n" + a;
                result->setText(tr("Nothing is sent yet."));
            } else {
                preview->setText(describe(r));
                previewed.clear();
                result->setText(tr("Sent: %1").arg(r.txid));
                key->clear();
            }
            inputChanged();
        };
    });
    inputChanged();
}

void SweepDialog::previewClicked()
{
    run(true);
}

void SweepDialog::sweepClicked()
{
    if (previewed.isEmpty())
        return;
    QMessageBox box(QMessageBox::Question, tr("Sweep"), tr("Send everything the key holds to this wallet?"), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("sweepQuestion");
    box.setInformativeText(preview->text());
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    run(false);
}
