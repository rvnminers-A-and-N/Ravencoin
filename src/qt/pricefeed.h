// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_PRICEFEED_H
#define RAVEN_QT_PRICEFEED_H

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>
#include <utility>

QT_BEGIN_NAMESPACE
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
    /** A key of the user for this source, empty for none */
    virtual void setKey(const QString& key) { Q_UNUSED(key); }
    virtual bool hasKey() const { return false; }
    /** Headers for a request to this address. The key is only among them if the address is the source itself, over TLS. */
    virtual QList<std::pair<QByteArray, QByteArray> > headers(const QUrl& url) const { Q_UNUSED(url); return QList<std::pair<QByteArray, QByteArray> >(); }
    /** Whether an answer that is an error says that the key is wrong */
    virtual bool isKeyRefused(int httpStatus, const QByteArray& answer) const { Q_UNUSED(httpStatus); Q_UNUSED(answer); return false; }
    /** What the terms of the source want to be shown next to the price */
    virtual QString attributionText() const = 0;
    virtual QString attributionUrl() const = 0;
};

/** The simple price of CoinGecko. It needs no key, but can have the key of a free demo account. */
class CoinGeckoSource : public PriceSource
{
public:
    /** The coin is the id that CoinGecko gives it */
    explicit CoinGeckoSource(const QString& coin = defaultCoin(), const QString& base = "https://api.coingecko.com");

    QUrl url() const override;
    bool parse(const QByteArray& answer, QMap<QString, double>& prices) const override;
    void setKey(const QString& key) override;
    bool hasKey() const override { return !key.isEmpty(); }
    QList<std::pair<QByteArray, QByteArray> > headers(const QUrl& url) const override;
    bool isKeyRefused(int httpStatus, const QByteArray& answer) const override;
    QString attributionText() const override;
    QString attributionUrl() const override;

    static QString defaultCoin();
    /** Whether a text can be a key: what else there is in it could change the request */
    static bool isKey(const QString& key);
    /** Where one gets a key */
    static QString keyUrl();

protected:
    /** Whether the key may be sent to this address */
    virtual bool mayHaveKey(const QUrl& url) const;

private:
    const QString coin;
    const QString base;
    QByteArray key;
};

/** Asks the source for the market price once in a while. Does nothing until it is started. */
class PriceFeed : public QObject
{
    Q_OBJECT

public:
    enum Status {
        Off,
        Waiting,        //!< for the first answer
        Good,
        NoNetwork,
        NoAnswer,       //!< not in time
        KeyRefused,
        RateLimited,
        Refused,        //!< for another reason
        NoPrice         //!< the answer isn't understood
    };

    PriceFeed(std::unique_ptr<PriceSource> source, QObject* parent);

    const PriceSource& source() const { return *priceSource; }
    bool isRunning() const { return fRunning; }
    Status status() const { return state; }
    /** The status in words, empty when there is nothing to tell */
    QString statusText() const;
    /** A new key is used at once */
    void setKey(const QString& key);
    /** Times in milliseconds, tests make them shorter */
    void setTimes(int interval, int maxInterval, int timeout);

public Q_SLOTS:
    void start();
    void stop();

Q_SIGNALS:
    /** Empty when there is no price */
    void pricesChanged(const QMap<QString, double>& prices);
    void statusChanged();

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
    Status state;
    int interval;
    int maxInterval;
    int timeout;
    int failures;

    void dropReply();
    void finish(Status status, const QMap<QString, double>& prices, int retryAfter = 0);
};

#endif // RAVEN_QT_PRICEFEED_H
