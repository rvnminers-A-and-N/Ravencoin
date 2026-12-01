// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_PRICEFEED_H
#define RAVEN_QT_PRICEFEED_H

#include <QMap>
#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>

QT_BEGIN_NAMESPACE
class QByteArray;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;
QT_END_NAMESPACE

/** Where the market price comes from. All that is special about a source is here, so that it can be changed. */
class PriceSource
{
public:
    virtual ~PriceSource() {}

    virtual QUrl url() const = 0;
    /** Prices of one coin by currency ("usd", "btc"). False if the answer isn't understood. */
    virtual bool parse(const QByteArray& answer, QMap<QString, double>& prices) const = 0;
    /** The host, for the options */
    virtual QString host() const { return url().host(); }
    /** What the terms of the source want to be shown next to the price */
    virtual QString attributionText() const = 0;
    virtual QString attributionUrl() const = 0;
};

/** The simple price of CoinGecko, which needs no key. */
class CoinGeckoSource : public PriceSource
{
public:
    /** The coin is the id that CoinGecko gives it */
    explicit CoinGeckoSource(const QString& coin = defaultCoin(), const QString& base = "https://api.coingecko.com");

    QUrl url() const override;
    bool parse(const QByteArray& answer, QMap<QString, double>& prices) const override;
    QString attributionText() const override;
    QString attributionUrl() const override;

    static QString defaultCoin();

private:
    const QString coin;
    const QString base;
};

/** Asks the source for the market price once in a while. Does nothing until it is started. */
class PriceFeed : public QObject
{
    Q_OBJECT

public:
    PriceFeed(std::unique_ptr<PriceSource> source, QObject* parent);

    const PriceSource& source() const { return *priceSource; }
    bool isRunning() const { return fRunning; }
    /** Times in milliseconds, tests make them shorter */
    void setTimes(int interval, int maxInterval, int timeout);

public Q_SLOTS:
    void start();
    void stop();

Q_SIGNALS:
    /** Empty when there is no price */
    void pricesChanged(const QMap<QString, double>& prices);

private Q_SLOTS:
    void request();
    void received();
    void timedOut();

private:
    std::unique_ptr<PriceSource> priceSource;
    QNetworkAccessManager* manager;
    QNetworkReply* reply;
    QTimer* nextTimer;
    QTimer* timeoutTimer;
    bool fRunning;
    int interval;
    int maxInterval;
    int timeout;
    int failures;

    void finish(const QMap<QString, double>& prices);
};

#endif // RAVEN_QT_PRICEFEED_H
