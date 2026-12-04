// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "walletmanagerdialog.h"

#include "assetwidgets.h"
#include "guiconstants.h"
#include "guiutil.h"

#include "util.h"
#include "utilstrencodings.h"
#include "wallet/wallet.h"

#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QVBoxLayout>

using namespace AssetWidgets;

static const char* SETTING_WALLETS = "startupWallets";
static bool fWalletsFromConfig = false;

CoreWalletManagerBackend::CoreWalletManagerBackend(const std::function<void()>& _restarter) : restarter(_restarter)
{
}

bool CoreWalletManagerBackend::isWalletFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray head = file.read(16);
    if (head.size() < 16)
        return false;
    // The Berkeley DB btree magic at offset 12, in either byte order
    const QByteArray magic = head.mid(12, 4);
    return magic == QByteArray::fromHex("62310500") || magic == QByteArray::fromHex("00053162");
}

QStringList CoreWalletManagerBackend::walletFiles()
{
    QStringList result;
    const QDir dir(GUIUtil::boostPathToQString(GetDataDir()));
    for (const QString& file : dir.entryList(QDir::Files, QDir::Name)) {
        if (file.startsWith("__db") || file == "peers.dat" || file == "banlist.dat" || file == "fee_estimates.dat" || file == "mempool.dat")
            continue;
        if (isWalletFile(dir.filePath(file)))
            result << file;
    }
    return result;
}

QStringList CoreWalletManagerBackend::openWallets()
{
    QStringList result;
    for (CWalletRef wallet : vpwallets)
        result << QString::fromStdString(wallet->GetName());
    return result;
}

QStringList CoreWalletManagerBackend::startupWallets()
{
    return QSettings().value(SETTING_WALLETS).toStringList();
}

void CoreWalletManagerBackend::setStartupWallets(const QStringList& wallets)
{
    QSettings().setValue(SETTING_WALLETS, wallets);
}

bool CoreWalletManagerBackend::walletsFromConfig()
{
    return fWalletsFromConfig;
}

void CoreWalletManagerBackend::restart()
{
    if (restarter)
        restarter();
}

void CoreWalletManagerBackend::applyStartupWallets()
{
    if (!gArgs.GetArgs("-wallet").empty()) {
        // given on the command line or in the configuration file
        fWalletsFromConfig = true;
        return;
    }
    std::vector<std::string> wallets;
    for (const QString& wallet : QSettings().value(SETTING_WALLETS).toStringList())
        if (!wallet.isEmpty())
            wallets.push_back(wallet.toStdString());
    if (!wallets.empty())
        gArgs.ForceSetMultiArg("-wallet", wallets);
}

QStringList CoreWalletManagerBackend::restartArguments(const QStringList& arguments)
{
    QStringList result;
    for (const QString& arg : arguments.mid(1)) {
        if (arg.startsWith("-wallet=") || arg.startsWith("--wallet="))
            continue;
        result << arg;
    }
    return result;
}

QString WalletManagerDialog::checkName(const QString& rawName, const QStringList& existing)
{
    const QString name = rawName.trimmed();
    if (name.isEmpty())
        return tr("Enter a name for the new wallet.");
    if (QString::fromStdString(SanitizeString(name.toStdString(), SAFE_CHARS_FILENAME)) != name || name.contains('/') || name.contains('\\') || name.startsWith('.'))
        return tr("A wallet name is a file name: letters, digits, dots, dashes and underscores.");
    if (existing.contains(name) || existing.contains(name + ".dat"))
        return tr("There is a wallet called %1 already.").arg(name);
    return QString();
}

WalletManagerDialog::WalletManagerDialog(WalletManagerBackend* _backend, const QString& currentWallet, QWidget* parent) :
    QDialog(parent), backend(_backend), current(currentWallet)
{
    setObjectName("walletManagerDialog");
    setWindowTitle(tr("Wallets"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("walletManagerIntro", this);
    intro->setText(tr("The ticked wallets open when the program starts; each gets its own tab of balances, history and settings. "
                      "Wallets are opened, created and closed by a restart: this version of the core can't load or unload one "
                      "while it runs."));
    layout->addWidget(intro);
    list = new QListWidget(this);
    list->setObjectName("walletManagerList");
    list->setAccessibleName(tr("Wallets in the data directory"));
    layout->addWidget(list, 1);

    QHBoxLayout* create = new QHBoxLayout();
    name = line("walletManagerName", tr("Name of a new wallet"), this, false);
    QLabel* nameLabel = new QLabel(tr("&New wallet:"), this);
    nameLabel->setBuddy(name);
    buttonCreate = button("buttonCreateWallet", tr("C&reate"), tr("Add a new wallet; it is made at the restart, and asks for its words to be written down"), this);
    create->addWidget(nameLabel);
    create->addWidget(name, 1);
    create->addWidget(buttonCreate);
    layout->addLayout(create);
    status = text("walletManagerStatus", this);
    layout->addWidget(status);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttonApply = button("buttonApplyWallets", tr("Restart with &these wallets"), tr("Keep the choice and restart the program"), this);
    QPushButton* close = button("buttonCloseWalletManager", tr("Close"), tr("Close this window without restarting; the choice applies at the next start"), this);
    buttons->addStretch();
    buttons->addWidget(buttonApply);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(name, SIGNAL(textChanged(QString)), this, SLOT(changed()));
    connect(name, SIGNAL(returnPressed()), this, SLOT(createClicked()));
    connect(buttonCreate, SIGNAL(clicked()), this, SLOT(createClicked()));
    connect(buttonApply, SIGNAL(clicked()), this, SLOT(applyClicked()));
    connect(list, &QListWidget::itemChanged, this, &WalletManagerDialog::changed);
    connect(close, &QPushButton::clicked, [this]() {
        if (backend && chosenWallets() != backend->startupWallets() && !chosenWallets().isEmpty())
            backend->setStartupWallets(chosenWallets());
        reject();
    });
    resize(560, 420);
    load();
}

void WalletManagerDialog::load()
{
    list->blockSignals(true);
    list->clear();
    const QStringList open = backend->openWallets();
    QStringList startup = backend->startupWallets();
    if (startup.isEmpty())
        startup = open;
    QStringList names = backend->walletFiles();
    for (const QString& wallet : open + startup + created)
        if (!names.contains(wallet))
            names << wallet;
    for (const QString& wallet : names) {
        QString text = wallet;
        if (open.contains(wallet))
            text += " - " + tr("open");
        if (created.contains(wallet))
            text += " - " + tr("new, made at the restart");
        QListWidgetItem* item = new QListWidgetItem(text, list);
        item->setData(Qt::UserRole, wallet);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(startup.contains(wallet) || created.contains(wallet) ? Qt::Checked : Qt::Unchecked);
    }
    list->blockSignals(false);
    changed();
}

QStringList WalletManagerDialog::chosenWallets() const
{
    QStringList result;
    for (int i = 0; i < list->count(); i++)
        if (list->item(i)->checkState() == Qt::Checked)
            result << list->item(i)->data(Qt::UserRole).toString();
    return result;
}

void WalletManagerDialog::setFocusOn(Focus focus)
{
    if (focus == FocusCreate) {
        name->setFocus();
        return;
    }
    list->setFocus();
    for (int i = 0; i < list->count(); i++) {
        if (list->item(i)->data(Qt::UserRole).toString() == current) {
            list->setCurrentRow(i);
            if (focus == FocusClose && chosenWallets().size() > 1)
                list->item(i)->setCheckState(Qt::Unchecked);
        }
    }
}

void WalletManagerDialog::changed()
{
    QStringList existing;
    for (int i = 0; i < list->count(); i++)
        existing << list->item(i)->data(Qt::UserRole).toString();
    const QString problem = name->text().trimmed().isEmpty() ? QString() : checkName(name->text(), existing);
    buttonCreate->setEnabled(!name->text().trimmed().isEmpty() && problem.isEmpty());
    const QStringList chosen = chosenWallets();
    buttonApply->setEnabled(!chosen.isEmpty() && !backend->walletsFromConfig());
    status->setStyleSheet(QString());
    if (!problem.isEmpty()) {
        status->setText(problem);
        status->setStyleSheet(STRING_LABEL_COLOR_WARNING);
    } else if (backend->walletsFromConfig()) {
        status->setText(tr("The wallets are given by -wallet on the command line or in the configuration file; change them there."));
        status->setStyleSheet(STRING_LABEL_COLOR_WARNING);
    } else if (chosen.isEmpty()) {
        status->setText(tr("Tick at least one wallet."));
    } else if (QSet<QString>::fromList(chosen) == QSet<QString>::fromList(backend->openWallets())) {
        status->setText(tr("These are the wallets open now."));
    } else {
        status->setText(tr("At the restart: %1.").arg(chosen.join(", ")));
    }
}

void WalletManagerDialog::createClicked()
{
    QStringList existing;
    for (int i = 0; i < list->count(); i++)
        existing << list->item(i)->data(Qt::UserRole).toString();
    if (!checkName(name->text(), existing).isEmpty())
        return;
    QString file = name->text().trimmed();
    if (!file.endsWith(".dat"))
        file += ".dat";
    QStringList keep = chosenWallets();
    created << file;
    backend->setStartupWallets(keep << file);
    name->clear();
    load();
}

void WalletManagerDialog::applyClicked()
{
    const QStringList chosen = chosenWallets();
    if (chosen.isEmpty() || backend->walletsFromConfig())
        return;
    QMessageBox box(QMessageBox::Question, tr("Restart"), tr("Restart the program with %1?").arg(chosen.join(", ")), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("walletManagerRestartQuestion");
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    backend->setStartupWallets(chosen);
    backend->restart();
    accept();
}
