// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_SWAPSBACKEND_H
#define RAVEN_QT_SWAPSBACKEND_H

#include <QList>
#include <QObject>
#include <QString>

/** A chain that the swap daemon serves (GET /v1/info) */
struct SwapChain
{
    QString chain;          //!< ravencoin or evrmore
    QString network;        //!< mainnet, testnet or regtest
    QString name;
    QString ticker;
    QString backend;        //!< rpc (a node with the address index) or electrum
    int nodeHeight = 0;
    int offers = 0;
};

struct SwapInfo
{
    int api = 0;
    QString version;
    bool fPayNode = false;  //!< the daemon has a Lightning node of its own
    QList<SwapChain> chains;
};

/** An offer of a swap service: coins or an asset for a Lightning payment */
struct SwapOffer
{
    QString id;
    QString swapservice;
    QString asset;          //!< empty for the coin
    double min = 0;
    double max = 0;
    double ratePerBtc = 0;  //!< coin or asset units per BTC
    double coinRatePerBtc = 0;
    double bundle = 0;      //!< coin that comes with an asset to pay its sweep
    double fee = 0;
    QString feeType;
    qint64 created = 0;
};

struct SwapQuote
{
    QString offerId;
    QString asset;
    double amount = 0;
    double takeAmount = 0;
    qint64 totalSats = 0;   //!< exactly what the invoice will ask for
    qint64 htlcSats = 0;
    qint64 assetSats = 0;
};

/** What is sent to make a swap. maxTotalSats is what the user confirmed and is always sent. */
struct SwapRequest
{
    QString chain;
    QString network;
    QString offerId;
    double amount = 0;
    QString receiveAddress;
    qint64 maxTotalSats = 0;
    QString label;
};

/** A swap as the daemon tells it */
struct SwapRecord
{
    QString id;
    QString chain;
    QString network;
    QString state;          //!< taking, invoice, funded, swept, completed, expired or failed
    QString label;
    QString bolt11;
    qint64 invoiceExpiresAt = 0;    //!< milliseconds
    qint64 totalSats = 0;
    QString asset;
    double amount = 0;
    QString receiveAddress;
    QString paymentHash;
    QString htlcAddress;
    int timelock = 0;
    QString swapservice;
    QString offerId;
    qint64 created = 0;     //!< milliseconds
    qint64 updated = 0;
    QString fundingTxid;
    QString sweepTxid;
    QString error;

    /** Nothing more happens to it */
    bool isTerminal() const { return state == "completed" || state == "expired" || state == "failed"; }
};

/**
 * What the swaps page needs from the swap daemon (rvnlight-buyerd, API v1). Every request is answered later by its signal, or by
 * failed(). HttpSwapsBackend talks to the daemon on this computer; the tests give a fake one.
 */
class SwapsBackend : public QObject
{
    Q_OBJECT

public:
    enum Call { Info, Offers, Quote, Create, Swap, Swaps };

    explicit SwapsBackend(QObject* parent = nullptr) : QObject(parent) {}

    /** Where the daemon is and where its token is read from; false and why if that is not a place on this computer */
    virtual bool setEndpoint(const QString& url, const QString& cookieFile, QString& error) = 0;
    virtual void requestInfo() = 0;
    /** The offers of a chain, for the coin and for assets */
    virtual void requestOffers(const QString& chain, const QString& network) = 0;
    virtual void requestQuote(const QString& chain, const QString& network, const QString& offerId, double amount) = 0;
    virtual void createSwap(const SwapRequest& request) = 0;
    virtual void requestSwap(const QString& id) = 0;
    virtual void requestSwaps() = 0;

Q_SIGNALS:
    void infoReady(const SwapInfo& info);
    void offersReady(const QList<SwapOffer>& offers);
    void quoteReady(const SwapQuote& quote);
    void swapCreated(const SwapRecord& swap);
    void swapReady(const SwapRecord& swap);
    void swapsReady(const QList<SwapRecord>& swaps);
    /** status is that of HTTP; 0 when the daemon did not answer */
    void failed(int call, int status, const QString& error);
};

#endif // RAVEN_QT_SWAPSBACKEND_H
