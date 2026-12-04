// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_SWAPSPAGE_H
#define RAVEN_QT_SWAPSPAGE_H

#include "corepsbtbackend.h"
#include "swapsbackend.h"

#include <QDialog>
#include <QList>
#include <QString>

#include <functional>

class PlatformStyle;

QT_BEGIN_NAMESPACE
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

    /** The daemon's name for a network of chainparams (main, test, regtest) */
    static QString networkName(const QString& id);

private:
    CoreCaller call;
};

/**
 * Buy coins or an asset with a Lightning payment, through the swap daemon rvnlight-buyerd that runs next to the wallet: the
 * offers of the swap services, a quote, the invoice to pay and the progress of the swap until the purchase is in this wallet.
 * The daemon does the protocol; this page gives it a new address of the wallet and shows what it says.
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

    bool isConnected() const { return fConnected; }
    bool isBusy() const { return pending > 0; }
    const SwapRecord& swap() const { return current; }
    QTabWidget* tabs() const { return tabWidget; }

    /** What a state means, for the user */
    static QString stateText(const SwapRecord& swap);
    /** 10, 0.5, 10.0035: without zeros at the end */
    static QString formatAmount(double amount);
    /** A positive amount with at most eight decimals */
    static bool parseAmount(const QString& text, double& amount);
    static QString defaultUrl();

public Q_SLOTS:
    void connectClicked();
    void refreshOffers();
    void quoteClicked();
    void swapClicked();
    void copyInvoice();
    void refreshHistory();
    void followClicked();
    void inputChanged();
    void assetChanged();
    void historySelected();
    void poll();
    void tick();

private Q_SLOTS:
    void onInfo(const SwapInfo& info);
    void onOffers(const QList<SwapOffer>& offers);
    void onQuote(const SwapQuote& quote);
    void onCreated(const SwapRecord& swap);
    void onSwap(const SwapRecord& swap);
    void onSwaps(const QList<SwapRecord>& swaps);
    void onFailed(int call, int status, const QString& error);

private:
    void updateButtons();
    void checkQuote();
    void showOffers();
    void showSwap();
    void showIndexNotice();
    void follow(const SwapRecord& swap);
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
    int pending = 0;
    SwapInfo info;
    QList<SwapOffer> offers;
    QList<SwapRecord> history;
    SwapQuote quote;            //!< offerId is empty while there is none for what is chosen
    SwapRecord current;         //!< the swap that is shown; id is empty while there is none
    std::function<qint64()> clock;
    QTimer* pollTimer;
    QTimer* tickTimer;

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
    QTableWidget* offerTable;
    QPushButton* buttonOffers;
    QPushButton* buttonQuote;
    QPushButton* buttonSwap;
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
};

#endif // RAVEN_QT_SWAPSPAGE_H
