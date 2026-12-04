// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_SWAPSPAGE_H
#define RAVEN_QT_SWAPSPAGE_H

#include "corepsbtbackend.h"
#include "swapsbackend.h"
#include "swapsdaemon.h"

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class PlatformStyle;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTimer;
QT_END_NAMESPACE

/** What the swaps page needs from this wallet and its node */
class SwapsWallet
{
public:
    virtual ~SwapsWallet() {}
    /** ravencoin or evrmore, as the swap daemon names chains */
    virtual QString chain() const = 0;
    /** mainnet, testnet or regtest */
    virtual QString network() const = 0;
    virtual bool hasAddressIndex() const = 0;
    virtual bool hasAssetIndex() const = 0;
    /** A new receiving address with a label */
    virtual bool newAddress(const QString& label, QString& address, QString& error) = 0;
    /** How a swap daemon that the wallet starts reaches the node of this wallet; false and why when it can't */
    virtual bool nodeRpc(QString& url, QString& user, QString& password, QString& error) const = 0;
    /** Whether text is an address of the chain and of this wallet; false and why when the node can't tell */
    virtual bool checkAddress(const QString& text, bool& fValid, bool& fMine, QString& error) = 0;
    /** The address a name points to now (resolvename), with what the node warns about it; false and why when it can't be had */
    virtual bool resolveName(const QString& name, QString& address, QStringList& warnings, QString& error) = 0;
};

/** What the page remembers for starting the swap daemon itself */
struct SwapsDaemonOptions
{
    QString nodePath;
    QString daemonPath;
    QString relays;         //!< as typed: separated by spaces or commas
    QString stateDir;
    QString lightningFile;
    bool fAutoStart = false;
};

class CoreSwapsWallet : public SwapsWallet
{
public:
    explicit CoreSwapsWallet(const CoreCaller& caller);
    QString chain() const override;
    QString network() const override;
    bool hasAddressIndex() const override;
    bool hasAssetIndex() const override;
    bool newAddress(const QString& label, QString& address, QString& error) override;
    bool nodeRpc(QString& url, QString& user, QString& password, QString& error) const override;
    bool checkAddress(const QString& text, bool& fValid, bool& fMine, QString& error) override;
    bool resolveName(const QString& name, QString& address, QStringList& warnings, QString& error) override;

    /** The daemon's name for a network of chainparams (main, test, regtest) */
    static QString networkName(const QString& id);

private:
    CoreCaller call;
};

/**
 * Buy coins or an asset with a Lightning payment, through the swap daemon rvnlight-buyerd that runs next to the wallet: the
 * offers of the swap services, a quote, the invoice to pay and the progress of the swap until the purchase is in this wallet.
 * The daemon does the protocol; this page gives it a new address of the wallet and shows what it says. The daemon runs on its
 * own, or the page starts it as a process of the wallet (the Daemon tab).
 */
class SwapsPage : public QDialog
{
    Q_OBJECT

public:
    /** The label of the addresses that swaps are received at */
    static const char* const ADDRESS_LABEL;

    SwapsPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    void setBackend(SwapsBackend* backend);
    void setWallet(SwapsWallet* wallet);
    /** Where the daemon is looked for; fRemember keeps what the user changes in the settings */
    void setEndpoint(const QString& url, const QString& cookieFile, bool fRemember = false);
    /** Milliseconds between two looks at a swap that is under way */
    void setPollInterval(int ms);
    void setClock(const std::function<qint64()>& clock);
    /** The daemon as a process of the wallet; the page starts and stops it but does not own it, so it outlives the window */
    void setDaemon(SwapsDaemon* daemon);
    void setDaemonOptions(const SwapsDaemonOptions& options);
    /** How often and how many times the page asks a daemon that it just started until it answers */
    void setConnectRetry(int ms, int tries);

    bool isConnected() const { return fConnected; }
    bool isBusy() const { return pending > 0; }
    /** The daemon tells what happens to the swaps; without that the page asks every few seconds */
    bool hasEvents() const { return fEvents; }
    const SwapRecord& swap() const { return current; }
    QTabWidget* tabs() const { return tabWidget; }

    /** What a state means, for the user */
    static QString stateText(const SwapRecord& swap);
    /** 10, 0.5, 10.0035: without zeros at the end */
    static QString formatAmount(double amount);
    /** A positive amount with at most eight decimals */
    static bool parseAmount(const QString& text, double& amount);
    static QString defaultUrl();
    /** The toll line of a quote, for the user */
    static QString tollText(const SwapQuote& quote);

public Q_SLOTS:
    void connectClicked();
    void refreshOffers();
    void quoteClicked();
    void swapClicked();
    void copyInvoice();
    void refreshHistory();
    void followClicked();
    void inputChanged();
    void receiveChanged();
    void assetChanged();
    void historySelected();
    void poll();
    void tick();
    void startDaemonClicked();
    void stopDaemonClicked();

private Q_SLOTS:
    void onDaemonStarted();
    void onDaemonStopped(const QString& why);
    void onDaemonLine(const QString& text);
    void retryConnect();
    void autoStartChanged();
    void onInfo(const SwapInfo& info);
    void onOffers(const QList<SwapOffer>& offers);
    void onQuote(const SwapQuote& quote);
    void onCreated(const SwapRecord& swap);
    void onSwap(const SwapRecord& swap);
    void onSwaps(const QList<SwapRecord>& swaps);
    void onFailed(int call, int status, const QString& error);
    void onEventsOpened();
    void onSwapEvent(const SwapRecord& swap);
    void onEventsClosed(const QString& why);

private:
    void updateButtons();
    void checkQuote();
    void showOffers();
    void showSwap();
    void showIndexNotice();
    void follow(const SwapRecord& swap);
    void update(const SwapRecord& swap);
    bool paysByNode(const SwapRecord& swap) const;
    /** Where the purchase goes: empty for a new address; the typed address of this wallet; or the one a typed name points to */
    bool receiveTarget(QString& address, QString& name, QStringList& warnings, QString& error);
    const SwapOffer* selectedOffer() const;
    const SwapChain* selectedChain() const;
    QString unit(const QString& asset) const;
    QString what(const QString& asset, double amount) const;
    qint64 now() const;

    const PlatformStyle* platformStyle;
    SwapsBackend* backend = nullptr;
    SwapsWallet* wallet = nullptr;
    bool fRemember = false;
    bool fConnected = false;
    bool fCreating = false;
    bool fPolling = false;
    bool fEvents = false;
    int pollsWithoutEvents = 0;
    bool fCreatingByNode = false;
    QString paidByNode;         //!< the id of the swap that was started with pay=node from this window
    int pending = 0;
    SwapInfo info;
    QList<SwapOffer> offers;
    QList<SwapRecord> history;
    SwapQuote quote;            //!< offerId is empty while there is none for what is chosen
    SwapRecord current;         //!< the swap that is shown; id is empty while there is none
    std::function<qint64()> clock;
    QTimer* pollTimer;
    QTimer* tickTimer;
    SwapsDaemon* daemon = nullptr;
    QTimer* connectTimer;
    int connectTries = 0;
    int maxConnectTries = 40;

    QLineEdit* url;
    QLineEdit* cookie;
    QPushButton* buttonConnect;
    QLabel* status;
    QLabel* notice;
    QLabel* indexNotice;
    QTabWidget* tabWidget;
    QComboBox* chain;
    QComboBox* asset;
    QLineEdit* amount;
    QLineEdit* receive;
    QTableWidget* offerTable;
    QPushButton* buttonOffers;
    QPushButton* buttonQuote;
    QPushButton* buttonSwap;
    QCheckBox* payNode;
    QLabel* inputNotice;
    QLabel* quoteText;
    QLabel* stateLabel;
    QLabel* countdown;
    QPlainTextEdit* invoice;
    QPushButton* buttonCopy;
    QLabel* qr;
    QLabel* details;
    QTableWidget* historyTable;
    QPushButton* buttonHistory;
    QPushButton* buttonFollow;
    QLabel* historyDetail;
    QLineEdit* nodePath;
    QLineEdit* daemonPath;
    QLineEdit* relays;
    QLineEdit* stateDir;
    QLineEdit* lightningFile;
    QCheckBox* autoStart;
    QPushButton* buttonStart;
    QPushButton* buttonStop;
    QLabel* daemonStatus;
    QLabel* daemonNotice;
    QPlainTextEdit* daemonOutput;
};

#endif // RAVEN_QT_SWAPSPAGE_H
