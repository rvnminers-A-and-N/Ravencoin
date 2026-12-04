// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "transactiondetail.h"

#include "assetwidgets.h"
#include "guiutil.h"
#include "psbtdialog.h"

#include "assets/assets.h"
#include "base58.h"
#include "chainparams.h"
#include "core_io.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace AssetWidgets;

CoreTransactionDetailBackend::CoreTransactionDetailBackend(CWallet* _wallet) : wallet(_wallet)
{
}

static QString OutputType(const CTxOut& out, std::string& asset, CAmount& assetAmount)
{
    CAssetOutputEntry data;
    if (GetAssetData(out.scriptPubKey, data, true)) {
        asset = data.assetName;
        assetAmount = data.nAmount;
        switch (data.type) {
        case TX_NEW_ASSET: return IsAssetNameAnOwner(data.assetName) ? QObject::tr("issue owner token") : QObject::tr("issue");
        case TX_REISSUE_ASSET: return QObject::tr("reissue");
        case TX_TRANSFER_ASSET: return data.message.empty() ? QObject::tr("transfer") : QObject::tr("transfer with message");
        default: break;
        }
        return QObject::tr("asset");
    }
    if (out.scriptPubKey.IsNullAssetVerifierTxDataScript())
        return QObject::tr("verifier");
    if (out.scriptPubKey.IsNullAsset())
        return QObject::tr("tag or freeze");
    if (out.scriptPubKey.IsUnspendable())
        return QObject::tr("data");
    return QObject::tr("payment");
}

bool CoreTransactionDetailBackend::detail(const QString& txid, TxDetail& detail, QString& error)
{
    if (!wallet)
        return false;
    uint256 hash;
    hash.SetHex(txid.toStdString());
    LOCK2(cs_main, wallet->cs_wallet);
    auto it = wallet->mapWallet.find(hash);
    if (it == wallet->mapWallet.end()) {
        error = QObject::tr("The transaction is not in this wallet");
        return false;
    }
    const CWalletTx& wtx = it->second;
    const CTransaction& tx = *wtx.tx;
    detail = TxDetail();
    detail.txid = QString::fromStdString(tx.GetHash().GetHex());
    detail.hex = QString::fromStdString(EncodeHexTx(tx));
    detail.size = ::GetSerializeSize(tx, SER_NETWORK, PROTOCOL_VERSION);
    detail.confirmations = wtx.GetDepthInMainChain();
    detail.fCoinbase = tx.IsCoinBase();

    bool fAllKnown = !tx.IsCoinBase();
    CAmount nIn = 0, nOut = 0;
    for (const CTxIn& in : tx.vin) {
        TxDetailInput input;
        if (tx.IsCoinBase()) {
            detail.inputs << input;
            continue;
        }
        input.outpoint = QString::fromStdString(in.prevout.hash.GetHex()) + ":" + QString::number(in.prevout.n);
        CTransactionRef prev;
        auto mine = wallet->mapWallet.find(in.prevout.hash);
        if (mine != wallet->mapWallet.end()) {
            prev = mine->second.tx;
        } else {
            uint256 hashBlock;
            if (!GetTransaction(in.prevout.hash, prev, GetParams().GetConsensus(), hashBlock, true))
                prev.reset();
        }
        if (prev && in.prevout.n < prev->vout.size()) {
            const CTxOut& spent = prev->vout[in.prevout.n];
            input.amount = spent.nValue;
            nIn += spent.nValue;
            CTxDestination dest;
            if (ExtractDestination(spent.scriptPubKey, dest))
                input.address = QString::fromStdString(EncodeDestination(dest));
            std::string name;
            CAmount amount = 0;
            if (GetAssetInfoFromScript(spent.scriptPubKey, name, amount)) {
                input.asset = QString::fromStdString(name);
                input.assetAmount = amount;
            }
            input.fMine = wallet->IsMine(spent) != ISMINE_NO;
        } else {
            fAllKnown = false;
        }
        detail.inputs << input;
    }
    for (unsigned int n = 0; n < tx.vout.size(); n++) {
        const CTxOut& out = tx.vout[n];
        TxDetailOutput output;
        output.n = n;
        output.amount = out.nValue;
        nOut += out.nValue;
        CTxDestination dest;
        if (ExtractDestination(out.scriptPubKey, dest))
            output.address = QString::fromStdString(EncodeDestination(dest));
        std::string name;
        CAmount amount = 0;
        output.type = OutputType(out, name, amount);
        output.asset = QString::fromStdString(name);
        output.assetAmount = amount;
        output.fMine = wallet->IsMine(out) != ISMINE_NO;
        output.fChange = output.fMine && wallet->IsChange(out);
        detail.outputs << output;
    }
    if (fAllKnown)
        detail.fee = nIn - nOut;
    return true;
}

TransactionDetailWidget::TransactionDetailWidget(QWidget* parent) : QWidget(parent)
{
    setObjectName("transactionDetail");
    QVBoxLayout* layout = new QVBoxLayout(this);
    summary = text("txSummary", this);
    layout->addWidget(summary);
    error = warning("txError", this);
    layout->addWidget(error);

    auto makeTable = [this](const char* name, const QString& title, const QStringList& headers) {
        QTableWidget* table = new QTableWidget(0, headers.size(), this);
        table->setObjectName(name);
        table->setAccessibleName(title);
        table->setHorizontalHeaderLabels(headers);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->verticalHeader()->hide();
        table->horizontalHeader()->setStretchLastSection(true);
        table->setWordWrap(false);
        return table;
    };
    layout->addWidget(new QLabel(tr("Inputs"), this));
    inputs = makeTable("txInputs", tr("Inputs"), {tr("Coin spent"), tr("Address"), tr("Amount"), tr("Asset")});
    layout->addWidget(inputs, 1);
    layout->addWidget(new QLabel(tr("Outputs"), this));
    outputs = makeTable("txOutputs", tr("Outputs"), {tr("#"), tr("Address"), tr("Amount"), tr("Asset"), tr("What it does")});
    layout->addWidget(outputs, 1);

    QLabel* hexTitle = new QLabel(tr("Raw &transaction"), this);
    layout->addWidget(hexTitle);
    hex = new QPlainTextEdit(this);
    hex->setObjectName("txHex");
    hex->setReadOnly(true);
    hex->setFont(GUIUtil::fixedPitchFont());
    hex->setMaximumHeight(hex->fontMetrics().lineSpacing() * 4 + 12);
    hex->setTabChangesFocus(true);
    hexTitle->setBuddy(hex);
    layout->addWidget(hex);

    QHBoxLayout* buttons = new QHBoxLayout();
    QPushButton* copyId = button("buttonCopyTxid", tr("Copy &ID"), tr("Copy the transaction ID"), this);
    QPushButton* copyHexButton = button("buttonCopyRaw", tr("Copy &raw"), tr("Copy the raw transaction in hex"), this);
    QPushButton* copyRow = button("buttonCopyRow", tr("Copy &address"), tr("Copy the address of the selected input or output"), this);
    buttons->addWidget(copyId);
    buttons->addWidget(copyHexButton);
    buttons->addWidget(copyRow);
    buttons->addStretch();
    layout->addLayout(buttons);
    connect(copyId, SIGNAL(clicked()), this, SLOT(copyTxid()));
    connect(copyHexButton, SIGNAL(clicked()), this, SLOT(copyHex()));
    connect(copyRow, SIGNAL(clicked()), this, SLOT(copySelected()));
    connect(inputs, &QTableWidget::itemSelectionChanged, [this]() {
        if (!inputs->selectedItems().isEmpty())
            outputs->clearSelection();
    });
    connect(outputs, &QTableWidget::itemSelectionChanged, [this]() {
        if (!outputs->selectedItems().isEmpty())
            inputs->clearSelection();
    });
}

QString TransactionDetailWidget::coins(qint64 amount) const
{
    return coinFormatter ? coinFormatter(amount) : PsbtDialog::formatAsset(amount);
}

bool TransactionDetailWidget::load(TransactionDetailBackend* backend, const QString& txid)
{
    TxDetail detail;
    QString message;
    if (!backend || !backend->detail(txid, detail, message)) {
        setWarning(error, tr("The transaction can't be read: %1").arg(message));
        return false;
    }
    setDetail(detail);
    return true;
}

void TransactionDetailWidget::setDetail(const TxDetail& detail)
{
    current = detail;
    setWarning(error, QString());
    auto cell = [](QTableWidget* table, int row, int column, const QString& value, bool fRight = false) {
        QTableWidgetItem* item = new QTableWidgetItem(value);
        item->setToolTip(value);
        if (fRight)
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table->setItem(row, column, item);
    };
    inputs->setRowCount(0);
    for (int i = 0; i < detail.inputs.size(); i++) {
        const TxDetailInput& in = detail.inputs[i];
        inputs->insertRow(i);
        cell(inputs, i, 0, in.outpoint.isEmpty() ? tr("new coins of the block") : in.outpoint);
        cell(inputs, i, 1, in.address + (in.fMine ? " " + tr("(this wallet)") : QString()));
        cell(inputs, i, 2, in.outpoint.isEmpty() ? QString() : in.amount < 0 ? tr("(not known)") : coins(in.amount), true);
        cell(inputs, i, 3, in.asset.isEmpty() ? QString() : PsbtDialog::formatAsset(in.assetAmount) + " " + in.asset);
    }
    outputs->setRowCount(0);
    for (int i = 0; i < detail.outputs.size(); i++) {
        const TxDetailOutput& out = detail.outputs[i];
        outputs->insertRow(i);
        cell(outputs, i, 0, QString::number(out.n), true);
        QString address = out.address;
        if (out.fChange)
            address += " " + tr("(change)");
        else if (out.fMine)
            address += " " + tr("(this wallet)");
        cell(outputs, i, 1, address);
        cell(outputs, i, 2, coins(out.amount), true);
        cell(outputs, i, 3, out.asset.isEmpty() ? QString() : PsbtDialog::formatAsset(out.assetAmount) + " " + out.asset);
        cell(outputs, i, 4, out.type);
    }
    inputs->resizeColumnsToContents();
    outputs->resizeColumnsToContents();
    hex->setPlainText(detail.hex);

    QStringList lines;
    lines << tr("Transaction ID: %1").arg(detail.txid);
    QStringList facts;
    facts << tr("%n byte(s)", "", detail.size);
    if (detail.fCoinbase)
        facts << tr("new coins, no fee");
    else if (detail.fee >= 0)
        facts << tr("fee %1 (%2/kB)").arg(coins(detail.fee), coins(detail.feeRate()));
    else
        facts << tr("fee not known: a spent output isn't in this wallet (start with -txindex to see it)");
    facts << tr("%n confirmation(s)", "", std::max(0, detail.confirmations));
    lines << facts.join(", ");
    summary->setText(lines.join("\n"));
}

QString TransactionDetailWidget::tableText(bool fInputs) const
{
    const QTableWidget* table = fInputs ? inputs : outputs;
    QStringList rows;
    for (int r = 0; r < table->rowCount(); r++) {
        QStringList cells;
        for (int c = 0; c < table->columnCount(); c++)
            cells << (table->item(r, c) ? table->item(r, c)->text() : QString());
        rows << cells.join(" | ");
    }
    return QString(rows.join("\n")).remove(QChar(0x2009));
}

void TransactionDetailWidget::copyTxid()
{
    GUIUtil::setClipboard(current.txid);
}

void TransactionDetailWidget::copyHex()
{
    GUIUtil::setClipboard(current.hex);
}

void TransactionDetailWidget::copySelected()
{
    int row = -1;
    if (!inputs->selectedItems().isEmpty()) {
        row = inputs->selectedItems().first()->row();
        if (row < current.inputs.size())
            GUIUtil::setClipboard(current.inputs[row].address);
    } else if (!outputs->selectedItems().isEmpty()) {
        row = outputs->selectedItems().first()->row();
        if (row < current.outputs.size())
            GUIUtil::setClipboard(current.outputs[row].address);
    }
}
