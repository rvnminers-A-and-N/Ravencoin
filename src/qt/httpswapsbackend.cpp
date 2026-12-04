// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "httpswapsbackend.h"

#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegExp>
#include <QTimer>
#include <QUrlQuery>

namespace {

const int DEFAULT_PORT = 7857;

qint64 integer(const QJsonObject& object, const char* key)
{
    return (qint64)object.value(QLatin1String(key)).toDouble();
}

QString str(const QJsonObject& object, const char* key)
{
    // null (the coin, for "asset") is empty
    return object.value(QLatin1String(key)).toString();
}

double number(const QJsonObject& object, const char* key)
{
    return object.value(QLatin1String(key)).toDouble();
}

}

HttpSwapsBackend::HttpSwapsBackend(QObject* parent) : SwapsBackend(parent), manager(new QNetworkAccessManager(this)), eventsTimer(new QTimer(this))
{
    eventsTimer->setSingleShot(true);
    connect(eventsTimer, &QTimer::timeout, this, [this]() { eventsEnded(tr("The events of the swap daemon went silent")); });
    // The daemon is on this computer: never through the proxy of the wallet or of the system
    manager->setProxy(QNetworkProxy::NoProxy);
}

QUrl HttpSwapsBackend::checkedEndpoint(const QString& text, QString& error)
{
    const QUrl url(text.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()) {
        error = tr("The address of the swap daemon is not a web address, like http://127.0.0.1:%1").arg(DEFAULT_PORT);
        return QUrl();
    }
    if (url.scheme() != "http") {
        error = tr("The address of the swap daemon has to start with http://");
        return QUrl();
    }
    if (!url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() || !(url.path().isEmpty() || url.path() == "/")) {
        error = tr("The address of the swap daemon is only a host and a port, like http://127.0.0.1:%1").arg(DEFAULT_PORT);
        return QUrl();
    }
    // No name is looked up: "localhost" is the loopback address, anything else has to be one in numbers
    const QString host = url.host().toLower() == "localhost" ? QString("127.0.0.1") : url.host();
    QHostAddress address;
    if (!address.setAddress(host) || !address.isLoopback()) {
        error = tr("The swap daemon has to run on this computer (127.0.0.1): its token and your swaps are not sent anywhere else");
        return QUrl();
    }
    QUrl result;
    result.setScheme("http");
    result.setHost(address.toString());
    result.setPort(url.port(DEFAULT_PORT));
    return result;
}

bool HttpSwapsBackend::setEndpoint(const QString& url, const QString& _cookieFile, QString& error)
{
    const QUrl checked = checkedEndpoint(url, error);
    // What was heard came from the address before
    closeEvents();
    if (checked.isEmpty()) {
        base = QUrl();
        return false;
    }
    base = checked;
    cookieFile = _cookieFile;
    return true;
}

void HttpSwapsBackend::setTimeouts(int shortMs, int longMs)
{
    shortTimeout = shortMs;
    longTimeout = longMs;
}

SwapInfo HttpSwapsBackend::infoFrom(const QJsonObject& object)
{
    SwapInfo info;
    info.api = (int)integer(object, "api");
    info.version = str(object, "version");
    info.fPayNode = object.value("pay_node").toBool();
    for (const QJsonValue& value : object.value("chains").toArray()) {
        const QJsonObject item = value.toObject();
        SwapChain chain;
        chain.chain = str(item, "chain");
        chain.network = str(item, "network");
        chain.name = str(item, "name");
        chain.ticker = str(item, "ticker");
        chain.backend = str(item, "backend");
        chain.nodeHeight = (int)integer(item, "node_height");
        chain.offers = (int)integer(item, "offers");
        info.chains << chain;
    }
    return info;
}

SwapOffer HttpSwapsBackend::offerFrom(const QJsonObject& object)
{
    SwapOffer offer;
    offer.id = str(object, "offer_id");
    offer.swapservice = str(object, "swapservice");
    offer.asset = str(object, "asset");
    offer.min = number(object, "min");
    offer.max = number(object, "max");
    offer.ratePerBtc = number(object, "rate_per_btc");
    offer.coinRatePerBtc = number(object, "coin_rate_per_btc");
    offer.bundle = number(object, "bundle");
    offer.fee = number(object, "fee");
    offer.feeType = str(object, "fee_type");
    offer.created = integer(object, "created");
    // null for an asset without a toll
    const QJsonObject toll = object.value("toll").toObject();
    if (!toll.isEmpty()) {
        offer.fToll = true;
        offer.tollPerUnit = number(toll, "per_unit");
        offer.tollAddress = str(toll, "address");
    }
    return offer;
}

SwapQuote HttpSwapsBackend::quoteFrom(const QJsonObject& object)
{
    SwapQuote quote;
    quote.offerId = str(object, "offer_id");
    quote.asset = str(object, "asset");
    quote.amount = number(object, "amount");
    quote.takeAmount = number(object, "take_amount");
    quote.totalSats = integer(object, "total_sats");
    quote.htlcSats = integer(object, "htlc_sats");
    quote.assetSats = integer(object, "asset_sats");
    quote.tollSats = integer(object, "toll_sats");
    quote.tollPriceSats = integer(object, "toll_price_sats");
    quote.tollAddress = str(object, "toll_address");
    quote.tollPerUnit = number(object, "toll_per_unit");
    quote.fToll = quote.tollSats > 0 || !quote.tollAddress.isEmpty();
    const QJsonValue verified = object.value("toll_verified");
    quote.tollCheck = verified.isBool() ? (verified.toBool() ? SwapQuote::Verified : SwapQuote::Contradicted) : SwapQuote::Unverified;
    return quote;
}

SwapRecord HttpSwapsBackend::swapFrom(const QJsonObject& object)
{
    SwapRecord swap;
    swap.id = str(object, "id");
    swap.chain = str(object, "chain");
    swap.network = str(object, "network");
    swap.state = str(object, "state");
    swap.label = str(object, "label");
    swap.bolt11 = str(object, "bolt11");
    swap.invoiceExpiresAt = integer(object, "invoice_expires_at");
    swap.totalSats = integer(object, "total_sats");
    swap.asset = str(object, "asset");
    swap.amount = number(object, "amount");
    swap.receiveAddress = str(object, "receive_address");
    swap.paymentHash = str(object, "payment_hash");
    swap.htlcAddress = str(object, "htlc_address");
    swap.timelock = (int)integer(object, "timelock");
    swap.swapservice = str(object, "swapservice");
    swap.offerId = str(object, "offer_id");
    swap.created = integer(object, "created");
    swap.updated = integer(object, "updated");
    swap.fundingTxid = str(object, "funding_txid");
    swap.sweepTxid = str(object, "sweep_txid");
    swap.error = str(object, "error");
    swap.lnPayment = str(object, "ln_payment");
    swap.pay = str(object, "pay");
    swap.tollSats = integer(object, "toll_sats");
    swap.tollAddress = str(object, "toll_address");
    return swap;
}

QByteArray HttpSwapsBackend::body(const SwapRequest& request)
{
    QJsonObject object;
    object["chain"] = request.chain;
    object["network"] = request.network;
    object["offer_id"] = request.offerId;
    object["amount"] = request.amount;
    object["receive_address"] = request.receiveAddress;
    // Always: the daemon refuses the swap if the price went above what was confirmed
    object["max_total_sats"] = (double)request.maxTotalSats;
    if (!request.label.isEmpty())
        object["label"] = request.label;
    // Left out, the daemon takes "external": the invoice is paid outside it
    if (!request.pay.isEmpty())
        object["pay"] = request.pay;
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

void HttpSwapsBackend::requestInfo()
{
    send(Info, "/v1/info");
}

void HttpSwapsBackend::requestOffers(const QString& chain, const QString& network)
{
    QUrlQuery query;
    query.addQueryItem("chain", chain);
    query.addQueryItem("network", network);
    send(Offers, "/v1/offers?" + query.toString(QUrl::FullyEncoded));
}

void HttpSwapsBackend::requestQuote(const QString& chain, const QString& network, const QString& offerId, double amount)
{
    QJsonObject object;
    object["chain"] = chain;
    object["network"] = network;
    object["offer_id"] = offerId;
    object["amount"] = amount;
    send(Quote, "/v1/quote", QJsonDocument(object).toJson(QJsonDocument::Compact), true);
}

void HttpSwapsBackend::createSwap(const SwapRequest& request)
{
    send(Create, "/v1/swaps", body(request), true);
}

void HttpSwapsBackend::requestSwap(const QString& id)
{
    // The id becomes part of the path: only what the daemon gives as ids
    if (!QRegExp("[0-9a-fA-F]{1,64}").exactMatch(id)) {
        QTimer::singleShot(0, this, [this]() { Q_EMIT failed(Swap, 400, tr("That is not the id of a swap")); });
        return;
    }
    send(Swap, "/v1/swaps/" + id);
}

void HttpSwapsBackend::requestSwaps()
{
    send(Swaps, "/v1/swaps");
}

bool HttpSwapsBackend::prepare(QNetworkRequest& request, const QString& path, QString& error) const
{
    if (base.isEmpty()) {
        error = tr("The address of the swap daemon is not set");
        return false;
    }
    const QUrl url(base.toString(QUrl::RemoveUserInfo | QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment) + path, QUrl::StrictMode);
    // Whatever the path is, the request goes to the address that was set and nowhere else
    if (!url.isValid() || url.scheme() != base.scheme() || url.host() != base.host() || url.port() != base.port() || !url.userInfo().isEmpty()) {
        error = tr("The request was not sent: it would not go to the swap daemon");
        return false;
    }
    request = QNetworkRequest(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Accept", "application/json");
    QFile cookie(cookieFile);
    if (!cookieFile.isEmpty() && cookie.open(QIODevice::ReadOnly)) {
        const QByteArray token = cookie.read(4096).trimmed();
        if (!token.isEmpty() && !token.contains('\n') && !token.contains('\r'))
            request.setRawHeader("Authorization", "Bearer " + token);
    }
    return true;
}

void HttpSwapsBackend::openEvents()
{
    closeEvents();
    QNetworkRequest request;
    QString error;
    if (!prepare(request, "/v1/events", error)) {
        QTimer::singleShot(0, this, [this, error]() { Q_EMIT eventsClosed(error); });
        return;
    }
    request.setRawHeader("Accept", "text/event-stream");
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    events = manager->get(request);
    connect(events, &QNetworkReply::metaDataChanged, this, &HttpSwapsBackend::eventsHead);
    connect(events, &QNetworkReply::readyRead, this, &HttpSwapsBackend::eventsData);
    connect(events, &QNetworkReply::finished, this, [this]() {
        const int status = events->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        eventsEnded(status == 200 ? tr("The swap daemon ended its events") : status == 0 ? events->errorString() : tr("The swap daemon answered with status %1").arg(status));
    });
    eventsTimer->start(eventsSilence);
}

void HttpSwapsBackend::closeEvents()
{
    eventsTimer->stop();
    eventsBuffer.clear();
    eventName.clear();
    eventData.clear();
    fEventsOpen = false;
    if (!events)
        return;
    QNetworkReply* reply = events;
    events = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
}

void HttpSwapsBackend::eventsEnded(const QString& why)
{
    if (!events)
        return;
    closeEvents();
    Q_EMIT eventsClosed(why);
}

void HttpSwapsBackend::eventsHead()
{
    if (!events || fEventsOpen || events->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
        return;
    if (!events->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("text/event-stream")) {
        eventsEnded(tr("The answer of the swap daemon was not understood"));
        return;
    }
    fEventsOpen = true;
    Q_EMIT eventsOpened();
}

void HttpSwapsBackend::eventsData()
{
    if (!events)
        return;
    eventsHead();
    if (!fEventsOpen) {
        // An error is told when the answer is over
        return;
    }
    eventsTimer->start(eventsSilence);
    eventsBuffer += events->readAll();
    int end;
    while ((end = eventsBuffer.indexOf('\n')) >= 0) {
        QByteArray line = eventsBuffer.left(end);
        eventsBuffer.remove(0, end + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.isEmpty()) {
            // The end of one event
            const QByteArray name = eventName, data = eventData;
            eventName.clear();
            eventData.clear();
            if (name == "swap" && !data.isEmpty()) {
                const QJsonDocument document = QJsonDocument::fromJson(data);
                if (document.isObject() && !str(document.object(), "id").isEmpty())
                    Q_EMIT swapEvent(swapFrom(document.object()));
                if (!events)
                    return;
            }
            continue;
        }
        if (line.startsWith(':'))
            continue;   // a comment: the daemon is there
        const int colon = line.indexOf(':');
        const QByteArray field = colon < 0 ? line : line.left(colon);
        QByteArray value = colon < 0 ? QByteArray() : line.mid(colon + 1);
        if (value.startsWith(' '))
            value.remove(0, 1);
        if (field == "event")
            eventName = value;
        else if (field == "data")
            eventData += eventData.isEmpty() ? value : '\n' + value;
    }
    // A swap is a few hundred bytes: what grows without an end is not the daemon
    if (eventsBuffer.size() + eventData.size() > 1024 * 1024)
        eventsEnded(tr("The answer of the swap daemon was not understood"));
}

void HttpSwapsBackend::send(Call call, const QString& path, const QByteArray& body, bool fPost)
{
    QNetworkRequest request;
    QString error;
    if (!prepare(request, path, error)) {
        QTimer::singleShot(0, this, [this, call, error]() { Q_EMIT failed(call, 0, error); });
        return;
    }
    QNetworkReply* reply;
    if (fPost) {
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        reply = manager->post(request, body);
    } else {
        reply = manager->get(request);
    }
    QTimer* timer = new QTimer(reply);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, reply, &QNetworkReply::abort);
    timer->start(call == Create ? longTimeout : shortTimeout);
    connect(reply, &QNetworkReply::finished, this, [this, call, reply]() { finished(call, reply); });
}

void HttpSwapsBackend::finished(Call call, QNetworkReply* reply)
{
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 0) {
        Q_EMIT failed(call, 0, reply->error() == QNetworkReply::OperationCanceledError ? tr("The swap daemon did not answer in time") : reply->errorString());
        return;
    }
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(reply->readAll(), &parse);
    const QJsonObject object = document.object();
    if (status != 200 && status != 201) {
        const QString error = str(object, "error");
        Q_EMIT failed(call, status, error.isEmpty() ? tr("The swap daemon answered with status %1").arg(status) : error);
        return;
    }
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        Q_EMIT failed(call, status, tr("The answer of the swap daemon was not understood"));
        return;
    }
    switch (call) {
    case Info:
        Q_EMIT infoReady(infoFrom(object));
        break;
    case Offers: {
        QList<SwapOffer> offers;
        for (const QJsonValue& value : object.value("offers").toArray())
            offers << offerFrom(value.toObject());
        Q_EMIT offersReady(offers);
        break;
    }
    case Quote:
        Q_EMIT quoteReady(quoteFrom(object));
        break;
    case Create:
        Q_EMIT swapCreated(swapFrom(object));
        break;
    case Swap:
        Q_EMIT swapReady(swapFrom(object));
        break;
    case Swaps: {
        QList<SwapRecord> swaps;
        for (const QJsonValue& value : object.value("swaps").toArray())
            swaps << swapFrom(value.toObject());
        Q_EMIT swapsReady(swaps);
        break;
    }
    }
}
