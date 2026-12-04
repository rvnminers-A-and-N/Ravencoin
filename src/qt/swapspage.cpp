// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include "config/raven-config.h"
#endif

#include "swapspage.h"

#include "assetwidgets.h"
#include "chainparams.h"
#include "chainparamsbase.h"
#include "guiutil.h"
#include "httpswapsbackend.h"
#include "platformstyle.h"
#include "policy/feerate.h"
#include "rpc/protocol.h"
#include "util.h"
#include "validation.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegExp>
#include <QSettings>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <univalue.h>

#include <algorithm>
#include <cmath>

#ifdef USE_QRCODE
#include <qrencode.h>
#endif

using namespace AssetWidgets;

const char* const SwapsPage::ADDRESS_LABEL = "Lightning swap";

namespace {

const int QR_SIZE = 220;

QTableWidget* makeTable(const QString& name, const QString& title, const QStringList& columns, QWidget* parent)
{
    QTableWidget* table = new QTableWidget(0, columns.size(), parent);
    table->setObjectName(name);
    table->setAccessibleName(title);
    table->setHorizontalHeaderLabels(columns);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setTabKeyNavigation(false);
    return table;
}

void setRow(QTableWidget* table, int row, const QString& id, const QStringList& cells)
{
    for (int column = 0; column < cells.size(); column++) {
        QTableWidgetItem* item = new QTableWidgetItem(cells[column]);
        item->setData(Qt::UserRole, id);
        table->setItem(row, column, item);
    }
}

QString selectedId(const QTableWidget* table)
{
    const QList<QTableWidgetItem*> items = table->selectedItems();
    return items.isEmpty() ? QString() : items.first()->data(Qt::UserRole).toString();
}

QString shortId(const QString& id)
{
    return id.size() > 16 ? id.left(8) + QString::fromUtf8("\xe2\x80\xa6") + id.right(4) : id;
}

}

CoreSwapsWallet::CoreSwapsWallet(const CoreCaller& caller) : call(caller)
{
}

QString CoreSwapsWallet::chain() const
{
    return CURRENCY_UNIT == "EVR" ? "evrmore" : "ravencoin";
}

QString CoreSwapsWallet::networkName(const QString& id)
{
    if (id == "main")
        return "mainnet";
    if (id == "test")
        return "testnet";
    return id;
}

QString CoreSwapsWallet::network() const
{
    return networkName(QString::fromStdString(GetParams().NetworkIDString()));
}

bool CoreSwapsWallet::hasAddressIndex() const
{
    return fAddressIndex;
}

bool CoreSwapsWallet::hasAssetIndex() const
{
    return fAssetIndex;
}

bool CoreSwapsWallet::newAddress(const QString& label, QString& address, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    params.push_back(label.toStdString());
    if (!call("getnewaddress", params, reply, error))
        return false;
    if (!reply.isStr() || reply.get_str().empty()) {
        error = QObject::tr("The wallet gave no address");
        return false;
    }
    address = QString::fromStdString(reply.get_str());
    return true;
}

bool CoreSwapsWallet::nodeRpc(QString& url, QString& user, QString& password, QString& error) const
{
    // The node answers RPC only with -server; the graphical wallet does not set it on its own
    if (!gArgs.GetBoolArg("-server", false)) {
        error = QObject::tr("This wallet runs without -server, so a swap daemon can't ask its node. Restart the wallet with -server -addressindex -assetindex.");
        return false;
    }
    url = QString("http://127.0.0.1:%1/").arg(gArgs.GetArg("-rpcport", BaseParams().RPCPort()));
    if (!gArgs.GetArg("-rpcpassword", "").empty()) {
        user = QString::fromStdString(gArgs.GetArg("-rpcuser", ""));
        password = QString::fromStdString(gArgs.GetArg("-rpcpassword", ""));
        return true;
    }
    std::string cookie;
    const size_t colon = GetAuthCookie(&cookie) ? cookie.find(':') : std::string::npos;
    if (colon == std::string::npos) {
        error = QObject::tr("The node of this wallet has no RPC password and has not written its .cookie file.");
        return false;
    }
    user = QString::fromStdString(cookie.substr(0, colon));
    password = QString::fromStdString(cookie.substr(colon + 1));
    return true;
}

bool CoreSwapsWallet::checkAddress(const QString& text, bool& fValid, bool& fMine, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    params.push_back(text.toStdString());
    if (!call("validateaddress", params, reply, error))
        return false;
    fValid = reply.isObject() && find_value(reply, "isvalid").isTrue();
    fMine = fValid && find_value(reply, "ismine").isTrue();
    return true;
}

bool CoreSwapsWallet::resolveName(const QString& name, QString& address, QStringList& warnings, QString& error)
{
    UniValue params(UniValue::VARR), reply;
    params.push_back(name.toStdString());
    QString why;
    if (!call("resolvename", params, reply, why)) {
        // A node without names (feat/names) does not know the call
        error = why.contains("Method not found") ? QObject::tr("This node does not know names (resolvename), so give an address") : why;
        return false;
    }
    const UniValue& value = find_value(reply, "address");
    if (!value.isStr() || value.get_str().empty()) {
        error = QObject::tr("The name %1 points to no address").arg(name);
        return false;
    }
    address = QString::fromStdString(value.get_str());
    const UniValue& list = find_value(reply, "warnings");
    if (list.isArray()) {
        for (size_t i = 0; i < list.size(); i++) {
            if (list[i].isStr())
                warnings << QString::fromStdString(list[i].get_str());
        }
    }
    return true;
}

QString SwapsPage::defaultUrl()
{
    return "http://127.0.0.1:7857";
}

QString SwapsPage::formatAmount(double value)
{
    QString text = QString::number(value, 'f', 8);
    while (text.endsWith('0'))
        text.chop(1);
    if (text.endsWith('.'))
        text.chop(1);
    return text;
}

bool SwapsPage::parseAmount(const QString& text, double& value)
{
    const QString trimmed = text.trimmed();
    if (!QRegExp("\\d{1,12}(\\.\\d{1,8})?").exactMatch(trimmed))
        return false;
    value = trimmed.toDouble();
    return value > 0;
}

QString SwapsPage::stateText(const SwapRecord& swap)
{
    if (swap.state == "taking")
        return tr("Contacting the swap service...");
    if (swap.state == "invoice")
        return tr("Pay this Lightning invoice. The payment is only taken when your purchase is on the chain.");
    if (swap.state == "funded")
        return tr("Received on the chain, claiming it for this wallet...");
    if (swap.state == "swept")
        return tr("Claimed: the transaction to this wallet waits for a block.");
    if (swap.state == "completed")
        return tr("Done: the purchase is in this wallet.");
    if (swap.state == "expired")
        return tr("Not completed: the seller did not deliver in time. A payment that was made is returned by Lightning.");
    if (swap.state == "failed")
        return tr("Failed, nothing was claimed: %1").arg(swap.error.isEmpty() ? tr("no reason was given") : swap.error);
    return tr("State: %1").arg(swap.state);
}

SwapsPage::SwapsPage(const PlatformStyle* _platformStyle, QWidget* parent) : QDialog(parent), platformStyle(_platformStyle), pollTimer(new QTimer(this)), tickTimer(new QTimer(this)), connectTimer(new QTimer(this))
{
    setObjectName("swapsPage");
    setWindowTitle(tr("Lightning swaps"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("swapsIntro", this);
    intro->setText(tr("Buy coins or an asset with a Lightning payment. The swap daemon rvnlight-buyerd runs on this computer, next to the "
                      "wallet, and does the swap; the purchase arrives at a new address of this wallet. If the seller does not deliver, "
                      "the payment comes back on its own."));
    layout->addWidget(intro);

    QGroupBox* daemon = new QGroupBox(tr("Swap daemon"), this);
    QFormLayout* daemonForm = new QFormLayout(daemon);
    url = line("swapsUrl", defaultUrl(), daemon);
    addRow(daemonForm, tr("&Address:"), url);
    cookie = line("swapsCookie", tr("The .cookie file in the state directory of the daemon"), daemon);
    addRow(daemonForm, tr("To&ken file:"), cookie);
    QHBoxLayout* daemonRow = new QHBoxLayout();
    buttonConnect = button("buttonSwapsConnect", tr("&Connect"), tr("Ask the swap daemon at this address what it offers"), daemon);
    status = text("swapsStatus", daemon);
    daemonRow->addWidget(buttonConnect);
    daemonRow->addWidget(status, 1);
    daemonForm->addRow(daemonRow);
    layout->addWidget(daemon);
    notice = warning("swapsNotice", this);
    layout->addWidget(notice);
    indexNotice = warning("swapsIndexNotice", this);
    layout->addWidget(indexNotice);

    tabWidget = new QTabWidget(this);
    tabWidget->setObjectName("swapsTabs");
    layout->addWidget(tabWidget, 1);

    // Buy
    QWidget* buy = new QWidget(tabWidget);
    QVBoxLayout* buyLayout = new QVBoxLayout(buy);
    QFormLayout* form = new QFormLayout();
    chain = new QComboBox(buy);
    chain->setObjectName("swapsChain");
    addRow(form, tr("Cha&in:"), chain);
    asset = new QComboBox(buy);
    asset->setObjectName("swapsAsset");
    addRow(form, tr("Coin &or asset:"), asset);
    amount = line("swapsAmount", tr("How much to buy"), buy);
    addRow(form, tr("A&mount:"), amount);
    receive = line("swapsReceive", tr("Empty: a new address of this wallet. Or an address of this wallet, or a name that points to one"), buy);
    addRow(form, tr("Receive a&t:"), receive);
    buyLayout->addLayout(form);
    offerTable = makeTable("swapsOffers", tr("Offers"), QStringList() << tr("Price (per BTC)") << tr("From") << tr("Up to") << tr("Fee") << tr("Coin with it") << tr("Toll") << tr("Swap service"), buy);
    buyLayout->addWidget(offerTable, 1);
    inputNotice = warning("swapsInputNotice", buy);
    buyLayout->addWidget(inputNotice);
    quoteText = text("swapsQuote", buy);
    buyLayout->addWidget(quoteText);
    payNode = new QCheckBox(tr("Pay from the Lightning node of the daemon, without an invoice to pay myself"), buy);
    payNode->setObjectName("swapsPayNode");
    payNode->setToolTip(tr("The swap daemon has a Lightning node of its own and pays the invoice from it as soon as the swap is started"));
    payNode->hide();
    buyLayout->addWidget(payNode);
    QHBoxLayout* buyButtons = new QHBoxLayout();
    buttonOffers = button("buttonSwapsOffers", tr("&Refresh offers"), tr("Read the offers again: they are replaced every few minutes"), buy);
    buttonQuote = button("buttonSwapsQuote", tr("Get &quote"), tr("Ask what the amount costs with the chosen offer, everything included"), buy);
    buttonSwap = button("buttonSwap", tr("&Swap..."), tr("Start the swap at the quoted price, after a question"), buy);
    buyButtons->addWidget(buttonOffers);
    buyButtons->addStretch();
    buyButtons->addWidget(buttonQuote);
    buyButtons->addWidget(buttonSwap);
    buyLayout->addLayout(buyButtons);

    QGroupBox* progress = new QGroupBox(tr("This swap"), buy);
    QVBoxLayout* progressLayout = new QVBoxLayout(progress);
    stateLabel = text("swapsState", progress);
    progressLayout->addWidget(stateLabel);
    countdown = text("swapsCountdown", progress);
    progressLayout->addWidget(countdown);
    QHBoxLayout* invoiceRow = new QHBoxLayout();
    invoice = new QPlainTextEdit(progress);
    invoice->setObjectName("swapsInvoice");
    invoice->setAccessibleName(tr("Lightning invoice"));
    invoice->setReadOnly(true);
    invoice->setTabChangesFocus(true);
    invoice->setFont(GUIUtil::fixedPitchFont());
    invoice->setMaximumHeight(90);
    invoiceRow->addWidget(invoice, 1);
    qr = new QLabel(progress);
    qr->setObjectName("swapsQr");
    qr->setAccessibleName(tr("The invoice as a QR code"));
    qr->hide();
    invoiceRow->addWidget(qr);
    progressLayout->addLayout(invoiceRow);
    QHBoxLayout* copyRow = new QHBoxLayout();
    buttonCopy = button("buttonSwapsCopy", tr("Copy in&voice"), tr("Copy the invoice, to pay it with a Lightning wallet"), progress);
    copyRow->addWidget(buttonCopy);
    copyRow->addStretch();
    progressLayout->addLayout(copyRow);
    details = text("swapsDetails", progress);
    progressLayout->addWidget(details);
    buyLayout->addWidget(progress);
    tabWidget->addTab(buy, tr("&Buy"));

    // History
    QWidget* past = new QWidget(tabWidget);
    QVBoxLayout* pastLayout = new QVBoxLayout(past);
    historyTable = makeTable("swapsHistory", tr("Swaps of the daemon"), QStringList() << tr("Started") << tr("Bought") << tr("Paid (sats)") << tr("State") << tr("Id"), past);
    pastLayout->addWidget(historyTable, 1);
    historyDetail = text("swapsHistoryDetail", past);
    pastLayout->addWidget(historyDetail);
    QHBoxLayout* pastButtons = new QHBoxLayout();
    buttonHistory = button("buttonSwapsHistory", tr("Re&load"), tr("Read the swaps of the daemon again"), past);
    buttonFollow = button("buttonSwapsFollow", tr("&Go to this swap"), tr("Show the chosen swap, with its invoice and progress"), past);
    pastButtons->addWidget(buttonHistory);
    pastButtons->addStretch();
    pastButtons->addWidget(buttonFollow);
    pastLayout->addLayout(pastButtons);
    tabWidget->addTab(past, tr("Histor&y"));

    // Daemon: for a wallet that runs the daemon itself
    QWidget* own = new QWidget(tabWidget);
    QVBoxLayout* ownLayout = new QVBoxLayout(own);
    QLabel* ownIntro = text("swapsDaemonIntro", own);
    ownIntro->setText(tr("The wallet can run the swap daemon itself: it is started here, listens on this computer only, asks the node of "
                         "this wallet and is stopped when the wallet closes. That needs Node and RvnLight on this computer. A daemon that "
                         "you start yourself needs nothing of this."));
    ownLayout->addWidget(ownIntro);
    QFormLayout* ownForm = new QFormLayout();
    nodePath = line("swapsNodePath", tr("node, or the whole path of the Node program"), own);
    addRow(ownForm, tr("&Node program:"), nodePath);
    daemonPath = line("swapsDaemonPath", tr("The file buyerd/server.js of RvnLight"), own);
    addRow(ownForm, tr("Swap daemon (server.&js):"), daemonPath);
    relays = line("swapsRelays", tr("wss://... of the relays the offers come from, separated by spaces; empty only on Evrmore mainnet and testnet, which have a public relay"), own);
    addRow(ownForm, tr("R&elays:"), relays);
    stateDir = line("swapsStateDir", tr("Where the daemon keeps its swaps and its token"), own);
    addRow(ownForm, tr("State directory:"), stateDir);
    lightningFile = line("swapsLightningFile", tr("Optional: a JSON file with the Lightning node of the daemon, to pay from it"), own);
    addRow(ownForm, tr("Lightning settings:"), lightningFile);
    ownLayout->addLayout(ownForm);
    autoStart = new QCheckBox(tr("Start the daemon when this window is opened"), own);
    autoStart->setObjectName("swapsAutoStart");
    autoStart->setToolTip(tr("Without this the daemon is only started with the button below"));
    ownLayout->addWidget(autoStart);
    QHBoxLayout* ownButtons = new QHBoxLayout();
    buttonStart = button("buttonSwapsStart", tr("R&un the daemon"), tr("Start the swap daemon with these settings, as a process of this wallet"), own);
    buttonStop = button("buttonSwapsStop", tr("Sto&p the daemon"), tr("Stop the swap daemon that this wallet started; swaps that are under way go on when it runs again"), own);
    daemonStatus = text("swapsDaemonStatus", own);
    ownButtons->addWidget(buttonStart);
    ownButtons->addWidget(buttonStop);
    ownButtons->addWidget(daemonStatus, 1);
    ownLayout->addLayout(ownButtons);
    daemonNotice = warning("swapsDaemonNotice", own);
    ownLayout->addWidget(daemonNotice);
    daemonOutput = new QPlainTextEdit(own);
    daemonOutput->setObjectName("swapsDaemonOutput");
    daemonOutput->setAccessibleName(tr("What the swap daemon printed"));
    daemonOutput->setReadOnly(true);
    daemonOutput->setTabChangesFocus(true);
    daemonOutput->setFont(GUIUtil::fixedPitchFont());
    daemonOutput->setMaximumBlockCount(500);
    ownLayout->addWidget(daemonOutput, 1);
    tabWidget->addTab(own, tr("&Daemon"));
    daemonStatus->setText(tr("The wallet has not started a swap daemon."));

    QHBoxLayout* bottom = new QHBoxLayout();
    QPushButton* close = button("buttonSwapsClose", tr("Close"), tr("Close this window; a swap that is under way goes on in the daemon"), this);
    close->setAutoDefault(false);
    bottom->addStretch();
    bottom->addWidget(close);
    layout->addLayout(bottom);

    for (QPushButton* each : findChildren<QPushButton*>())
        each->setAutoDefault(false);

    pollTimer->setInterval(3000);
    tickTimer->setInterval(1000);
    connectTimer->setInterval(500);
    connect(connectTimer, SIGNAL(timeout()), this, SLOT(retryConnect()));
    connect(buttonStart, SIGNAL(clicked()), this, SLOT(startDaemonClicked()));
    connect(buttonStop, SIGNAL(clicked()), this, SLOT(stopDaemonClicked()));
    connect(autoStart, SIGNAL(toggled(bool)), this, SLOT(autoStartChanged()));
    connect(pollTimer, SIGNAL(timeout()), this, SLOT(poll()));
    connect(tickTimer, SIGNAL(timeout()), this, SLOT(tick()));
    connect(buttonConnect, SIGNAL(clicked()), this, SLOT(connectClicked()));
    connect(url, SIGNAL(returnPressed()), this, SLOT(connectClicked()));
    connect(buttonOffers, SIGNAL(clicked()), this, SLOT(refreshOffers()));
    connect(buttonQuote, SIGNAL(clicked()), this, SLOT(quoteClicked()));
    connect(buttonSwap, SIGNAL(clicked()), this, SLOT(swapClicked()));
    connect(buttonCopy, SIGNAL(clicked()), this, SLOT(copyInvoice()));
    connect(buttonHistory, SIGNAL(clicked()), this, SLOT(refreshHistory()));
    connect(buttonFollow, SIGNAL(clicked()), this, SLOT(followClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(close()));
    connect(amount, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(amount, SIGNAL(returnPressed()), this, SLOT(quoteClicked()));
    connect(receive, SIGNAL(textChanged(QString)), this, SLOT(receiveChanged()));
    connect(asset, SIGNAL(currentIndexChanged(int)), this, SLOT(assetChanged()));
    connect(chain, SIGNAL(currentIndexChanged(int)), this, SLOT(refreshOffers()));
    connect(offerTable, SIGNAL(itemSelectionChanged()), this, SLOT(inputChanged()));
    connect(historyTable, SIGNAL(itemSelectionChanged()), this, SLOT(historySelected()));
    resize(760, 780);
    setWarning(notice, tr("Not connected to the swap daemon yet."));
    showSwap();
    updateButtons();
}

void SwapsPage::setBackend(SwapsBackend* _backend)
{
    if (backend)
        backend->disconnect(this);
    backend = _backend;
    if (backend) {
        connect(backend, &SwapsBackend::infoReady, this, &SwapsPage::onInfo);
        connect(backend, &SwapsBackend::offersReady, this, &SwapsPage::onOffers);
        connect(backend, &SwapsBackend::quoteReady, this, &SwapsPage::onQuote);
        connect(backend, &SwapsBackend::swapCreated, this, &SwapsPage::onCreated);
        connect(backend, &SwapsBackend::swapReady, this, &SwapsPage::onSwap);
        connect(backend, &SwapsBackend::swapsReady, this, &SwapsPage::onSwaps);
        connect(backend, &SwapsBackend::failed, this, &SwapsPage::onFailed);
        connect(backend, &SwapsBackend::eventsOpened, this, &SwapsPage::onEventsOpened);
        connect(backend, &SwapsBackend::swapEvent, this, &SwapsPage::onSwapEvent);
        connect(backend, &SwapsBackend::eventsClosed, this, &SwapsPage::onEventsClosed);
    }
    updateButtons();
}

void SwapsPage::setWallet(SwapsWallet* _wallet)
{
    wallet = _wallet;
    updateButtons();
}

void SwapsPage::setEndpoint(const QString& _url, const QString& cookieFile, bool _fRemember)
{
    url->setText(_url);
    cookie->setText(cookieFile);
    fRemember = _fRemember;
}

void SwapsPage::setDaemon(SwapsDaemon* _daemon)
{
    if (daemon)
        daemon->disconnect(this);
    daemon = _daemon;
    daemonOutput->clear();
    if (daemon) {
        connect(daemon, &SwapsDaemon::started, this, &SwapsPage::onDaemonStarted);
        connect(daemon, &SwapsDaemon::stopped, this, &SwapsPage::onDaemonStopped);
        connect(daemon, &SwapsDaemon::line, this, &SwapsPage::onDaemonLine);
        for (const QString& text : daemon->lines())
            daemonOutput->appendPlainText(text);
        if (daemon->isRunning()) {
            // It was started from this window before the window was closed
            url->setText(daemon->url());
            cookie->setText(daemon->cookieFile());
            daemonStatus->setText(tr("The swap daemon runs as a process of this wallet, at %1.").arg(daemon->url()));
        }
    }
    updateButtons();
}

void SwapsPage::setDaemonOptions(const SwapsDaemonOptions& options)
{
    nodePath->setText(options.nodePath);
    daemonPath->setText(options.daemonPath);
    relays->setText(options.relays);
    stateDir->setText(options.stateDir);
    lightningFile->setText(options.lightningFile);
    autoStart->blockSignals(true);
    autoStart->setChecked(options.fAutoStart);
    autoStart->blockSignals(false);
}

void SwapsPage::setConnectRetry(int ms, int tries)
{
    connectTimer->setInterval(ms);
    maxConnectTries = tries;
}

void SwapsPage::autoStartChanged()
{
    if (fRemember)
        QSettings().setValue("swapsDaemonAutoStart", autoStart->isChecked());
}

void SwapsPage::startDaemonClicked()
{
    if (!daemon || !wallet || daemon->isRunning())
        return;
    SwapsDaemonConfig config;
    QString error;
    // The daemon is started at the address that the page asks
    const QUrl endpoint = HttpSwapsBackend::checkedEndpoint(url->text().trimmed().isEmpty() ? defaultUrl() : url->text(), error);
    bool fGood = !endpoint.isEmpty();
    fGood = fGood && SwapsDaemon::parseRelays(relays->text(), config.relays, error);
    fGood = fGood && wallet->nodeRpc(config.rpcUrl, config.rpcUser, config.rpcPassword, error);
    if (fGood) {
        config.nodePath = nodePath->text().trimmed().isEmpty() ? QString("node") : nodePath->text().trimmed();
        config.daemonPath = daemonPath->text().trimmed();
        config.stateDir = stateDir->text().trimmed();
        config.lightningFile = lightningFile->text().trimmed();
        config.port = endpoint.port();
        config.chain = wallet->chain();
        config.network = wallet->network();
        fGood = daemon->start(config, error);
    }
    if (!fGood) {
        setWarning(daemonNotice, error);
        tabWidget->setCurrentIndex(2);
        return;
    }
    setWarning(daemonNotice, config.relays.isEmpty() ? tr("No relays are given: the daemon uses the public relay of the chain, %1.").arg(SwapsDaemon::defaultRelay(config.chain, config.network)) : QString());
    daemonOutput->clear();
    url->setText(daemon->url());
    cookie->setText(daemon->cookieFile());
    if (fRemember) {
        QSettings settings;
        settings.setValue("swapsNodePath", nodePath->text().trimmed());
        settings.setValue("swapsDaemonPath", config.daemonPath);
        settings.setValue("swapsRelays", relays->text().trimmed());
        settings.setValue("swapsStateDir", config.stateDir);
        settings.setValue("swapsLightningFile", config.lightningFile);
        settings.setValue("swapsDaemonUrl", url->text());
        settings.setValue("swapsCookieFile", cookie->text());
    }
    daemonStatus->setText(tr("Starting the swap daemon..."));
    updateButtons();
}

void SwapsPage::stopDaemonClicked()
{
    if (!daemon || !daemon->isRunning())
        return;
    connectTimer->stop();
    daemonStatus->setText(tr("Stopping the swap daemon..."));
    daemon->stop();
}

void SwapsPage::onDaemonStarted()
{
    daemonStatus->setText(tr("The swap daemon runs as a process of this wallet, at %1.").arg(daemon->url()));
    // It needs a moment until it listens and has written its token
    fConnected = false;
    connectTries = 0;
    connectTimer->start();
    updateButtons();
}

void SwapsPage::retryConnect()
{
    if (!daemon || !daemon->isRunning() || fConnected || connectTries >= maxConnectTries) {
        connectTimer->stop();
        return;
    }
    if (pending > 0)
        return;
    connectTries++;
    connectClicked();
}

void SwapsPage::onDaemonStopped(const QString& why)
{
    connectTimer->stop();
    daemonStatus->setText(why.isEmpty() ? tr("The swap daemon was stopped.") : tr("The swap daemon does not run."));
    if (!why.isEmpty()) {
        setWarning(daemonNotice, why);
        tabWidget->setCurrentIndex(2);
    }
    updateButtons();
}

void SwapsPage::onDaemonLine(const QString& text)
{
    daemonOutput->appendPlainText(text);
}

void SwapsPage::setPollInterval(int ms)
{
    pollTimer->setInterval(ms);
}

void SwapsPage::setClock(const std::function<qint64()>& _clock)
{
    clock = _clock;
}

qint64 SwapsPage::now() const
{
    return clock ? clock() : QDateTime::currentMSecsSinceEpoch();
}

const SwapChain* SwapsPage::selectedChain() const
{
    const int n = chain->currentData().toInt();
    return chain->currentIndex() >= 0 && n >= 0 && n < info.chains.size() ? &info.chains[n] : nullptr;
}

const SwapOffer* SwapsPage::selectedOffer() const
{
    const QString id = selectedId(offerTable);
    for (const SwapOffer& offer : offers) {
        if (!id.isEmpty() && offer.id == id)
            return &offer;
    }
    return nullptr;
}

QString SwapsPage::unit(const QString& name) const
{
    if (!name.isEmpty())
        return name;
    const SwapChain* selected = selectedChain();
    return selected && !selected->ticker.isEmpty() ? selected->ticker : QString::fromStdString(CURRENCY_UNIT);
}

QString SwapsPage::what(const QString& name, double value) const
{
    return formatAmount(value) + " " + unit(name);
}

void SwapsPage::connectClicked()
{
    if (!backend)
        return;
    QString error;
    fConnected = false;
    fEvents = false;
    if (!backend->setEndpoint(url->text().isEmpty() ? defaultUrl() : url->text(), cookie->text().trimmed(), error)) {
        setWarning(notice, error);
        status->clear();
        updateButtons();
        return;
    }
    if (fRemember) {
        QSettings settings;
        settings.setValue("swapsDaemonUrl", url->text().trimmed());
        settings.setValue("swapsCookieFile", cookie->text().trimmed());
    }
    setWarning(notice, QString());
    status->setText(tr("Asking the swap daemon..."));
    pending++;
    backend->requestInfo();
    updateButtons();
}

void SwapsPage::onInfo(const SwapInfo& _info)
{
    pending = std::max(0, pending - 1);
    info = _info;
    fConnected = true;
    status->setText(tr("Connected to rvnlight-buyerd %1.").arg(info.version));
    QString problem;
    if (info.api != 1)
        problem = tr("This swap daemon speaks version %1 of its interface; this wallet knows version 1. Some things may not work.").arg(info.api);
    chain->blockSignals(true);
    chain->clear();
    for (int i = 0; i < info.chains.size(); i++) {
        const SwapChain& item = info.chains[i];
        // The purchase goes to an address of this wallet, so only its own chain and network can be bought
        if (wallet && (item.chain != wallet->chain() || item.network != wallet->network()))
            continue;
        chain->addItem(QString("%1 (%2)").arg(item.name.isEmpty() ? item.chain : item.name, item.network), i);
    }
    chain->blockSignals(false);
    if (chain->count() == 0 && wallet)
        problem = tr("The swap daemon is not set up for the chain of this wallet (%1, %2). Add it to the configuration of the daemon.").arg(wallet->chain(), wallet->network());
    setWarning(notice, problem);
    // Paying from the node of the daemon is offered only when the daemon has one
    payNode->setVisible(info.fPayNode);
    if (!info.fPayNode)
        payNode->setChecked(false);
    showIndexNotice();
    refreshOffers();
    refreshHistory();
    pollsWithoutEvents = 0;
    backend->openEvents();
    updateButtons();
}

void SwapsPage::onEventsOpened()
{
    fEvents = true;
    pollsWithoutEvents = 0;
    // What happened before the daemon was heard: one look
    if (backend && !current.id.isEmpty() && !current.isTerminal() && !fPolling) {
        fPolling = true;
        backend->requestSwap(current.id);
    }
}

void SwapsPage::onSwapEvent(const SwapRecord& swap)
{
    if (swap.id.isEmpty())
        return;
    if (swap.id == current.id)
        update(swap);
    else
        refreshHistory();
}

void SwapsPage::onEventsClosed(const QString&)
{
    // The timer asks again from here on
    fEvents = false;
}

void SwapsPage::showIndexNotice()
{
    QString text;
    const SwapChain* selected = selectedChain();
    // With "rpc" the daemon reads the chain from a node with the address index, which is usually the node of this wallet
    if (selected && wallet && selected->backend == "rpc") {
        QStringList missing;
        if (!wallet->hasAddressIndex())
            missing << "-addressindex";
        if (!wallet->hasAssetIndex())
            missing << "-assetindex";
        if (!wallet->hasAddressIndex())
            text = tr("This node runs without %1. If the swap daemon uses this node, swaps can't be followed: restart the wallet with -addressindex -assetindex.").arg(missing.join(" "));
        else if (!wallet->hasAssetIndex())
            text = tr("This node runs without -assetindex. If the swap daemon uses this node, assets can't be bought: restart the wallet with -assetindex.");
    }
    setWarning(indexNotice, text);
}

void SwapsPage::refreshOffers()
{
    const SwapChain* selected = selectedChain();
    showIndexNotice();
    if (!backend || !fConnected || !selected) {
        offers.clear();
        showOffers();
        return;
    }
    pending++;
    backend->requestOffers(selected->chain, selected->network);
    updateButtons();
}

void SwapsPage::onOffers(const QList<SwapOffer>& _offers)
{
    pending = std::max(0, pending - 1);
    fConnected = true;
    offers = _offers;
    const QString chosen = asset->currentData().toString();
    asset->blockSignals(true);
    asset->clear();
    asset->addItem(tr("%1 (the coin)").arg(unit(QString())), QString());
    QStringList names;
    for (const SwapOffer& offer : offers) {
        if (!offer.asset.isEmpty() && !names.contains(offer.asset))
            names << offer.asset;
    }
    names.sort();
    for (const QString& name : names)
        asset->addItem(name, name);
    asset->setCurrentIndex(std::max(0, asset->findData(chosen)));
    asset->blockSignals(false);
    showOffers();
}

void SwapsPage::assetChanged()
{
    showOffers();
}

void SwapsPage::showOffers()
{
    const QString name = asset->currentData().toString();
    const QString before = selectedId(offerTable);
    offerTable->blockSignals(true);
    offerTable->setRowCount(0);
    int chosen = -1;
    for (const SwapOffer& offer : offers) {
        if (offer.asset != name)
            continue;
        const int row = offerTable->rowCount();
        offerTable->insertRow(row);
        setRow(offerTable, row, offer.id, QStringList()
            << what(offer.asset, offer.ratePerBtc)
            << formatAmount(offer.min)
            << formatAmount(offer.max)
            << (offer.feeType == "percentage" ? QString("%1 %").arg(formatAmount(offer.fee)) : QString("%1 %2").arg(formatAmount(offer.fee), offer.feeType))
            << (offer.bundle > 0 ? what(QString(), offer.bundle) : QString())
            << (offer.fToll ? tr("%1 per unit").arg(what(QString(), offer.tollPerUnit)) : QString())
            << shortId(offer.swapservice));
        if (offer.id == before)
            chosen = row;
    }
    // The offer that was chosen stays chosen; the only one is chosen without asking
    if (chosen < 0 && offerTable->rowCount() == 1)
        chosen = 0;
    if (chosen >= 0)
        offerTable->selectRow(chosen);
    offerTable->blockSignals(false);
    offerTable->resizeColumnsToContents();
    offerTable->horizontalHeader()->setStretchLastSection(true);
    checkQuote();
}

void SwapsPage::inputChanged()
{
    setWarning(inputNotice, QString());
    checkQuote();
}

void SwapsPage::checkQuote()
{
    // A quote is for one offer and one amount
    const SwapOffer* offer = selectedOffer();
    double value = 0;
    if (!quote.offerId.isEmpty() && (!offer || offer->id != quote.offerId || !parseAmount(amount->text(), value) || std::fabs(value - quote.amount) > 1e-9)) {
        quote = SwapQuote();
        quoteText->clear();
    }
    updateButtons();
}

void SwapsPage::updateButtons()
{
    const bool fReady = backend && fConnected && selectedChain();
    const bool fActive = fCreating || (!current.id.isEmpty() && !current.isTerminal());
    buttonConnect->setEnabled(backend != nullptr);
    buttonOffers->setEnabled(fReady);
    buttonQuote->setEnabled(fReady && selectedOffer() && !amount->text().trimmed().isEmpty() && !fCreating);
    // Only what was quoted can be bought, one swap at a time
    // and never what the node of the daemon says has another toll: the daemon would refuse it
    buttonSwap->setEnabled(fReady && wallet && !quote.offerId.isEmpty() && !fActive && !(quote.fToll && quote.tollCheck == SwapQuote::Contradicted));
    buttonHistory->setEnabled(backend && fConnected);
    buttonFollow->setEnabled(!selectedId(historyTable).isEmpty());
    buttonCopy->setEnabled(!current.bolt11.isEmpty());
    buttonStart->setEnabled(daemon && wallet && !daemon->isRunning());
    buttonStop->setEnabled(daemon && daemon->isRunning());
}

void SwapsPage::quoteClicked()
{
    const SwapOffer* offer = selectedOffer();
    const SwapChain* selected = selectedChain();
    if (!backend || !offer || !selected || !buttonQuote->isEnabled())
        return;
    double value = 0;
    if (!parseAmount(amount->text(), value)) {
        setWarning(inputNotice, tr("The amount is a number above zero with at most eight decimals."));
        return;
    }
    if (value < offer->min || value > offer->max) {
        setWarning(inputNotice, tr("This offer sells from %1 up to %2.").arg(what(offer->asset, offer->min), what(offer->asset, offer->max)));
        return;
    }
    setWarning(inputNotice, QString());
    quote = SwapQuote();
    quoteText->setText(tr("Asking for the price..."));
    pending++;
    backend->requestQuote(selected->chain, selected->network, offer->id, value);
    updateButtons();
}

void SwapsPage::onQuote(const SwapQuote& _quote)
{
    pending = std::max(0, pending - 1);
    const SwapOffer* offer = selectedOffer();
    double value = 0;
    // An answer to what is no longer chosen is dropped
    if (!offer || offer->id != _quote.offerId || !parseAmount(amount->text(), value) || std::fabs(value - _quote.amount) > 1e-9 || _quote.totalSats <= 0) {
        quoteText->clear();
        updateButtons();
        return;
    }
    quote = _quote;
    QString text = tr("%1 for %2 sats.").arg(what(offer->asset, quote.amount)).arg(quote.totalSats);
    if (offer->asset.isEmpty())
        text += " " + tr("That is all the invoice asks for: the price, the fee of the swap service and the fee of the transaction to this wallet.");
    else if (offer->bundle > 0)
        text += " " + tr("That is all the invoice asks for: the price, the fee of the swap service and %1 that come with the asset to pay for the transaction to this wallet.").arg(what(QString(), offer->bundle));
    else
        text += " " + tr("That is all the invoice asks for: the price and the fee of the swap service.");
    if (quote.fToll) {
        text += "\n" + tollText(quote);
        if (quote.tollCheck == SwapQuote::Contradicted)
            setWarning(inputNotice, tr("The toll of this offer does not match the toll of %1 on the node of the swap daemon, so the daemon refuses this swap. Choose another offer.").arg(offer->asset));
    }
    quoteText->setText(text);
    updateButtons();
}

QString SwapsPage::tollText(const SwapQuote& q)
{
    QString text = tr("Toll: the seller pays %1 sats to the holder of the toll, %2 (%3 per unit); %4 of the sats are for it.")
                       .arg(q.tollSats).arg(q.tollAddress).arg(formatAmount(q.tollPerUnit)).arg(q.tollPriceSats);
    if (q.tollCheck == SwapQuote::Verified)
        text += " " + tr("The node of the swap daemon states the same toll.");
    else if (q.tollCheck == SwapQuote::Contradicted)
        text += " " + tr("The node of the swap daemon states another toll for this asset.");
    else
        text += " " + tr("Stated by the seller, not verified: the swap daemon can't read the toll of the asset.");
    return text;
}

void SwapsPage::receiveChanged()
{
    setWarning(inputNotice, QString());
}

bool SwapsPage::receiveTarget(QString& address, QString& name, QStringList& warnings, QString& error)
{
    address.clear();
    name.clear();
    const QString text = receive->text().trimmed();
    if (text.isEmpty())
        return true;    // a new address, made once the user said yes
    bool fValid = false, fMine = false;
    if (!wallet->checkAddress(text, fValid, fMine, error))
        return false;
    if (fValid) {
        if (!fMine) {
            error = tr("%1 is not an address of this wallet. A swap is received in this wallet only.").arg(text);
            return false;
        }
        address = text;
        return true;
    }
    // Not an address: a name, looked up on the node of this wallet. The daemon takes addresses only, and the address is fixed now.
    QString resolved;
    if (!wallet->resolveName(text, resolved, warnings, error))
        return false;
    if (!wallet->checkAddress(resolved, fValid, fMine, error))
        return false;
    if (!fValid || !fMine) {
        error = tr("The name %1 points to %2, which is not an address of this wallet. A swap is received in this wallet only.").arg(text, resolved);
        return false;
    }
    address = resolved;
    name = text;
    return true;
}

void SwapsPage::swapClicked()
{
    const SwapOffer* offer = selectedOffer();
    const SwapChain* selected = selectedChain();
    if (!backend || !wallet || !offer || !selected || quote.offerId != offer->id || !buttonSwap->isEnabled())
        return;
    if (quote.fToll && quote.tollCheck == SwapQuote::Contradicted)
        return;
    const bool fByNode = info.fPayNode && payNode->isChecked();
    QString receiveAddress, receiveName, error;
    QStringList nameWarnings;
    if (!receiveTarget(receiveAddress, receiveName, nameWarnings, error)) {
        setWarning(inputNotice, error);
        return;
    }
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("You buy:"), what(offer->asset, quote.amount));
    if (fByNode)
        rows << qMakePair(tr("You pay at most:"), tr("%1 sats, from the Lightning node of the swap daemon").arg(quote.totalSats));
    else
        rows << qMakePair(tr("You pay at most:"), tr("%1 sats, over Lightning").arg(quote.totalSats));
    if (receiveAddress.isEmpty())
        rows << qMakePair(tr("Received at:"), tr("a new address of this wallet"));
    else if (receiveName.isEmpty())
        rows << qMakePair(tr("Received at:"), receiveAddress);
    else
        rows << qMakePair(tr("Received at:"), tr("%1, the address of %2 now").arg(receiveAddress, receiveName));
    if (quote.fToll)
        rows << qMakePair(tr("Toll:"), tr("%1 sats to %2, paid by the seller; %3 sats of your price").arg(quote.tollSats).arg(quote.tollAddress).arg(quote.tollPriceSats));
    QStringList notes;
    if (quote.fToll && quote.tollCheck == SwapQuote::Unverified)
        notes << tr("The toll is stated by the seller and not verified: the swap daemon can't read the toll of the asset.");
    if (!receiveName.isEmpty())
        notes << tr("The name is looked up once, now: the purchase goes to this address even if the name points elsewhere later.");
    for (const QString& each : nameWarnings)
        notes << tr("About the name: %1").arg(each);
    if (fByNode) {
        notes << tr("The swap daemon pays from its own Lightning node as soon as the swap service has sent its invoice: there is no further question after this one.");
        notes << tr("The payment is only taken when the purchase is on the chain, and comes back if the seller does not deliver.");
    } else {
        notes << tr("The invoice is shown next. Pay it with a Lightning wallet; the payment is only taken when the purchase is on the chain, and comes back if the seller does not deliver.");
    }
    notes << tr("If the price went up in the meantime, the swap is not started.");
    QMessageBox box(QMessageBox::Question, fByNode ? tr("Start the swap and pay?") : tr("Start the swap?"),
                    question(fByNode ? tr("Buy and pay from the Lightning node of the daemon") : tr("Buy with a Lightning payment"), rows, notes), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("swapsQuestion");
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    SwapRequest request;
    request.chain = selected->chain;
    request.network = selected->network;
    request.offerId = quote.offerId;
    request.amount = quote.amount;
    request.maxTotalSats = quote.totalSats;
    if (fByNode)
        request.pay = "node";
    request.receiveAddress = receiveAddress;
    // The name is kept next to the address
    request.label = receiveName;
    if (request.receiveAddress.isEmpty() && !wallet->newAddress(ADDRESS_LABEL, request.receiveAddress, error)) {
        setWarning(inputNotice, tr("No address to receive at: %1").arg(error));
        return;
    }
    fCreating = true;
    fCreatingByNode = fByNode;
    current = SwapRecord();
    current.state = "taking";
    current.asset = offer->asset;
    current.amount = quote.amount;
    current.totalSats = quote.totalSats;
    current.receiveAddress = request.receiveAddress;
    current.label = request.label;
    showSwap();
    pending++;
    backend->createSwap(request);
    updateButtons();
}

void SwapsPage::onCreated(const SwapRecord& swap)
{
    pending = std::max(0, pending - 1);
    fCreating = false;
    quote = SwapQuote();
    quoteText->clear();
    paidByNode = fCreatingByNode ? swap.id : QString();
    fCreatingByNode = false;
    follow(swap);
    refreshHistory();
}

bool SwapsPage::paysByNode(const SwapRecord& swap) const
{
    return swap.pay == "node" || !swap.lnPayment.isEmpty() || (!swap.id.isEmpty() && swap.id == paidByNode);
}

void SwapsPage::follow(const SwapRecord& swap)
{
    current = swap;
    fPolling = false;
    showSwap();
    if (!current.id.isEmpty() && !current.isTerminal()) {
        pollTimer->start();
        tickTimer->start();
    } else {
        pollTimer->stop();
        tickTimer->stop();
    }
    updateButtons();
}

void SwapsPage::poll()
{
    if (!backend || current.id.isEmpty() || current.isTerminal() || fPolling)
        return;
    if (fEvents)
        return;     // the daemon tells
    // Without events the swap is asked for; now and then the events are tried again
    if (fConnected && ++pollsWithoutEvents % 10 == 0)
        backend->openEvents();
    fPolling = true;
    backend->requestSwap(current.id);
}

void SwapsPage::onSwap(const SwapRecord& swap)
{
    fPolling = false;
    update(swap);
}

void SwapsPage::update(const SwapRecord& swap)
{
    if (swap.id.isEmpty() || swap.id != current.id)
        return;
    // An answer and an event can cross: the older one of the two is dropped, and a swap that is over stays over
    if (current.isTerminal() || (swap.updated > 0 && swap.updated < current.updated))
        return;
    const QString before = current.state;
    if (!fConnected) {
        // It answers again
        fConnected = true;
        setWarning(notice, QString());
        status->setText(tr("Connected to rvnlight-buyerd %1.").arg(info.version));
    }
    follow(swap);
    if (before != swap.state)
        refreshHistory();
}

void SwapsPage::tick()
{
    QString text;
    if (current.state == "invoice" && current.invoiceExpiresAt > 0) {
        const qint64 left = (current.invoiceExpiresAt - now()) / 1000;
        if (left > 0)
            text = tr("The invoice can be paid for %1:%2 more.").arg(left / 60).arg(left % 60, 2, 10, QChar('0'));
        else
            text = tr("The time of the invoice is over. If it was paid, the swap goes on; if not, it ends here.");
    }
    countdown->setText(text);
    countdown->setVisible(!text.isEmpty());
}

void SwapsPage::showSwap()
{
    const bool fAny = !current.state.isEmpty();
    QString state = fAny ? stateText(current) : tr("No swap is under way. Choose an offer and an amount, get a quote and start.");
    if (current.state == "invoice" && paysByNode(current)) {
        if (current.lnPayment.startsWith("failed"))
            state = tr("The Lightning node of the daemon could not pay (%1). While the invoice is valid it can still be paid with another Lightning wallet.").arg(current.lnPayment);
        else
            state = tr("The Lightning node of the daemon pays the invoice. The payment is only taken when your purchase is on the chain.");
    }
    stateLabel->setText(state);
    const bool fInvoice = current.state == "invoice" && !current.bolt11.isEmpty();
    invoice->setPlainText(current.bolt11);
    invoice->setVisible(!current.bolt11.isEmpty());
    buttonCopy->setVisible(!current.bolt11.isEmpty());
    qr->hide();
#ifdef USE_QRCODE
    if (fInvoice) {
        // Upper case makes a smaller code, and every Lightning wallet reads it
        QRcode* code = QRcode_encodeString(("lightning:" + current.bolt11).toUpper().toUtf8().constData(), 0, QR_ECLEVEL_L, QR_MODE_8, 1);
        if (code) {
            QImage image(code->width + 8, code->width + 8, QImage::Format_RGB32);
            image.fill(0xffffff);
            const unsigned char* p = code->data;
            for (int y = 0; y < code->width; y++) {
                for (int x = 0; x < code->width; x++)
                    image.setPixel(x + 4, y + 4, (*p++ & 1) ? 0x0 : 0xffffff);
            }
            QRcode_free(code);
            qr->setPixmap(QPixmap::fromImage(image.scaled(QR_SIZE, QR_SIZE)));
            qr->show();
        }
    }
#else
    Q_UNUSED(fInvoice);
    Q_UNUSED(QR_SIZE);
#endif
    QStringList lines;
    if (fAny) {
        if (current.amount > 0)
            lines << tr("Buying %1 for %2 sats.").arg(what(current.asset, current.amount)).arg(current.totalSats);
        if (!current.receiveAddress.isEmpty())
            lines << (current.label.isEmpty() ? tr("Received at: %1").arg(current.receiveAddress) : tr("Received at: %1 (%2)").arg(current.receiveAddress, current.label));
        if (current.tollSats > 0)
            lines << tr("Toll: the seller pays %1 sats to %2.").arg(current.tollSats).arg(current.tollAddress);
        if (!current.fundingTxid.isEmpty())
            lines << tr("On the chain in: %1").arg(current.fundingTxid);
        if (!current.sweepTxid.isEmpty())
            lines << tr("To this wallet in: %1").arg(current.sweepTxid);
        if (!current.lnPayment.isEmpty())
            lines << tr("Payment from the Lightning node of the daemon: %1").arg(current.lnPayment);
        if (!current.id.isEmpty())
            lines << tr("Swap: %1").arg(current.id);
    }
    details->setText(lines.join("\n"));
    details->setVisible(!lines.isEmpty());
    tick();
}

void SwapsPage::copyInvoice()
{
    if (!current.bolt11.isEmpty())
        QApplication::clipboard()->setText(current.bolt11);
}

void SwapsPage::refreshHistory()
{
    if (!backend || !fConnected)
        return;
    pending++;
    backend->requestSwaps();
}

void SwapsPage::onSwaps(const QList<SwapRecord>& swaps)
{
    pending = std::max(0, pending - 1);
    history = swaps;
    // The newest first
    std::stable_sort(history.begin(), history.end(), [](const SwapRecord& a, const SwapRecord& b) { return a.created > b.created; });
    const QString before = selectedId(historyTable);
    historyTable->blockSignals(true);
    historyTable->setRowCount(0);
    for (const SwapRecord& swap : history) {
        const int row = historyTable->rowCount();
        historyTable->insertRow(row);
        setRow(historyTable, row, swap.id, QStringList()
            << (swap.created > 0 ? QDateTime::fromMSecsSinceEpoch(swap.created).toString("yyyy-MM-dd HH:mm") : QString())
            << what(swap.asset, swap.amount)
            << QString::number(swap.totalSats)
            << swap.state
            << swap.id);
        if (!before.isEmpty() && swap.id == before)
            historyTable->selectRow(row);
    }
    historyTable->blockSignals(false);
    historyTable->resizeColumnsToContents();
    historyTable->horizontalHeader()->setStretchLastSection(true);
    historySelected();
}

void SwapsPage::historySelected()
{
    const QString id = selectedId(historyTable);
    QString text;
    for (const SwapRecord& swap : history) {
        if (id.isEmpty() || swap.id != id)
            continue;
        QStringList lines;
        lines << stateText(swap);
        if (!swap.receiveAddress.isEmpty())
            lines << (swap.label.isEmpty() ? tr("Received at: %1").arg(swap.receiveAddress) : tr("Received at: %1 (%2)").arg(swap.receiveAddress, swap.label));
        if (swap.tollSats > 0)
            lines << tr("Toll: %1 sats to %2, paid by the seller.").arg(swap.tollSats).arg(swap.tollAddress);
        if (!swap.fundingTxid.isEmpty())
            lines << tr("On the chain in: %1").arg(swap.fundingTxid);
        if (!swap.sweepTxid.isEmpty())
            lines << tr("To this wallet in: %1").arg(swap.sweepTxid);
        text = lines.join("\n");
    }
    historyDetail->setText(text);
    updateButtons();
}

void SwapsPage::followClicked()
{
    const QString id = selectedId(historyTable);
    for (const SwapRecord& swap : history) {
        if (!id.isEmpty() && swap.id == id) {
            fCreating = false;
            follow(swap);
            tabWidget->setCurrentIndex(0);
            return;
        }
    }
}

void SwapsPage::onFailed(int call, int status_, const QString& error)
{
    if (call == SwapsBackend::Swap)
        fPolling = false;
    else
        pending = std::max(0, pending - 1);
    if (status_ == 0) {
        // The daemon does not answer; a swap that is under way is asked for again by the timer
        fConnected = false;
        status->clear();
        setWarning(notice, tr("The swap daemon rvnlight-buyerd does not answer at %1 (%2). Start it on this computer and press Connect. "
                              "A swap that was paid is not lost: the daemon goes on with it when it runs again.").arg(url->text().isEmpty() ? defaultUrl() : url->text().trimmed(), error));
    } else if (status_ == 401 || status_ == 403) {
        fConnected = false;
        status->clear();
        setWarning(notice, tr("The swap daemon refused the request (%1). Check the token file: it is the .cookie file in the state directory of the daemon, written anew each time the daemon starts.").arg(error));
    }
    if (call == SwapsBackend::Create) {
        fCreating = false;
        fCreatingByNode = false;
        current = SwapRecord();
        showSwap();
        quote = SwapQuote();
        quoteText->clear();
        if (status_ == 409)
            setWarning(inputNotice, tr("The swap was not started and nothing is to be paid: %1. Get a new quote.").arg(error));
        else
            setWarning(inputNotice, tr("The swap was not started: %1. Look at the history before trying again.").arg(error));
        refreshHistory();
    } else if (call == SwapsBackend::Quote) {
        quote = SwapQuote();
        quoteText->clear();
        if (status_ == 404) {
            setWarning(inputNotice, tr("This offer is gone (%1). The offers are read again.").arg(error));
            refreshOffers();
        } else if (status_ != 0) {
            setWarning(inputNotice, tr("No quote: %1").arg(error));
        }
    } else if (call == SwapsBackend::Swap && status_ == 404) {
        pollTimer->stop();
        tickTimer->stop();
        setWarning(inputNotice, tr("The swap daemon does not know this swap any more (%1).").arg(error));
    } else if (status_ != 0 && status_ != 401 && status_ != 403) {
        setWarning(notice, error);
    }
    updateButtons();
}
