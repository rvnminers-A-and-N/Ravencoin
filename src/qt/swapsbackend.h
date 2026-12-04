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
    bool fToll = false;     //!< the asset has a toll (tolls deployment): the seller pays its holder with the funding
    double tollPerUnit = 0; //!< coin per unit of the asset
    QString tollAddress;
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
    bool fToll = false;         //!< the quote carries a toll
    qint64 tollSats = 0;        //!< coin that the funding pays the holder of the toll
    qint64 tollPriceSats = 0;   //!< its part of totalSats
    QString tollAddress;
    double tollPerUnit = 0;
    /** The node of the daemon states the same toll terms (Verified), contradicts them (Contradicted: the daemon refuses the
     *  swap), or can't tell (Unverified: stated by the seller only) */
    enum TollCheck { Unverified, Verified, Contradicted };
    TollCheck tollCheck = Unverified;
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
    QString pay;            //!< empty (external: the user pays the invoice) or "node" (the Lightning node of the daemon pays)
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
    qint64 tollSats = 0;    //!< coin that the funding paid the holder of the asset's toll
    QString tollAddress;
    QString pay;            //!< "external" or "node"; empty in records made before the daemon wrote it (external)
    QString lnPayment;      //!< with pay=node: "settled", or "failed: ..." when the node of the daemon could not pay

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
    /** Listen to what happens to the swaps (GET /v1/events): eventsOpened, then swapEvent for every change, until eventsClosed */
    virtual void openEvents() = 0;
    /** Stop listening; no signal follows */
    virtual void closeEvents() = 0;

Q_SIGNALS:
    void infoReady(const SwapInfo& info);
    void offersReady(const QList<SwapOffer>& offers);
    void quoteReady(const SwapQuote& quote);
    void swapCreated(const SwapRecord& swap);
    void swapReady(const SwapRecord& swap);
    void swapsReady(const QList<SwapRecord>& swaps);
    void eventsOpened();
    void swapEvent(const SwapRecord& swap);
    /** The daemon ended the events, or they could not be had; the page looks at its swap by asking again */
    void eventsClosed(const QString& why);
    /** status is that of HTTP; 0 when the daemon did not answer */
    void failed(int call, int status, const QString& error);
};

#endif // RAVEN_QT_SWAPSBACKEND_H
