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

HttpSwapsBackend::HttpSwapsBackend(QObject* parent) : SwapsBackend(parent), manager(new QNetworkAccessManager(this))
{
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

void HttpSwapsBackend::send(Call call, const QString& path, const QByteArray& body, bool fPost)
{
    if (base.isEmpty()) {
        QTimer::singleShot(0, this, [this, call]() { Q_EMIT failed(call, 0, tr("The address of the swap daemon is not set")); });
        return;
    }
    const QUrl url(base.toString(QUrl::RemoveUserInfo | QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment) + path, QUrl::StrictMode);
    // Whatever the path is, the request goes to the address that was set and nowhere else
    if (!url.isValid() || url.scheme() != base.scheme() || url.host() != base.host() || url.port() != base.port() || !url.userInfo().isEmpty()) {
        QTimer::singleShot(0, this, [this, call]() { Q_EMIT failed(call, 0, tr("The request was not sent: it would not go to the swap daemon")); });
        return;
    }
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Accept", "application/json");
    QFile cookie(cookieFile);
    if (!cookieFile.isEmpty() && cookie.open(QIODevice::ReadOnly)) {
        const QByteArray token = cookie.read(4096).trimmed();
        if (!token.isEmpty() && !token.contains('\n') && !token.contains('\r'))
            request.setRawHeader("Authorization", "Bearer " + token);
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
