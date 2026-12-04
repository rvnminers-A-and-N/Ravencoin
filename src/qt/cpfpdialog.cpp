// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "cpfpdialog.h"

#include "assetwidgets.h"
#include "corejson.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "psbtdialog.h"
#include "transactiondetail.h"

#include "assets/assets.h"
#include "base58.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

using namespace AssetWidgets;

CoreCpfpBackend::CoreCpfpBackend(CWallet* _wallet, const CoreCaller& caller) : wallet(_wallet), call(caller)
{
}

static bool SpendableOutputs(CWallet* wallet, const CWalletTx& wtx, QList<CpfpParent::Output>& outputs)
{
    AssertLockHeld(wallet->cs_wallet);
    for (unsigned int n = 0; n < wtx.tx->vout.size(); n++) {
        const CTxOut& out = wtx.tx->vout[n];
        std::string name;
        CAmount amount = 0;
        if (wallet->IsMine(out) != ISMINE_SPENDABLE || wallet->IsSpent(wtx.GetHash(), n) || wallet->IsLockedCoin(wtx.GetHash(), n) || GetAssetInfoFromScript(out.scriptPubKey, name, amount) || out.nValue <= 0)
            continue;
        CpfpParent::Output output;
        output.vout = n;
        output.amount = out.nValue;
        CTxDestination dest;
        if (ExtractDestination(out.scriptPubKey, dest))
            output.address = QString::fromStdString(EncodeDestination(dest));
        outputs << output;
    }
    return !outputs.isEmpty();
}

bool CoreCpfpBackend::canSpeedUp(CWallet* wallet, const QString& txid)
{
    if (!wallet)
        return false;
    uint256 hash;
    hash.SetHex(txid.toStdString());
    LOCK2(cs_main, wallet->cs_wallet);
    auto it = wallet->mapWallet.find(hash);
    if (it == wallet->mapWallet.end() || it->second.GetDepthInMainChain() != 0 || !it->second.InMempool())
        return false;
    QList<CpfpParent::Output> outputs;
    return SpendableOutputs(wallet, it->second, outputs);
}

bool CoreCpfpBackend::parent(const QString& txid, CpfpParent& parent, QString& error)
{
    if (!wallet)
        return false;
    CoreTransactionDetailBackend details(wallet);
    TxDetail detail;
    if (!details.detail(txid, detail, error))
        return false;
    parent = CpfpParent();
    parent.txid = detail.txid;
    parent.size = detail.size;
    parent.fee = detail.fee;
    parent.confirmations = detail.confirmations;
    uint256 hash;
    hash.SetHex(txid.toStdString());
    LOCK2(cs_main, wallet->cs_wallet);
    auto it = wallet->mapWallet.find(hash);
    if (it == wallet->mapWallet.end())
        return false;
    if (parent.confirmations != 0 || !it->second.InMempool()) {
        error = parent.confirmations > 0 ? QObject::tr("The transaction is confirmed already") : QObject::tr("The transaction is not in the memory pool");
        return false;
    }
    if (!SpendableOutputs(wallet, it->second, parent.outputs)) {
        error = QObject::tr("The transaction has no unspent output of this wallet in coins");
        return false;
    }
    return true;
}

qint64 CoreCpfpBackend::suggestedFeeRate()
{
    UniValue params(UniValue::VARR), result;
    params.push_back(2);
    QString error;
    if (call("estimatesmartfee", params, result, error)) {
        const qint64 rate = CoreJson::amount(result, "feerate", -1);
        if (rate > 0)
            return rate;
    }
    return std::max<qint64>(CWallet::fallbackFee.GetFeePerK(), ::minRelayTxFee.GetFeePerK());
}

bool CoreCpfpBackend::send(const QString& txid, int vout, qint64 amount, qint64 fee, QString& child, QString& error)
{
    UniValue address;
    if (!call("getrawchangeaddress", UniValue(UniValue::VARR), address, error))
        return false;
    UniValue inputs(UniValue::VARR), input(UniValue::VOBJ), outputs(UniValue::VOBJ);
    input.pushKV("txid", txid.toStdString());
    input.pushKV("vout", vout);
    inputs.push_back(input);
    outputs.pushKV(address.get_str(), CoreJson::value(amount - fee));
    UniValue params(UniValue::VARR), raw, signedTx, sent;
    params.push_back(inputs);
    params.push_back(outputs);
    if (!call("createrawtransaction", params, raw, error))
        return false;
    UniValue signParams(UniValue::VARR);
    signParams.push_back(raw);
    if (!call("signrawtransaction", signParams, signedTx, error))
        return false;
    if (!CoreJson::flag(signedTx, "complete")) {
        error = QObject::tr("The wallet could not sign the child (is it locked?)");
        return false;
    }
    UniValue sendParams(UniValue::VARR);
    sendParams.push_back(find_value(signedTx, "hex"));
    if (!call("sendrawtransaction", sendParams, sent, error))
        return false;
    child = sent.isStr() ? QString::fromStdString(sent.get_str()) : QString();
    return true;
}

qint64 CpfpDialog::childFee(int parentSize, qint64 parentFee, qint64 feeRate, int childSize)
{
    const qint64 package = (qint64)std::ceil((double)feeRate * (parentSize + childSize) / 1000.0) - std::max<qint64>(0, parentFee);
    const qint64 alone = (qint64)std::ceil((double)feeRate * childSize / 1000.0);
    return std::max(package, alone);
}

CpfpDialog::CpfpDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent)
{
    setObjectName("cpfpDialog");
    setWindowTitle(tr("Speed up a transaction"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("cpfpIntro", this);
    intro->setText(tr("A new transaction (the child) spends a coin of this wallet in the unconfirmed one (the parent) back to this "
                      "wallet, with a fee so high that both together pay the rate below. Miners take both. It works for payments "
                      "you received and for the change of payments you made."));
    layout->addWidget(intro);
    parentInfo = text("cpfpParent", this);
    layout->addWidget(parentInfo);

    QFormLayout* form = new QFormLayout();
    outputBox = new QComboBox(this);
    outputBox->setObjectName("cpfpOutput");
    addRow(form, tr("&Coin to spend:"), outputBox);
    rateBox = new QDoubleSpinBox(this);
    rateBox->setObjectName("cpfpRate");
    rateBox->setDecimals(8);
    rateBox->setRange(0.00001, 10);
    rateBox->setSingleStep(0.001);
    rateBox->setSuffix(" " + tr("per kB"));
    addRow(form, tr("Fee &rate of both:"), rateBox);
    layout->addLayout(form);
    childInfo = text("cpfpChild", this);
    layout->addWidget(childInfo);
    warning = AssetWidgets::warning("cpfpWarning", this);
    layout->addWidget(warning);
    result = text("cpfpResult", this);
    layout->addWidget(result);
    layout->addStretch();

    QHBoxLayout* buttons = new QHBoxLayout();
    buttonSpeedUp = button("buttonSpeedUp", tr("&Speed up"), tr("Send the child transaction"), this);
    QPushButton* close = button("buttonCloseCpfp", tr("Close"), tr("Close this window"), this);
    if (platformStyle->getImagesOnButtons())
        buttonSpeedUp->setIcon(platformStyle->SingleColorIcon(":/icons/send"));
    buttons->addStretch();
    buttons->addWidget(buttonSpeedUp);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(outputBox, SIGNAL(currentIndexChanged(int)), this, SLOT(update()));
    connect(rateBox, SIGNAL(valueChanged(double)), this, SLOT(update()));
    connect(buttonSpeedUp, SIGNAL(clicked()), this, SLOT(speedUp()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(620, 420);
}

QString CpfpDialog::coins(qint64 amount) const
{
    return coinFormatter ? coinFormatter(amount) : PsbtDialog::formatAsset(amount);
}

bool CpfpDialog::setTransaction(CpfpBackend* _backend, const QString& txid)
{
    backend = _backend;
    QString error;
    current = CpfpParent();
    outputBox->clear();
    if (!backend || !backend->parent(txid, current, error)) {
        parentInfo->setText(tr("This transaction can't be sped up: %1").arg(error));
        buttonSpeedUp->setEnabled(false);
        outputBox->setEnabled(false);
        rateBox->setEnabled(false);
        return false;
    }
    for (const CpfpParent::Output& output : current.outputs)
        outputBox->addItem(QString("%1 - %2 (#%3)").arg(coins(output.amount), output.address).arg(output.vout), output.vout);
    const qint64 parentRate = current.fee >= 0 && current.size > 0 ? current.fee * 1000 / current.size : -1;
    const qint64 suggested = std::max(backend->suggestedFeeRate(), parentRate > 0 ? parentRate * 2 : 0);
    rateBox->blockSignals(true);
    rateBox->setValue(suggested / 1e8);
    rateBox->blockSignals(false);
    parentInfo->setText(tr("Parent %1: %n byte(s), ", "", current.size).arg(current.txid) +
                        (current.fee >= 0 ? tr("fee %1 (%2 per kB)").arg(coins(current.fee), coins(parentRate)) : tr("fee not known (counted as none)")));
    update();
    return true;
}

qint64 CpfpDialog::currentChildFee() const
{
    return childFee(current.size, current.fee, std::llround(rateBox->value() * 1e8));
}

void CpfpDialog::update()
{
    const int index = outputBox->currentIndex();
    if (index < 0 || index >= current.outputs.size()) {
        buttonSpeedUp->setEnabled(false);
        return;
    }
    const CpfpParent::Output& output = current.outputs[index];
    const qint64 fee = currentChildFee();
    const qint64 rest = output.amount - fee;
    const qint64 total = fee + std::max<qint64>(0, current.fee);
    childInfo->setText(tr("Child: about %1 bytes, fee %2. Both together: fee %3 for %4 bytes. Back to this wallet: %5.")
                           .arg(CHILD_SIZE).arg(coins(fee), coins(total)).arg(current.size + CHILD_SIZE).arg(coins(std::max<qint64>(0, rest))));
    QString problem;
    if (rest <= 0)
        problem = tr("The coin is too small to pay this fee. Choose a larger coin or a lower rate.");
    else if (rest < 100000)
        problem = tr("Almost all of this coin goes to the fee.");
    setWarning(warning, problem);
    buttonSpeedUp->setEnabled(rest > 0 && strChild.isEmpty());
}

void CpfpDialog::speedUp()
{
    const int index = outputBox->currentIndex();
    if (!backend || index < 0 || index >= current.outputs.size())
        return;
    const CpfpParent::Output& output = current.outputs[index];
    const qint64 fee = currentChildFee();
    QMessageBox box(QMessageBox::Question, tr("Speed up"), tr("Pay %1 in a child transaction so that the parent confirms sooner?").arg(coins(fee)), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("cpfpQuestion");
    box.setInformativeText(tr("%1 goes back to this wallet. This can't be undone.").arg(coins(output.amount - fee)));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    QString child, error;
    if (!backend->send(current.txid, output.vout, output.amount, fee, child, error)) {
        result->setText(tr("Not sent: %1").arg(error));
        result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
        return;
    }
    strChild = child;
    result->setStyleSheet(QString());
    result->setText(tr("Sent the child %1.").arg(child));
    buttonSpeedUp->setEnabled(false);
}
