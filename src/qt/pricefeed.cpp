// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "pricefeed.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

static const int INTERVAL = 10 * 60 * 1000;          // milliseconds
static const int MAX_INTERVAL = 6 * 60 * 60 * 1000;
static const int TIMEOUT = 15 * 1000;
static const qint64 MAX_ANSWER = 64 * 1024;          // bytes; the answer has less than 100

CoinGeckoSource::CoinGeckoSource(const QString& _coin, const QString& _base) :
    coin(_coin),
    base(_base)
{
}

QString CoinGeckoSource::defaultCoin()
{
    return "ravencoin";
}

QUrl CoinGeckoSource::url() const
{
    return QUrl(base + "/api/v3/simple/price?ids=" + coin + "&vs_currencies=usd,btc");
}

bool CoinGeckoSource::parse(const QByteArray& answer, QMap<QString, double>& prices) const
{
    const QJsonObject object = QJsonDocument::fromJson(answer).object().value(coin).toObject();
    prices.clear();
    for (const QString& currency : {QString("usd"), QString("btc")}) {
        const double price = object.value(currency).toDouble(-1);
        if (price > 0)
            prices[currency] = price;
    }
    return !prices.isEmpty();
}

bool CoinGeckoSource::isKey(const QString& key)
{
    if (key.size() > 100)
        return false;
    for (const QChar& c : key) {
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '-' && c != '_')
            return false;
    }
    return !key.isEmpty();
}

QString CoinGeckoSource::keyUrl()
{
    return "https://www.coingecko.com/en/api/pricing";
}

void CoinGeckoSource::setKey(const QString& _key)
{
    key = isKey(_key) ? _key.toLatin1() : QByteArray();
}

bool CoinGeckoSource::mayHaveKey(const QUrl& url) const
{
    return url.scheme() == "https" && url.host() == "api.coingecko.com" && url.port(443) == 443;
}

QList<std::pair<QByteArray, QByteArray> > CoinGeckoSource::headers(const QUrl& url) const
{
    // The header of the demo keys; as a parameter the key would be in the address
    QList<std::pair<QByteArray, QByteArray> > list;
    if (!key.isEmpty() && mayHaveKey(url))
        list.append(std::make_pair(QByteArray("x-cg-demo-api-key"), key));
    return list;
}

bool CoinGeckoSource::isKeyRefused(int httpStatus, const QByteArray& answer) const
{
    if (key.isEmpty())
        return false;
    if (httpStatus == 401)
        return true;
    // 10002 missing key, 10010 and 10011 wrong kind of key
    const QJsonObject object = QJsonDocument::fromJson(answer).object();
    const int code = object.value("status").toObject().value("error_code").toInt(object.value("error_code").toInt());
    return httpStatus != 200 && (code == 10002 || code == 10010 || code == 10011);
}

QString CoinGeckoSource::attributionText() const
{
    // Wording and link of the attribution guide; the terms want it to be legible and at least of size 10
    return "Powered by CoinGecko API";
}

QString CoinGeckoSource::attributionUrl() const
{
    return "https://www.coingecko.com/en/api/";
}

PriceFeed::PriceFeed(std::unique_ptr<PriceSource> source, QObject* parent) :
    QObject(parent),
    priceSource(std::move(source)),
    manager(new QNetworkAccessManager(this)),
    reply(nullptr),
    nextTimer(new QTimer(this)),
    timeoutTimer(new QTimer(this)),
    fRunning(false),
    state(Off),
    interval(INTERVAL),
    maxInterval(MAX_INTERVAL),
    timeout(TIMEOUT),
    failures(0)
{
    nextTimer->setSingleShot(true);
    timeoutTimer->setSingleShot(true);
    connect(nextTimer, SIGNAL(timeout()), this, SLOT(request()));
    connect(timeoutTimer, SIGNAL(timeout()), this, SLOT(timedOut()));
}

void PriceFeed::setTimes(int _interval, int _maxInterval, int _timeout)
{
    interval = _interval;
    maxInterval = _maxInterval;
    timeout = _timeout;
}

QString PriceFeed::statusText() const
{
    switch (state) {
    case Waiting: return tr("Asking %1 for the market price...").arg(priceSource->host());
    case NoNetwork: return tr("No market price: %1 can't be reached.").arg(priceSource->host());
    case NoAnswer: return tr("No market price: %1 doesn't answer.").arg(priceSource->host());
    case KeyRefused: return tr("No market price: %1 refuses your API key. Check it in the options.").arg(priceSource->host());
    case RateLimited: return priceSource->hasKey() ? tr("No market price: %1 limits how often it is asked.").arg(priceSource->host()) :
                                                     tr("No market price: %1 limits how often it is asked. A free API key helps, see the options.").arg(priceSource->host());
    case Refused: return tr("No market price: %1 refuses to answer.").arg(priceSource->host());
    case NoPrice: return tr("No market price: the answer of %1 has none.").arg(priceSource->host());
    default: return QString();
    }
}

void PriceFeed::setKey(const QString& key)
{
    priceSource->setKey(key);
    if (!fRunning)
        return;
    dropReply();
    failures = 0;
    state = Waiting;
    nextTimer->start(0);
    Q_EMIT statusChanged();
}

void PriceFeed::start()
{
    if (fRunning)
        return;
    fRunning = true;
    failures = 0;
    state = Waiting;
    // A key that is set together with this is used for the first request
    nextTimer->start(0);
    Q_EMIT statusChanged();
}

void PriceFeed::stop()
{
    fRunning = false;
    state = Off;
    nextTimer->stop();
    dropReply();
    Q_EMIT pricesChanged(QMap<QString, double>());
    Q_EMIT statusChanged();
}

void PriceFeed::dropReply()
{
    timeoutTimer->stop();
    if (!reply)
        return;
    disconnect(reply, 0, this, 0);
    reply->abort();
    reply->deleteLater();
    reply = nullptr;
}

void PriceFeed::request()
{
    if (!fRunning || reply)
        return;

    const QUrl url = priceSource->url();
    QNetworkRequest networkRequest(url);
    // Nothing that tells users apart: no cookies, no language, the same agent for everyone
    networkRequest.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    networkRequest.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    networkRequest.setRawHeader("Accept-Language", "en");
    networkRequest.setRawHeader("User-Agent", "Mozilla/5.0");
    networkRequest.setRawHeader("Accept", "application/json");
    for (const auto& header : priceSource->headers(url))
        networkRequest.setRawHeader(header.first, header.second);
    // Another host is not what the user agreed to, and would be sent the headers
#if QT_VERSION >= QT_VERSION_CHECK(5, 9, 0)
    networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#endif

    reply = manager->get(networkRequest);
    reply->setReadBufferSize(MAX_ANSWER + 1); // more than that isn't read, and times out
    connect(reply, SIGNAL(finished()), this, SLOT(received()));
    timeoutTimer->start(timeout);
}

void PriceFeed::received()
{
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray answer = reply->bytesAvailable() <= MAX_ANSWER ? reply->readAll() : QByteArray();

    QMap<QString, double> prices;
    if (httpStatus == 200 && reply->error() == QNetworkReply::NoError)
        finish(priceSource->parse(answer, prices) ? Good : NoPrice, prices);
    else if (httpStatus == 0)
        finish(NoNetwork, prices);
    else if (httpStatus == 429)
        finish(RateLimited, prices, reply->rawHeader("Retry-After").toInt());
    else
        finish(priceSource->isKeyRefused(httpStatus, answer) ? KeyRefused : Refused, prices);
}

void PriceFeed::timedOut()
{
    finish(NoAnswer, QMap<QString, double>());
}

void PriceFeed::finish(Status status, const QMap<QString, double>& prices, int retryAfter)
{
    dropReply();
    if (!fRunning)
        return;

    // A source that fails or refuses is asked less and less often, and not before it wants to be
    failures = prices.isEmpty() ? failures + 1 : 0;
    qint64 wait = interval;
    for (int i = 0; i < failures && wait < maxInterval; i++)
        wait *= 2;
    wait = qMax<qint64>(wait, qBound(0, retryAfter, 24 * 60 * 60) * 1000LL);
    nextTimer->start((int)qMin<qint64>(wait, maxInterval));
    state = status;
    Q_EMIT pricesChanged(prices);
    Q_EMIT statusChanged();
}
