// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "walletinfodialog.h"

#include "assetwidgets.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"

#include <QDateTime>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

QString WalletInfoData::receivingPath() const
{
    if (kind == HD44)
        return QString("m/44'/%1'/0'/0/n").arg(coinType);
    if (kind == HD)
        return "m/0'/0'/n'";
    return QString();
}

QString WalletInfoData::changePath() const
{
    if (kind == HD44)
        return QString("m/44'/%1'/0'/1/n").arg(coinType);
    if (kind == HD)
        return keypoolInternal >= 0 ? "m/0'/1'/n'" : "m/0'/0'/n'";
    return QString();
}

WalletInfoDialog::WalletInfoDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent)
{
    setObjectName("walletInfoDialog");
    setWindowTitle(tr("Wallet information"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    layout->addLayout(form);
    addRow("infoName", tr("Name"));
    addRow("infoKind", tr("Type"));
    addRow("infoSeed", tr("Seed ID"), true);
    addRow("infoReceivingPath", tr("Receiving keys"), true);
    addRow("infoChangePath", tr("Change keys"), true);
    addRow("infoKeypool", tr("Keys made in advance"));
    addRow("infoEncryption", tr("Encryption"));
    addRow("infoWatchOnly", tr("Watch-only"));
    addRow("infoTransactions", tr("Transactions"));
    addRow("infoVersion", tr("Wallet version"));
    addRow("infoFile", tr("File"), true);

    error = AssetWidgets::warning("infoError", this);
    layout->addWidget(error);
    QLabel* backup = AssetWidgets::text("infoBackup", this);
    backup->setText(tr("The seed ID names the seed without showing it. Two wallets with the same seed ID make the same keys. "
                       "A backup of the file or of the 12 words is still needed: the ID can't bring the keys back."));
    layout->addWidget(backup);
    layout->addStretch();

    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addStretch();
    QPushButton* refreshButton = AssetWidgets::button("buttonRefreshInfo", tr("&Refresh"), tr("Read the wallet again"), this);
    QPushButton* close = AssetWidgets::button("buttonCloseInfo", tr("Close"), tr("Close this window"), this);
    buttons->addWidget(refreshButton);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(refreshButton, SIGNAL(clicked()), this, SLOT(refresh()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(640, 460);
}

void WalletInfoDialog::addRow(const QString& name, const QString& label, bool fCopy)
{
    QLabel* value = AssetWidgets::text(name, this);
    value->setAccessibleName(label);
    values[name] = value;
    QWidget* field = value;
    if (fCopy) {
        field = new QWidget(this);
        QHBoxLayout* row = new QHBoxLayout(field);
        row->setContentsMargins(0, 0, 0, 0);
        value->setFont(GUIUtil::fixedPitchFont());
        row->addWidget(value, 1);
        QToolButton* copy = new QToolButton(field);
        copy->setObjectName(name + "Copy");
        copy->setText(tr("Copy"));
        copy->setToolTip(tr("Copy %1").arg(label.toLower()));
        copy->setAccessibleName(copy->toolTip());
        row->addWidget(copy);
        connect(copy, &QToolButton::clicked, [value]() { GUIUtil::setClipboard(value->text()); });
    }
    QLabel* title = new QLabel(label + ":", this);
    form->addRow(title, field);
}

QString WalletInfoDialog::value(const QString& name) const
{
    return values.contains(name) ? values[name]->text() : QString();
}

void WalletInfoDialog::setBackend(WalletInfoBackend* _backend)
{
    backend = _backend;
    refresh();
}

void WalletInfoDialog::refresh()
{
    WalletInfoData data;
    QString message;
    if (!backend || !backend->info(data, message)) {
        AssetWidgets::setWarning(error, tr("The wallet can't be read: %1").arg(message));
        return;
    }
    AssetWidgets::setWarning(error, QString());
    values["infoName"]->setText(data.name.isEmpty() ? tr("(default wallet)") : data.name);
    switch (data.kind) {
    case WalletInfoData::HD44:
        values["infoKind"]->setText(tr("HD, from 12 words (BIP39 and BIP44)"));
        break;
    case WalletInfoData::HD:
        values["infoKind"]->setText(tr("HD, from a seed (BIP32)"));
        break;
    case WalletInfoData::NotHD:
        values["infoKind"]->setText(tr("Not HD: every key is made on its own, so back up the file after new addresses"));
        break;
    }
    values["infoSeed"]->setText(data.seedId.isEmpty() ? tr("none") : data.seedId);
    values["infoReceivingPath"]->setText(data.receivingPath().isEmpty() ? tr("none") : data.receivingPath());
    values["infoChangePath"]->setText(data.changePath().isEmpty() ? tr("none") : data.changePath());
    QString keypool = data.keypoolInternal >= 0 ? tr("%1 receiving, %2 change").arg(data.keypool).arg(data.keypoolInternal) : tr("%1").arg(data.keypool);
    if (data.keypoolOldest > 0)
        keypool += " " + tr("(oldest made %1)").arg(GUIUtil::dateTimeStr(data.keypoolOldest));
    values["infoKeypool"]->setText(keypool);
    QString encryption = tr("not encrypted");
    if (data.fEncrypted)
        encryption = data.unlockedUntil > 0 ? tr("encrypted, unlocked until %1").arg(GUIUtil::dateTimeStr(data.unlockedUntil)) : tr("encrypted, locked");
    values["infoEncryption"]->setText(encryption);
    values["infoWatchOnly"]->setText(data.fWatchOnly ? tr("has addresses it watches without keys") : tr("no"));
    values["infoTransactions"]->setText(QString::number(data.transactions));
    values["infoVersion"]->setText(QString::number(data.version));
    values["infoFile"]->setText(data.file);
}
