// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "labelsdialog.h"

#include "assetwidgets.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"

#include "base58.h"
#include "validation.h"
#include "wallet/wallet.h"
#include "wallet/walletdb.h"

#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

namespace Bip329 {

static const QStringList TYPES = {"tx", "addr", "pubkey", "input", "output", "xpub"};

QList<Bip329Label> parse(const QString& text, int& skipped)
{
    QList<Bip329Label> result;
    skipped = 0;
    for (const QString& rawLine : text.split('\n')) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty())
            continue;
        UniValue record;
        if (!record.read(line.toStdString()) || !record.isObject()) {
            skipped++;
            continue;
        }
        const UniValue& type = find_value(record, "type");
        const UniValue& ref = find_value(record, "ref");
        const UniValue& label = find_value(record, "label");
        const UniValue& origin = find_value(record, "origin");
        const UniValue& spendable = find_value(record, "spendable");
        if (!type.isStr() || !ref.isStr() || ref.get_str().empty() || !TYPES.contains(QString::fromStdString(type.get_str())) ||
            !(label.isNull() || label.isStr()) || !(origin.isNull() || origin.isStr()) || !(spendable.isNull() || spendable.isBool())) {
            skipped++;
            continue;
        }
        Bip329Label entry;
        entry.type = QString::fromStdString(type.get_str());
        entry.ref = QString::fromStdString(ref.get_str());
        entry.label = label.isStr() ? QString::fromStdString(label.get_str()) : QString();
        entry.origin = origin.isStr() ? QString::fromStdString(origin.get_str()) : QString();
        entry.spendable = spendable.isBool() ? (spendable.get_bool() ? 1 : 0) : -1;
        result << entry;
    }
    return result;
}

QString format(const QList<Bip329Label>& labels)
{
    QString text;
    for (const Bip329Label& entry : labels) {
        UniValue record(UniValue::VOBJ);
        record.pushKV("type", entry.type.toStdString());
        record.pushKV("ref", entry.ref.toStdString());
        if (!entry.label.isEmpty() || entry.spendable < 0)
            record.pushKV("label", entry.label.toStdString());
        if (!entry.origin.isEmpty())
            record.pushKV("origin", entry.origin.toStdString());
        if (entry.spendable >= 0)
            record.pushKV("spendable", UniValue(entry.spendable == 1));
        text += QString::fromStdString(record.write()) + "\n";
    }
    return text;
}

} // namespace Bip329

CoreLabelBackend::CoreLabelBackend(CWallet* _wallet) : wallet(_wallet)
{
}

QList<Bip329Label> CoreLabelBackend::labels()
{
    QList<Bip329Label> result;
    if (!wallet)
        return result;
    LOCK2(cs_main, wallet->cs_wallet);
    for (const auto& item : wallet->mapAddressBook) {
        if (item.second.name.empty())
            continue;
        Bip329Label entry;
        entry.type = "addr";
        entry.ref = QString::fromStdString(EncodeDestination(item.first));
        entry.label = QString::fromStdString(item.second.name);
        result << entry;
    }
    for (const auto& item : wallet->mapWallet) {
        auto comment = item.second.mapValue.find("comment");
        if (comment == item.second.mapValue.end() || comment->second.empty())
            continue;
        Bip329Label entry;
        entry.type = "tx";
        entry.ref = QString::fromStdString(item.first.GetHex());
        entry.label = QString::fromStdString(comment->second);
        result << entry;
    }
    std::vector<COutPoint> locked;
    wallet->ListLockedCoins(locked);
    for (const COutPoint& outpoint : locked) {
        Bip329Label entry;
        entry.type = "output";
        entry.ref = QString::fromStdString(outpoint.hash.GetHex()) + ":" + QString::number(outpoint.n);
        entry.spendable = 0;
        result << entry;
    }
    return result;
}

Bip329Counts CoreLabelBackend::apply(const QList<Bip329Label>& labels, bool fOverwrite)
{
    Bip329Counts counts;
    if (!wallet)
        return counts;
    LOCK2(cs_main, wallet->cs_wallet);
    CWalletDB walletdb(wallet->GetDBHandle());
    for (const Bip329Label& entry : labels) {
        if (entry.type == "addr") {
            const CTxDestination dest = DecodeDestination(entry.ref.toStdString());
            if (!IsValidDestination(dest)) {
                counts.unknown++;
                continue;
            }
            auto it = wallet->mapAddressBook.find(dest);
            const bool fKnown = it != wallet->mapAddressBook.end();
            if (fKnown && !it->second.name.empty() && !fOverwrite)
                continue;
            if (fKnown && it->second.name == entry.label.toStdString())
                continue;
            // A new entry: a receiving address if it is ours, else one to send to
            const std::string purpose = fKnown ? it->second.purpose : (::IsMine(*wallet, dest) ? "receive" : "send");
            wallet->SetAddressBook(dest, entry.label.toStdString(), purpose);
            counts.addresses++;
        } else if (entry.type == "tx") {
            uint256 hash;
            hash.SetHex(entry.ref.toStdString());
            auto it = wallet->mapWallet.find(hash);
            if (entry.ref.size() != 64 || it == wallet->mapWallet.end()) {
                counts.unknown++;
                continue;
            }
            std::string& comment = it->second.mapValue["comment"];
            if ((!comment.empty() && !fOverwrite) || comment == entry.label.toStdString())
                continue;
            comment = entry.label.toStdString();
            walletdb.WriteTx(it->second);
            counts.transactions++;
        } else if (entry.type == "output") {
            const int colon = entry.ref.lastIndexOf(':');
            bool fN = false;
            const unsigned int n = colon > 0 ? entry.ref.mid(colon + 1).toUInt(&fN) : 0;
            uint256 hash;
            hash.SetHex(entry.ref.left(colon).toStdString());
            auto it = wallet->mapWallet.find(hash);
            if (!fN || it == wallet->mapWallet.end() || n >= it->second.tx->vout.size()) {
                counts.unknown++;
                continue;
            }
            if (entry.spendable < 0)
                continue;   // an output label: the wallet keeps none
            const COutPoint outpoint(hash, n);
            if (entry.spendable == 0 && !wallet->IsLockedCoin(hash, n))
                wallet->LockCoin(outpoint);
            else if (entry.spendable == 1 && wallet->IsLockedCoin(hash, n))
                wallet->UnlockCoin(outpoint);
            else
                continue;
            counts.outputs++;
        } else {
            counts.unsupported++;
        }
    }
    return counts;
}

LabelsDialog::LabelsDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent)
{
    setObjectName("labelsDialog");
    setWindowTitle(tr("Labels"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("labelsIntro", this);
    intro->setText(tr("Move labels to and from other wallets in the BIP329 format (a JSON object per line), which Electrum, Sparrow "
                      "and others read: the labels of addresses, the comments of transactions and which coins are locked. Locked "
                      "coins stay locked until the wallet is closed, as with lockunspent."));
    layout->addWidget(intro);
    summary = text("labelsSummary", this);
    layout->addWidget(summary);
    result = text("labelsResult", this);
    layout->addWidget(result);
    layout->addStretch();
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonExport = button("buttonExportLabels", tr("&Export..."), tr("Write the labels of this wallet to a file"), this);
    buttonImport = button("buttonImportLabels", tr("&Import..."), tr("Read labels from a file into this wallet"), this);
    QPushButton* close = button("buttonCloseLabels", tr("Close"), tr("Close this window"), this);
    if (platformStyle->getImagesOnButtons()) {
        buttonExport->setIcon(platformStyle->SingleColorIcon(":/icons/export"));
        buttonImport->setIcon(platformStyle->SingleColorIcon(":/icons/open"));
    }
    buttons->addWidget(buttonExport);
    buttons->addWidget(buttonImport);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(buttonExport, SIGNAL(clicked()), this, SLOT(exportClicked()));
    connect(buttonImport, SIGNAL(clicked()), this, SLOT(importClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(560, 260);
    setBackend(nullptr);
}

void LabelsDialog::setBackend(LabelBackend* _backend)
{
    backend = _backend;
    buttonExport->setEnabled(backend);
    buttonImport->setEnabled(backend);
    if (!backend) {
        summary->clear();
        return;
    }
    int addresses = 0, transactions = 0, outputs = 0;
    for (const Bip329Label& entry : backend->labels()) {
        addresses += entry.type == "addr";
        transactions += entry.type == "tx";
        outputs += entry.type == "output";
    }
    summary->setText(tr("This wallet has %1 address labels, %2 transaction labels and %3 locked coins.").arg(addresses).arg(transactions).arg(outputs));
}

void LabelsDialog::showResult(const QString& text, bool fError)
{
    result->setText(text);
    result->setStyleSheet(fError ? STRING_LABEL_COLOR_WARNING : QString());
}

bool LabelsDialog::exportTo(const QString& path)
{
    if (!backend)
        return false;
    const QList<Bip329Label> labels = backend->labels();
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(Bip329::format(labels).toUtf8()) < 0) {
        showResult(tr("The file can't be written: %1").arg(file.errorString()), true);
        return false;
    }
    showResult(tr("Wrote %1 labels.").arg(labels.size()), false);
    return true;
}

bool LabelsDialog::importFrom(const QString& path, bool fOverwrite)
{
    if (!backend)
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024) {
        showResult(tr("The file can't be read: %1").arg(file.isOpen() ? tr("it is too large") : file.errorString()), true);
        return false;
    }
    int skipped = 0;
    const QList<Bip329Label> labels = Bip329::parse(QString::fromUtf8(file.readAll()), skipped);
    if (labels.isEmpty()) {
        showResult(tr("There is no BIP329 label in this file."), true);
        return false;
    }
    const Bip329Counts counts = backend->apply(labels, fOverwrite);
    QStringList parts;
    parts << tr("Changed %1 address labels, %2 transaction labels and %3 coins.").arg(counts.addresses).arg(counts.transactions).arg(counts.outputs);
    if (counts.unknown)
        parts << tr("%1 are for addresses or transactions that this wallet doesn't have.").arg(counts.unknown);
    if (counts.unsupported)
        parts << tr("%1 are of kinds this wallet keeps no label for (keys, inputs, xpubs).").arg(counts.unsupported);
    if (skipped)
        parts << tr("%1 lines are not valid records.").arg(skipped);
    showResult(parts.join(" "), false);
    setBackend(backend);
    return true;
}

void LabelsDialog::exportClicked()
{
    const QString path = GUIUtil::getSaveFileName(this, tr("Export labels"), QString(), tr("BIP329 labels (*.jsonl)"), nullptr);
    if (!path.isEmpty())
        exportTo(path);
}

void LabelsDialog::importClicked()
{
    const QString path = GUIUtil::getOpenFileName(this, tr("Import labels"), QString(), tr("BIP329 labels (*.jsonl *.json *.txt);;All files (*)"), nullptr);
    if (path.isEmpty())
        return;
    QMessageBox box(QMessageBox::Question, tr("Import labels"), tr("Replace labels that this wallet has already?"), QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, this);
    box.setObjectName("labelsOverwriteQuestion");
    box.setInformativeText(tr("No keeps the labels of this wallet and only adds the missing ones."));
    box.setDefaultButton(QMessageBox::No);
    const int answer = box.exec();
    if (answer == QMessageBox::Cancel)
        return;
    importFrom(path, answer == QMessageBox::Yes);
}
