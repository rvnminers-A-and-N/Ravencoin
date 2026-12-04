// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_HTTPSWAPSBACKEND_H
#define RAVEN_QT_HTTPSWAPSBACKEND_H

#include "swapsbackend.h"

#include <QByteArray>
#include <QUrl>

QT_BEGIN_NAMESPACE
class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTimer;
QT_END_NAMESPACE

/**
 * The swap daemon over HTTP (rvnlight-buyerd, API v1). It only ever connects to the address that was set, which has to be a
 * loopback address: no proxy, no redirects. The token is read from the daemon's cookie file for every request, since the daemon
 * writes a new one each time it starts.
 */
class HttpSwapsBackend : public SwapsBackend
{
    Q_OBJECT

public:
    explicit HttpSwapsBackend(QObject* parent = nullptr);

    bool setEndpoint(const QString& url, const QString& cookieFile, QString& error) override;
    void requestInfo() override;
    void requestOffers(const QString& chain, const QString& network) override;
    void requestQuote(const QString& chain, const QString& network, const QString& offerId, double amount) override;
    void createSwap(const SwapRequest& request) override;
    void requestSwap(const QString& id) override;
    void requestSwaps() override;
    void openEvents() override;
    void closeEvents() override;

    /** The base address requests go to; empty until one is set */
    QUrl endpoint() const { return base; }
    /** Milliseconds a request may take; making a swap gets the long one, as the swap service has to answer */
    void setTimeouts(int shortMs, int longMs);
    /** Milliseconds the events may be silent before they count as lost; the daemon sends a line every 15 s */
    void setEventsSilence(int ms) { eventsSilence = ms; }
    bool eventsOpen() const { return fEventsOpen; }

    /** http://<loopback address>[:port] and nothing else; the normalised address, or empty and the error */
    static QUrl checkedEndpoint(const QString& url, QString& error);
    static SwapInfo infoFrom(const QJsonObject& object);
    static SwapOffer offerFrom(const QJsonObject& object);
    static SwapQuote quoteFrom(const QJsonObject& object);
    static SwapRecord swapFrom(const QJsonObject& object);
    static QByteArray body(const SwapRequest& request);

private:
    /** A request to the address that was set and nowhere else, with the token; false and why if there is no such request */
    bool prepare(QNetworkRequest& request, const QString& path, QString& error) const;
    void send(Call call, const QString& path, const QByteArray& body = QByteArray(), bool fPost = false);
    void eventsHead();
    void eventsData();
    void eventsEnded(const QString& why);
    void finished(Call call, QNetworkReply* reply);

    QNetworkAccessManager* manager;
    QUrl base;
    QString cookieFile;
    int shortTimeout = 15000;
    int longTimeout = 90000;
    QNetworkReply* events = nullptr;
    QTimer* eventsTimer;
    int eventsSilence = 45000;
    bool fEventsOpen = false;
    QByteArray eventsBuffer;
    QByteArray eventName;
    QByteArray eventData;
};

#endif // RAVEN_QT_HTTPSWAPSBACKEND_H
