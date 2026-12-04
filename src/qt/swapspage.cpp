// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include "config/raven-config.h"
#endif

#include "swapspage.h"

#include "assetwidgets.h"
#include "chainparams.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "policy/feerate.h"
#include "validation.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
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

SwapsPage::SwapsPage(const PlatformStyle* _platformStyle, QWidget* parent) : QDialog(parent), platformStyle(_platformStyle), pollTimer(new QTimer(this)), tickTimer(new QTimer(this))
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
    addRow(daemonForm, tr("&Token file:"), cookie);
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
    buyLayout->addLayout(form);
    offerTable = makeTable("swapsOffers", tr("Offers"), QStringList() << tr("Price (per BTC)") << tr("From") << tr("Up to") << tr("Fee") << tr("Coin with it") << tr("Swap service"), buy);
    buyLayout->addWidget(offerTable, 1);
    inputNotice = warning("swapsInputNotice", buy);
    buyLayout->addWidget(inputNotice);
    quoteText = text("swapsQuote", buy);
    buyLayout->addWidget(quoteText);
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
    showIndexNotice();
    refreshOffers();
    refreshHistory();
    updateButtons();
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
    buttonSwap->setEnabled(fReady && wallet && !quote.offerId.isEmpty() && !fActive);
    buttonHistory->setEnabled(backend && fConnected);
    buttonFollow->setEnabled(!selectedId(historyTable).isEmpty());
    buttonCopy->setEnabled(!current.bolt11.isEmpty());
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
    quoteText->setText(text);
    updateButtons();
}

void SwapsPage::swapClicked()
{
    const SwapOffer* offer = selectedOffer();
    const SwapChain* selected = selectedChain();
    if (!backend || !wallet || !offer || !selected || quote.offerId != offer->id || !buttonSwap->isEnabled())
        return;
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("You buy:"), what(offer->asset, quote.amount));
    rows << qMakePair(tr("You pay at most:"), tr("%1 sats, over Lightning").arg(quote.totalSats));
    rows << qMakePair(tr("Received at:"), tr("a new address of this wallet"));
    QStringList notes;
    notes << tr("The invoice is shown next. Pay it with a Lightning wallet; the payment is only taken when the purchase is on the chain, and comes back if the seller does not deliver.");
    notes << tr("If the price went up in the meantime, the swap is not started.");
    QMessageBox box(QMessageBox::Question, tr("Start the swap?"), question(tr("Buy with a Lightning payment"), rows, notes), QMessageBox::Yes | QMessageBox::Cancel, this);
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
    QString error;
    if (!wallet->newAddress(ADDRESS_LABEL, request.receiveAddress, error)) {
        setWarning(inputNotice, tr("No address to receive at: %1").arg(error));
        return;
    }
    fCreating = true;
    current = SwapRecord();
    current.state = "taking";
    current.asset = offer->asset;
    current.amount = quote.amount;
    current.totalSats = quote.totalSats;
    current.receiveAddress = request.receiveAddress;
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
    follow(swap);
    refreshHistory();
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
    fPolling = true;
    backend->requestSwap(current.id);
}

void SwapsPage::onSwap(const SwapRecord& swap)
{
    fPolling = false;
    if (swap.id.isEmpty() || swap.id != current.id)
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
    stateLabel->setText(fAny ? stateText(current) : tr("No swap is under way. Choose an offer and an amount, get a quote and start."));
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
            lines << tr("Received at: %1").arg(current.receiveAddress);
        if (!current.fundingTxid.isEmpty())
            lines << tr("On the chain in: %1").arg(current.fundingTxid);
        if (!current.sweepTxid.isEmpty())
            lines << tr("To this wallet in: %1").arg(current.sweepTxid);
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
            lines << tr("Received at: %1").arg(swap.receiveAddress);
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
