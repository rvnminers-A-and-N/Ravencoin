// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TRADEBACKEND_H
#define RAVEN_QT_TRADEBACKEND_H

#include "assetpage.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** One side of a trade: an amount of an asset, or coins. Amounts are decimal texts, exactly as the core prints them. */
struct TradeAmount
{
    QString asset;      //!< empty for coins
    QString quantity;   //!< of the asset, or the coins
    QString kind;       //!< of the asset: root, sub, unique, owner token, restricted, qualifier, ...
    // Assets of this wallet (myAssets) only, assets_v3:
    int expiryHeight = 0;   //!< a unique that expires: no move but a burn or consumption from this height on; 0: never
    bool expired = false;   //!< expired for the next block: never offered
    QString locked;         //!< of quantity, held in outputs locked by not_before; empty: none
    int lockedUntil = 0;    //!< the first height at which a locked output can move

    bool isCoins() const { return asset.isEmpty(); }
    bool isOwnerToken() const { return asset.endsWith('!'); }
    bool operator==(const TradeAmount& other) const { return asset == other.asset && quantity == other.quantity; }
};

/** A toll a take owes the holder of a tolled asset (tolls.md), one per tolled leg, as decodeoffer shows it. */
struct OfferToll
{
    QString side;       //!< give or want: the leg of the offer it is on
    QString asset;
    QString quantity;   //!< of the asset that moves
    QString tollFee;    //!< coins per unit, a decimal text
    QString address;    //!< who gets it
    qint64 toll = 0;    //!< coins, in satoshis
    QString paidBy;     //!< taker (the taker's transaction pays every toll, G3)
    // assets_v3 percentage tolls: toll is the largest of fixed, percent and minimum (PT-10)
    QString mode;       //!< fixed or percentage
    int bps = 0;        //!< basis points of the coin the seller of the asset receives
    qint64 fixed = 0;   //!< the per-unit part, in satoshis
    qint64 percent = 0; //!< the percentage part, in satoshis
    qint64 minimum = 0; //!< the floor, in satoshis; 0: none
    QString note;       //!< why only the floor applies, if so

    bool isPercentage() const { return mode == "percentage"; }
};

/** An offer as the core reads it (decodeoffer, listoffers). */
struct OfferView
{
    QString text;           //!< the offer itself
    bool valid = false;
    QString state;          //!< open, unconfirmed, expired, spent, invalid; for the offers of this wallet also taken, cancelled
    QString kind;           //!< sell, buy, swap
    TradeAmount give;       //!< what the maker gives = what the taker receives
    TradeAmount want;       //!< what the maker wants = what the taker gives
    QString price;          //!< coins for one unit of the asset; empty for swaps
    QString outpoint;
    int expiryHeight = -1;  //!< -1: none
    int blocksLeft = -1;
    int rungIndex = 0;
    int rungCount = 0;      //!< 0: not a part of a ladder
    bool legacy = false;    //!< no envelope: no expiry, no chain
    bool thisChain = true;
    bool mine = false;
    int confirmations = 0;
    QString label;
    QString spentBy;
    QStringList warnings;
    QStringList errors;
    QList<OfferToll> tolls;     //!< empty when nothing is tolled, or before tolls is active
    qint64 totalToll = 0;
    QStringList neverFills;     //!< assets_v3: why no take can ever succeed (a lock past the expiry, an expired unique)
    QStringList fillWarnings;   //!< assets_v3: what delays a take
    bool canFill = true;
};

/** What the user asks for on the Create tab. */
struct OfferRequest
{
    TradeAmount give;
    TradeAmount want;
    int expiryBlocks = 1440;    //!< 0: no expiry
    int parts = 1;
    QString address;            //!< where what is asked for goes; empty: a new address
    QString label;
    bool allowOwnerToken = false;

    bool operator==(const OfferRequest& o) const
    {
        return give == o.give && want == o.want && expiryBlocks == o.expiryBlocks && parts == o.parts && address == o.address &&
               label == o.label && allowOwnerToken == o.allowOwnerToken;
    }
};

/** A created offer, or what creating it would take (dry run). */
struct OfferCreated
{
    QStringList offers;
    QStringList outpoints;
    bool needsSetup = false;
    qint64 setupFee = 0;
    qint64 setupTolls = 0;      //!< tolls the setup transaction pays (moving a tolled asset to yourself)
    QString setupTxid;
    QStringList warnings;
};

/** A take, or what taking would do (dry run). */
struct OfferTake
{
    OfferView offer;
    TradeAmount youGive;
    TradeAmount youReceive;
    qint64 fee = 0;
    qint64 tolls = 0;       //!< coins to toll holders, paid by the taker
    QString address;        //!< where what is received goes
    QString txid;           //!< empty in a dry run
    QStringList warnings;
};

/** An HTLC (decodehtlc, the contracts of this wallet). */
struct HTLCView
{
    QString script;
    QString address;
    QString tmpl;           //!< evrlight, sisyphus
    QString hash;
    QString recipientAddress;
    QString refundAddress;
    qint64 locktime = 0;
    bool timeLock = false;  //!< locktime is a time, not a height
    qint64 refundOpensIn = 0;   //!< blocks or seconds
    bool mineRecipient = false;
    bool mineRefund = false;
    QString state;          //!< unfunded, funded, spent
    QList<TradeAmount> outputs;
    QString secret;         //!< known to this wallet
    QString claimTxid;
    QString fundTxid;
    QString label;
};

/** What the swap wizard asks for. */
struct HTLCRequest
{
    QString recipientPubkey;
    QString tmpl = "evrlight";
    QString hash;           //!< empty: the wallet makes the secret
    int blocks = 2880;
    TradeAmount fund;       //!< asset or coins; quantity empty: not funded
    QString fundCoins;      //!< coins along with an asset (EvrLight puts some with the asset)
    QString label;
};

struct HTLCCreated
{
    HTLCView contract;
    QString secret;
    QString txid;
    qint64 fee = 0;
};

/** What the Trade page needs from the core and the wallet. Everything goes through the RPC functions, so that the page does exactly what they do. */
class TradeBackend : public QObject
{
    Q_OBJECT

public:
    explicit TradeBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    virtual int height() const = 0;
    /** Whether assets can be held by a script hash (an HTLC) on this chain now */
    virtual bool assetsOnScriptHash() const = 0;

    /** As read last; listsChanged tells when there is something new */
    virtual QList<OfferView> myOffers() const = 0;
    virtual QList<HTLCView> myHTLCs() const = 0;
    /** Assets of this wallet with their amounts, for the Create tab */
    virtual QList<TradeAmount> myAssets() const = 0;

    /** Work in the background, one at a time. Returns false if there is work already. The signals tell the result. */
    virtual bool startDecode(const QString& text) = 0;
    virtual bool startCreate(const OfferRequest& request, bool fDryRun) = 0;    //!< needs an unlocked wallet unless a dry run
    virtual bool startTake(const QString& text, const QString& address, bool fAllowOwnerToken, bool fDryRun) = 0;
    //! what: an outpoint "txid:n", or "expired"
    virtual bool startCancel(const QString& what, bool fDryRun) = 0;
    virtual bool startCreateHTLC(const HTLCRequest& request, bool fDryRun) = 0;
    virtual bool startDecodeHTLC(const QString& text) = 0;   //!< script, address or txid
    virtual bool startSpendHTLC(const QString& script, const QString& secret, const QString& fundTxid, bool fRefund, bool fDryRun) = 0;
    virtual bool isWorking() const = 0;

    /** The tolls a take of this offer would owe, as decodeoffer would show them for the entered amounts (empty: none,
     *  or tolls not active); a percentage toll is reckoned on the coins of the other side */
    virtual QList<OfferToll> estimateTolls(const OfferRequest& request) const = 0;
    /** What giving away this token would hand over (token-controlled addresses it opens, a mineable owner's share); empty if nothing */
    virtual QStringList tokenWarnings(const QString& token) const = 0;
    /** A new public key of this wallet, for the other side of a swap */
    virtual QString newPubkey() = 0;
    virtual bool isWalletLocked() const = 0;
    virtual std::shared_ptr<void> unlockWallet() = 0;
    virtual QString formatCoins(qint64 amount) const = 0;
    /** The name of the coin of this chain */
    virtual QString coinName() const = 0;

Q_SIGNALS:
    void statusChanged();
    void listsChanged();
    /** error is empty on success */
    void decoded(const OfferView& offer, const QString& error);
    void created(const OfferRequest& request, const OfferCreated& result, bool fDryRun, const QString& error);
    void taken(const OfferTake& take, bool fDryRun, const QString& error);
    void cancelled(const QString& what, const QStringList& outpoints, const QString& txid, qint64 fee, bool fDryRun, const QString& error);
    void htlcCreated(const HTLCRequest& request, const HTLCCreated& result, bool fDryRun, const QString& error);
    void htlcDecoded(const HTLCView& contract, const QString& error);
    void htlcSpent(const QString& script, bool fRefund, const QString& txid, qint64 fee, bool fDryRun, const QString& error);
};

#endif // RAVEN_QT_TRADEBACKEND_H
