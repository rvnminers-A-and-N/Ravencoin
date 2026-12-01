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

void PriceFeed::start()
{
    if (fRunning)
        return;
    fRunning = true;
    failures = 0;
    request();
}

void PriceFeed::stop()
{
    fRunning = false;
    nextTimer->stop();
    timeoutTimer->stop();
    if (reply) {
        disconnect(reply, 0, this, 0);
        reply->abort();
        reply->deleteLater();
        reply = nullptr;
    }
    Q_EMIT pricesChanged(QMap<QString, double>());
}

void PriceFeed::request()
{
    if (!fRunning || reply)
        return;

    QNetworkRequest networkRequest(priceSource->url());
    // Nothing that tells users apart: no cookies, no language, the same agent for everyone
    networkRequest.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    networkRequest.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    networkRequest.setRawHeader("Accept-Language", "en");
    networkRequest.setRawHeader("User-Agent", "Mozilla/5.0");
    networkRequest.setRawHeader("Accept", "application/json");

    // Redirections aren't followed: that is the default, and another host is not what the user agreed to
    reply = manager->get(networkRequest);
    reply->setReadBufferSize(MAX_ANSWER + 1); // more than that isn't read, and times out
    connect(reply, SIGNAL(finished()), this, SLOT(received()));
    timeoutTimer->start(timeout);
}

void PriceFeed::received()
{
    QMap<QString, double> prices;
    if (reply->error() == QNetworkReply::NoError && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 && reply->bytesAvailable() <= MAX_ANSWER)
        priceSource->parse(reply->readAll(), prices);
    finish(prices);
}

void PriceFeed::timedOut()
{
    if (reply) {
        disconnect(reply, 0, this, 0);
        reply->abort();
    }
    finish(QMap<QString, double>());
}

void PriceFeed::finish(const QMap<QString, double>& prices)
{
    timeoutTimer->stop();
    if (reply) {
        reply->deleteLater();
        reply = nullptr;
    }
    if (!fRunning)
        return;

    // A source that fails or refuses is asked less and less often
    failures = prices.isEmpty() ? failures + 1 : 0;
    qint64 wait = interval;
    for (int i = 0; i < failures && wait < maxInterval; i++)
        wait *= 2;
    nextTimer->start((int)qMin<qint64>(wait, maxInterval));
    Q_EMIT pricesChanged(prices);
}
