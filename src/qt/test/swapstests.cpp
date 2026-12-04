// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "swapstests.h"

#include "assettesthelpers.h"

#include "qt/httpswapsbackend.h"
#include "qt/swapspage.h"

#include "data/buyerd/events.sse.h"
#include "data/buyerd/info.json.h"
#include "data/buyerd/offers.json.h"
#include "data/buyerd/quote-unknown-offer.json.h"
#include "data/buyerd/quote.json.h"
#include "data/buyerd/swap-created.json.h"
#include "data/buyerd/swap-not-found.json.h"
#include "data/buyerd/swap-price-moved.json.h"
#include "data/buyerd/swap.json.h"
#include "data/buyerd/swaps.json.h"
#include "data/buyerd/unauthorized.json.h"

#include <univalue.h>

#include <functional>

#include <QClipboard>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

using namespace AssetTest;

namespace {

const QString COIN_OFFER(64, 'a');
const QString GOLD_OFFER(64, 'c');
const QString SWAP_ID(32, '1');
const QString FIXTURE_ADDRESS = "mxRvnLightFixtureReceiveAddr0000";

#define FIXTURE(name) QByteArray(reinterpret_cast<const char*>(name), sizeof(name))

bool waitUntil(const std::function<bool()>& done, int ms = 5000)
{
    for (int i = 0; i < ms / 5 && !done(); i++)
        QTest::qWait(5);
    return done();
}

// ---------------------------------------------------------------- fakes

SwapRecord Record(const QString& state)
{
    SwapRecord swap;
    swap.id = SWAP_ID;
    swap.chain = "ravencoin";
    swap.network = "regtest";
    swap.state = state;
    swap.amount = 10;
    swap.totalSats = 2526;
    swap.receiveAddress = "mNewAddress1";
    swap.created = 1796380000000LL;
    swap.invoiceExpiresAt = 1796380300000LL;
    if (state != "taking")
        swap.bolt11 = "lnbcrt25260n1fake";
    if (state == "funded" || state == "swept" || state == "completed")
        swap.fundingTxid = QString(64, '4');
    if (state == "swept" || state == "completed")
        swap.sweepTxid = QString(64, '5');
    if (state == "failed")
        swap.error = "swapservice: offer expired";
    return swap;
}

/** Answers like the daemon of the recorded answers, a moment later; any call can be made to fail */
class FakeSwaps : public SwapsBackend
{
public:
    QStringList calls;
    SwapInfo info;
    QList<SwapOffer> offers;
    qint64 totalSats = 2526;
    SwapRecord created = Record("invoice");
    QList<SwapRecord> sequence;     //!< what the next looks at the swap give; the last one stays
    QList<SwapRecord> swaps;
    QMap<int, QPair<int, QString> > fail;
    QString endpointError;
    SwapRequest request;
    QString url, cookie;
    int answered = 0;

    FakeSwaps()
    {
        info.api = 1;
        info.version = "0.1.0";
        SwapChain chain;
        chain.chain = "ravencoin";
        chain.network = "regtest";
        chain.name = "Ravencoin";
        chain.ticker = "RVN";
        chain.backend = "rpc";
        chain.nodeHeight = 500;
        chain.offers = 2;
        info.chains << chain;
        SwapOffer coin;
        coin.id = COIN_OFFER;
        coin.swapservice = QString(64, 'b');
        coin.min = 10;
        coin.max = 200;
        coin.ratePerBtc = coin.coinRatePerBtc = 400000;
        coin.fee = 1;
        coin.feeType = "percentage";
        SwapOffer gold = coin;
        gold.id = GOLD_OFFER;
        gold.asset = "GOLD";
        gold.min = 1;
        gold.max = 50;
        gold.ratePerBtc = 20000;
        gold.bundle = 0.5;
        offers << coin << gold;
    }

    int count(const QString& start) const
    {
        int n = 0;
        for (const QString& call : calls)
            n += call.startsWith(start);
        return n;
    }

    bool setEndpoint(const QString& _url, const QString& _cookie, QString& error) override
    {
        calls << "endpoint " + _url;
        url = _url;
        cookie = _cookie;
        error = endpointError;
        return endpointError.isEmpty();
    }
    void requestInfo() override
    {
        calls << "info";
        answer(Info, [this]() { Q_EMIT infoReady(info); });
    }
    void requestOffers(const QString& chain, const QString& network) override
    {
        calls << "offers " + chain + " " + network;
        answer(Offers, [this]() { Q_EMIT offersReady(offers); });
    }
    void requestQuote(const QString& chain, const QString& network, const QString& offerId, double amount) override
    {
        calls << QString("quote %1 %2 %3 %4").arg(chain, network, offerId.left(4)).arg(amount);
        SwapQuote quote;
        quote.offerId = offerId;
        quote.amount = amount;
        quote.totalSats = totalSats;
        answer(Quote, [this, quote]() { Q_EMIT quoteReady(quote); });
    }
    void createSwap(const SwapRequest& _request) override
    {
        calls << "create";
        request = _request;
        answer(Create, [this]() { Q_EMIT swapCreated(created); });
    }
    void requestSwap(const QString& id) override
    {
        calls << "swap " + id.left(4);
        answer(Swap, [this]() {
            const SwapRecord swap = sequence.isEmpty() ? created : sequence.first();
            if (sequence.size() > 1)
                sequence.removeFirst();
            Q_EMIT swapReady(swap);
        });
    }
    void requestSwaps() override
    {
        calls << "swaps";
        answer(Swaps, [this]() { Q_EMIT swapsReady(swaps); });
    }

private:
    void answer(Call call, const std::function<void()>& good)
    {
        if (fail.contains(call)) {
            const QPair<int, QString> how = fail[call];
            QTimer::singleShot(0, this, [this, call, how]() { answered++; Q_EMIT failed(call, how.first, how.second); });
        } else {
            QTimer::singleShot(0, this, [this, good]() { answered++; good(); });
        }
    }
};

class FakeWallet : public SwapsWallet
{
public:
    QString chainName = "ravencoin";
    QString networkName = "regtest";
    bool fAddressIndex = true;
    bool fAssetIndex = true;
    QStringList labels;
    QString address;        //!< given when set; numbered ones otherwise
    QString addressError;

    QString chain() const override { return chainName; }
    QString network() const override { return networkName; }
    bool hasAddressIndex() const override { return fAddressIndex; }
    bool hasAssetIndex() const override { return fAssetIndex; }
    bool newAddress(const QString& label, QString& result, QString& error) override
    {
        if (!addressError.isEmpty()) {
            error = addressError;
            return false;
        }
        labels << label;
        result = address.isEmpty() ? QString("mNewAddress%1").arg(labels.size()) : address;
        return true;
    }
};

/** The page with its fakes, shown; the clock stands at a time before the invoice of the fake runs out */
struct PageTest
{
    FakeSwaps backend;
    FakeWallet wallet;
    qint64 time = 1796380000000LL;
    SwapsPage page;
    Widgets w;

    PageTest() : page(style()), w(&page)
    {
        page.setWallet(&wallet);
        page.setBackend(&backend);
        // The tests look when they want to
        page.setPollInterval(3600000);
        page.setClock([this]() { return time; });
        page.setEndpoint("http://127.0.0.1:7857", "/nowhere/.cookie");
        page.show();
    }
    bool settle() { return waitUntil([this]() { return !page.isBusy(); }); }
    bool connectNow()
    {
        w.button("buttonSwapsConnect")->click();
        return settle();
    }
    QTableWidget* table(const char* name) const { return w.find<QTableWidget>(name); }
    QString text(const char* name) const { return w.label(name)->text(); }
    bool quoteFor(const QString& amount)
    {
        w.line("swapsAmount")->setText(amount);
        w.button("buttonSwapsQuote")->click();
        return settle();
    }
    /** Start the swap, answering the question */
    bool start(QMessageBox::StandardButton answer = QMessageBox::Yes, QString* question = nullptr)
    {
        answerBox(answer, question);
        w.button("buttonSwap")->click();
        return settle();
    }
    /** One look at the swap, as the timer does */
    bool look(const QString& state)
    {
        const int before = backend.answered;
        page.poll();
        return waitUntil([this, before]() { return backend.answered > before; }) && page.swap().state == state && settle();
    }
};

// ---------------------------------------------------------------- a daemon that replays the recorded answers

struct Recorded
{
    QString method;
    QString path;
    QJsonValue body;
    int status = 0;
    QByteArray response;
};

struct Received
{
    QString method;
    QString path;
    QMap<QString, QString> headers;     //!< names in lower case
    QByteArray body;
};

class FakeDaemon : public QTcpServer
{
public:
    QString token = "fixture-token";
    QList<Recorded> fixtures;
    QList<QJsonObject> states;      //!< the swap of the recorded events, state after state
    int next = -1;                  //!< from >= 0 on, each look at that swap gives the next state
    QList<Received> requests;
    QByteArray redirect;            //!< when set, every request is answered with a redirect to it
    bool fSilent = false;           //!< never answers

    FakeDaemon()
    {
        for (const QByteArray& data : {FIXTURE(buyerd_info_json), FIXTURE(buyerd_offers_json), FIXTURE(buyerd_quote_json), FIXTURE(buyerd_quote_unknown_offer_json),
                                       FIXTURE(buyerd_swap_created_json), FIXTURE(buyerd_swap_price_moved_json), FIXTURE(buyerd_swap_json), FIXTURE(buyerd_swap_not_found_json),
                                       FIXTURE(buyerd_swaps_json)}) {
            const QJsonObject object = QJsonDocument::fromJson(data).object();
            Recorded recorded;
            recorded.method = object["request"].toObject()["method"].toString();
            recorded.path = object["request"].toObject()["path"].toString();
            recorded.body = object["request"].toObject()["body"];
            recorded.status = object["status"].toInt();
            recorded.response = QJsonDocument(object["response"].toObject()).toJson(QJsonDocument::Compact);
            if (recorded.method.isEmpty() || recorded.status == 0)
                qFatal("bad fixture");
            fixtures << recorded;
        }
        for (const QByteArray& line : FIXTURE(buyerd_events_sse).split('\n')) {
            if (!line.startsWith("data: "))
                continue;
            const QJsonObject swap = QJsonDocument::fromJson(line.mid(6)).object();
            if (swap["id"].toString() == SWAP_ID)
                states << swap;
        }
        if (!listen(QHostAddress::LocalHost, 0))
            qFatal("no port");
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { read(socket); });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    QString url() const { return QString("http://127.0.0.1:%1").arg(serverPort()); }
    QStringList paths() const
    {
        QStringList list;
        for (const Received& request : requests)
            list << request.method + " " + request.path;
        return list;
    }

private:
    QMap<QTcpSocket*, QByteArray> buffers;

    void read(QTcpSocket* socket)
    {
        QByteArray& buffer = buffers[socket];
        buffer += socket->readAll();
        const int end = buffer.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        const QList<QByteArray> lines = buffer.left(end).split('\n');
        const QList<QByteArray> first = lines[0].trimmed().split(' ');
        Received request;
        request.method = first.value(0);
        request.path = first.value(1);
        for (int i = 1; i < lines.size(); i++) {
            const int colon = lines[i].indexOf(':');
            if (colon > 0)
                request.headers[QString::fromLatin1(lines[i].left(colon)).toLower()] = QString::fromLatin1(lines[i].mid(colon + 1).trimmed());
        }
        const int length = request.headers.value("content-length").toInt();
        if (buffer.size() < end + 4 + length)
            return;
        request.body = buffer.mid(end + 4, length);
        buffers.remove(socket);
        requests << request;
        if (fSilent)
            return;
        int status = 404;
        QByteArray response = "{\"error\":\"no recorded answer\"}";
        answer(request, status, response);
        QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + " Answer\r\nContent-Type: application/json\r\nConnection: close\r\n";
        if (!redirect.isEmpty())
            head += "Location: " + redirect + "\r\n";
        socket->write(head + "Content-Length: " + QByteArray::number(response.size()) + "\r\n\r\n" + response);
        socket->disconnectFromHost();
    }

    void answer(const Received& request, int& status, QByteArray& response)
    {
        if (!redirect.isEmpty()) {
            status = 302;
            response = "{}";
            return;
        }
        // What the daemon refuses: a web page (Origin), a name that is not this computer (Host), no token
        const QString host = request.headers.value("host").section(':', 0, 0);
        if (request.headers.contains("origin") || (host != "127.0.0.1" && host != "localhost")) {
            status = 403;
            response = "{\"error\":\"bad Host\"}";
            return;
        }
        if (request.headers.value("authorization") != "Bearer " + token) {
            const QJsonObject object = QJsonDocument::fromJson(FIXTURE(buyerd_unauthorized_json)).object();
            status = object["status"].toInt();
            response = QJsonDocument(object["response"].toObject()).toJson(QJsonDocument::Compact);
            return;
        }
        if (next >= 0 && request.method == "GET" && request.path == "/v1/swaps/" + SWAP_ID) {
            status = 200;
            response = QJsonDocument(states[std::min(next, states.size() - 1)]).toJson(QJsonDocument::Compact);
            next++;
            return;
        }
        const QJsonDocument sent = QJsonDocument::fromJson(request.body);
        for (const Recorded& recorded : fixtures) {
            if (recorded.method != request.method || recorded.path != request.path)
                continue;
            if (request.method == "POST") {
                // The label is optional in the contract: a request without one matches the recording but for its label
                QJsonObject wanted = recorded.body.toObject();
                if (!sent.object().contains("label"))
                    wanted.remove("label");
                if (sent.object() != wanted)
                    continue;
            }
            status = recorded.status;
            response = recorded.response;
            return;
        }
        if (request.method == "POST") {
            status = 400;
            response = "{\"error\":\"the body is not one of the recorded requests\"}";
        }
    }
};

/** What a backend said */
struct Heard
{
    QList<SwapInfo> infos;
    QList<QList<SwapOffer> > offers;
    QList<SwapQuote> quotes;
    QList<SwapRecord> created;
    QList<SwapRecord> swaps;
    QList<QList<SwapRecord> > lists;
    QList<int> failedCalls;
    QList<int> statuses;
    QStringList errors;
    int total = 0;

    explicit Heard(SwapsBackend* backend)
    {
        QObject::connect(backend, &SwapsBackend::infoReady, [this](const SwapInfo& info) { infos << info; total++; });
        QObject::connect(backend, &SwapsBackend::offersReady, [this](const QList<SwapOffer>& list) { offers << list; total++; });
        QObject::connect(backend, &SwapsBackend::quoteReady, [this](const SwapQuote& quote) { quotes << quote; total++; });
        QObject::connect(backend, &SwapsBackend::swapCreated, [this](const SwapRecord& swap) { created << swap; total++; });
        QObject::connect(backend, &SwapsBackend::swapReady, [this](const SwapRecord& swap) { swaps << swap; total++; });
        QObject::connect(backend, &SwapsBackend::swapsReady, [this](const QList<SwapRecord>& list) { lists << list; total++; });
        QObject::connect(backend, &SwapsBackend::failed, [this](int call, int status, const QString& error) { failedCalls << call; statuses << status; errors << error; total++; });
    }
    /** Wait for the next answer */
    bool next()
    {
        const int before = total;
        return waitUntil([this, before]() { return total > before; });
    }
};

/** The HTTP backend at a fake daemon, with the token of the daemon in a cookie file */
struct HttpTest
{
    FakeDaemon daemon;
    QTemporaryDir dir;
    QString cookie;
    HttpSwapsBackend backend;
    Heard heard;

    HttpTest() : cookie(dir.path() + "/.cookie"), heard(&backend)
    {
        writeToken(daemon.token);
        QString error;
        if (!backend.setEndpoint(daemon.url(), cookie, error))
            qFatal("endpoint: %s", qPrintable(error));
    }
    void writeToken(const QString& token)
    {
        QFile file(cookie);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            qFatal("no cookie file");
        file.write(token.toLatin1() + "\n");
    }
    SwapRequest request(qint64 max, const QString& label = QString()) const
    {
        SwapRequest result;
        result.chain = "ravencoin";
        result.network = "regtest";
        result.offerId = COIN_OFFER;
        result.amount = 10;
        result.receiveAddress = FIXTURE_ADDRESS;
        result.maxTotalSats = max;
        result.label = label;
        return result;
    }
};

}

// ---------------------------------------------------------------- parts

void SwapsTests::endpointTest()
{
    QString error;
    QCOMPARE(HttpSwapsBackend::checkedEndpoint("http://127.0.0.1:7857", error).toString(), QString("http://127.0.0.1:7857"));
    QCOMPARE(HttpSwapsBackend::checkedEndpoint(" http://127.0.0.1:9000/ ", error).toString(), QString("http://127.0.0.1:9000"));
    // The port of the daemon when none is given; localhost without looking the name up
    QCOMPARE(HttpSwapsBackend::checkedEndpoint("http://localhost", error).toString(), QString("http://127.0.0.1:7857"));
    QCOMPARE(HttpSwapsBackend::checkedEndpoint("http://[::1]:7857", error).toString(), QString("http://[::1]:7857"));
    // Nothing that is not this computer, nothing that is more than a host and a port
    for (const QString& bad : {"https://127.0.0.1:7857", "http://192.168.1.5:7857", "http://swaps.example.org:7857", "http://10.0.0.1", "http://127.0.0.1.example.org",
                               "http://user:secret@127.0.0.1:7857", "http://127.0.0.1:7857/v1", "http://127.0.0.1:7857/?to=elsewhere", "ftp://127.0.0.1", "127.0.0.1:7857", "", "http://"}) {
        error.clear();
        QVERIFY2(HttpSwapsBackend::checkedEndpoint(bad, error).isEmpty(), qPrintable(bad));
        QVERIFY2(!error.isEmpty(), qPrintable(bad));
    }

    HttpSwapsBackend backend;
    Heard heard(&backend);
    // Without an address nothing is sent
    backend.requestInfo();
    QVERIFY(heard.next());
    QCOMPARE(heard.statuses.last(), 0);
    QVERIFY(!backend.setEndpoint("http://192.168.1.5:7857", "", error));
    QVERIFY(error.contains("this computer"));
    QVERIFY(backend.endpoint().isEmpty());
    backend.requestSwaps();
    QVERIFY(heard.next());
    QCOMPARE(heard.statuses.last(), 0);
    QCOMPARE(heard.failedCalls.last(), (int)SwapsBackend::Swaps);
}

void SwapsTests::amountTest()
{
    QCOMPARE(SwapsPage::formatAmount(10), QString("10"));
    QCOMPARE(SwapsPage::formatAmount(0.5), QString("0.5"));
    QCOMPARE(SwapsPage::formatAmount(10.0035), QString("10.0035"));
    QCOMPARE(SwapsPage::formatAmount(400000), QString("400000"));
    QCOMPARE(SwapsPage::formatAmount(0.00000001), QString("0.00000001"));
    double amount = 0;
    QVERIFY(SwapsPage::parseAmount(" 10 ", amount));
    QCOMPARE(amount, 10.0);
    QVERIFY(SwapsPage::parseAmount("0.00000001", amount));
    QVERIFY(SwapsPage::parseAmount("12.5", amount));
    QCOMPARE(amount, 12.5);
    for (const QString& bad : {"", "0", "0.0", "-1", "1e3", "ten", "1.123456789", "1,5", ".5", "1."})
        QVERIFY2(!SwapsPage::parseAmount(bad, amount), qPrintable(bad));
}

void SwapsTests::stateTextTest()
{
    // Every state of the contract has its own words
    QStringList texts;
    for (const QString& state : {"taking", "invoice", "funded", "swept", "completed", "expired", "failed"}) {
        const QString text = SwapsPage::stateText(Record(state));
        QVERIFY2(!text.isEmpty() && !texts.contains(text) && !text.startsWith("State:"), qPrintable(state));
        texts << text;
    }
    QVERIFY(SwapsPage::stateText(Record("expired")).contains("returned"));
    QVERIFY(SwapsPage::stateText(Record("failed")).contains("swapservice: offer expired"));
    // One that a later daemon adds is shown as it is
    QCOMPARE(SwapsPage::stateText(Record("refunding")), QString("State: refunding"));
    QVERIFY(Record("completed").isTerminal() && Record("expired").isTerminal() && Record("failed").isTerminal());
    QVERIFY(!Record("taking").isTerminal() && !Record("invoice").isTerminal() && !Record("funded").isTerminal() && !Record("swept").isTerminal());
}

void SwapsTests::coreWalletTest()
{
    QStringList calls;
    bool fFail = false;
    CoreSwapsWallet wallet([&calls, &fFail](const std::string& method, const UniValue& params, UniValue& result, QString& error) {
        calls << QString::fromStdString(method + " " + params.write());
        if (fFail) {
            error = "Keypool ran out";
            return false;
        }
        result = UniValue("mFromTheWallet");
        return true;
    });
    QString address, error;
    QVERIFY(wallet.newAddress(SwapsPage::ADDRESS_LABEL, address, error));
    QCOMPARE(address, QString("mFromTheWallet"));
    QCOMPARE(calls, QStringList() << "getnewaddress [\"Lightning swap\"]");
    fFail = true;
    QVERIFY(!wallet.newAddress(SwapsPage::ADDRESS_LABEL, address, error));
    QCOMPARE(error, QString("Keypool ran out"));
    // The names the daemon has for the networks
    QCOMPARE(CoreSwapsWallet::networkName("main"), QString("mainnet"));
    QCOMPARE(CoreSwapsWallet::networkName("test"), QString("testnet"));
    QCOMPARE(CoreSwapsWallet::networkName("regtest"), QString("regtest"));
    QVERIFY(wallet.chain() == "ravencoin" || wallet.chain() == "evrmore");
}

// ---------------------------------------------------------------- the page

void SwapsTests::pageConnectTest()
{
    PageTest test;
    // Nothing can be done before the daemon answered
    QVERIFY(!test.page.isConnected());
    QVERIFY(test.w.label("swapsNotice")->isVisible());
    QVERIFY(!test.w.button("buttonSwapsOffers")->isEnabled());
    QVERIFY(!test.w.button("buttonSwapsQuote")->isEnabled());
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(test.backend.calls.isEmpty());

    QVERIFY(test.connectNow());
    QVERIFY(test.page.isConnected());
    QCOMPARE(test.backend.url, QString("http://127.0.0.1:7857"));
    QCOMPARE(test.backend.cookie, QString("/nowhere/.cookie"));
    QCOMPARE(test.backend.calls, QStringList() << "endpoint http://127.0.0.1:7857" << "info" << "offers ravencoin regtest" << "swaps");
    QVERIFY(test.text("swapsStatus").contains("0.1.0"));
    QVERIFY(!test.w.label("swapsNotice")->isVisible());
    QVERIFY(!test.w.label("swapsIndexNotice")->isVisible());
    QCOMPARE(test.w.combo("swapsChain")->count(), 1);
    QCOMPARE(test.w.combo("swapsChain")->currentText(), QString("Ravencoin (regtest)"));
    // The coin and the assets that are offered
    QCOMPARE(test.w.combo("swapsAsset")->count(), 2);
    QCOMPARE(test.w.combo("swapsAsset")->itemText(0), QString("RVN (the coin)"));
    QCOMPARE(test.w.combo("swapsAsset")->itemText(1), QString("GOLD"));
    // The offers for the coin: price, range, fee
    QCOMPARE(test.table("swapsOffers")->rowCount(), 1);
    QCOMPARE(test.table("swapsOffers")->item(0, 0)->text(), QString("400000 RVN"));
    QCOMPARE(test.table("swapsOffers")->item(0, 1)->text(), QString("10"));
    QCOMPARE(test.table("swapsOffers")->item(0, 2)->text(), QString("200"));
    QCOMPARE(test.table("swapsOffers")->item(0, 3)->text(), QString("1 %"));

    // An address that is not on this computer is refused by the backend, and said
    test.backend.endpointError = "The swap daemon has to run on this computer";
    test.w.line("swapsUrl")->setText("http://elsewhere.example.org");
    test.w.button("buttonSwapsConnect")->click();
    QVERIFY(!test.page.isConnected());
    QCOMPARE(test.text("swapsNotice"), QString("The swap daemon has to run on this computer"));
    QCOMPARE(test.backend.count("info"), 1);
    QVERIFY(!test.w.button("buttonSwapsQuote")->isEnabled());

    // A daemon without the chain of this wallet: nothing to buy, and why
    PageTest other;
    other.wallet.chainName = "evrmore";
    QVERIFY(other.connectNow());
    QCOMPARE(other.w.combo("swapsChain")->count(), 0);
    QVERIFY(other.text("swapsNotice").contains("evrmore, regtest"));
    QCOMPARE(other.backend.count("offers"), 0);
    QVERIFY(!other.w.button("buttonSwapsQuote")->isEnabled());
    // Nor another network of the same chain
    PageTest main;
    main.wallet.networkName = "mainnet";
    QVERIFY(main.connectNow());
    QCOMPARE(main.w.combo("swapsChain")->count(), 0);

    // A later version of the interface is told
    PageTest later;
    later.backend.info.api = 2;
    QVERIFY(later.connectNow());
    QVERIFY(later.text("swapsNotice").contains("version 2"));
}

void SwapsTests::pageFlowTest()
{
    PageTest test;
    QVERIFY(test.connectNow());
    // The only offer is chosen; a quote is needed before anything can be bought
    QVERIFY(!test.w.button("buttonSwapsQuote")->isEnabled());
    test.w.line("swapsAmount")->setText("10");
    QVERIFY(test.w.button("buttonSwapsQuote")->isEnabled());
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    test.w.button("buttonSwapsQuote")->click();
    QVERIFY(test.settle());
    QCOMPARE(test.backend.calls.last(), QString("quote ravencoin regtest aaaa 10"));
    QVERIFY(test.text("swapsQuote").startsWith("10 RVN for 2526 sats."));
    QVERIFY(test.text("swapsQuote").contains("fee of the swap service"));
    QVERIFY(test.w.button("buttonSwap")->isEnabled());

    // The question says what is bought and the most that is paid; cancelling does nothing
    QString question;
    QVERIFY(test.start(QMessageBox::Cancel, &question));
    QVERIFY2(question.contains("10 RVN") && question.contains("2526 sats") && question.contains("new address"), qPrintable(question));
    QCOMPARE(test.backend.count("create"), 0);
    QVERIFY(test.wallet.labels.isEmpty());

    QVERIFY(test.start());
    QCOMPARE(test.backend.count("create"), 1);
    // A new address of the wallet with the label, and always the most to pay
    QCOMPARE(test.wallet.labels, QStringList() << "Lightning swap");
    QCOMPARE(test.backend.request.receiveAddress, QString("mNewAddress1"));
    QCOMPARE(test.backend.request.maxTotalSats, (qint64)2526);
    QCOMPARE(test.backend.request.offerId, COIN_OFFER);
    QCOMPARE(test.backend.request.amount, 10.0);
    QCOMPARE(test.backend.request.chain, QString("ravencoin"));
    QCOMPARE(test.backend.request.network, QString("regtest"));

    // The invoice, as text that can be copied, and the time that is left
    QCOMPARE(test.page.swap().state, QString("invoice"));
    QCOMPARE(test.text("swapsState"), SwapsPage::stateText(Record("invoice")));
    QPlainTextEdit* invoice = test.w.find<QPlainTextEdit>("swapsInvoice");
    QVERIFY(invoice->isVisible());
    QCOMPARE(invoice->toPlainText(), QString("lnbcrt25260n1fake"));
    QVERIFY(invoice->isReadOnly());
    QApplication::clipboard()->clear();
    test.w.button("buttonSwapsCopy")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("lnbcrt25260n1fake"));
    QCOMPARE(test.text("swapsCountdown"), QString("The invoice can be paid for 5:00 more."));
    test.time += 235000;
    test.page.tick();
    QCOMPARE(test.text("swapsCountdown"), QString("The invoice can be paid for 1:05 more."));
    test.time += 70000;
    test.page.tick();
    QVERIFY(test.text("swapsCountdown").contains("is over"));
    QVERIFY(test.text("swapsDetails").contains("mNewAddress1"));
    QVERIFY(test.text("swapsDetails").contains(SWAP_ID));
    // One swap at a time; the history was read again
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QCOMPARE(test.backend.count("swaps"), 2);

    // Looking again while nothing changed changes nothing
    test.backend.sequence << Record("invoice") << Record("funded") << Record("swept") << Record("completed");
    QVERIFY(test.look("invoice"));
    QCOMPARE(test.backend.calls.last(), QString("swap 1111"));
    QCOMPARE(test.backend.count("swaps"), 2);
    // On the chain
    QVERIFY(test.look("funded"));
    QCOMPARE(test.text("swapsState"), SwapsPage::stateText(Record("funded")));
    QVERIFY(test.text("swapsDetails").contains(QString(64, '4')));
    QVERIFY(!test.w.label("swapsCountdown")->isVisible());
    QCOMPARE(test.backend.count("swaps"), 3);
    // Claimed: the transaction to the wallet is shown
    QVERIFY(test.look("swept"));
    QCOMPARE(test.text("swapsState"), SwapsPage::stateText(Record("swept")));
    QVERIFY(test.text("swapsDetails").contains(QString(64, '5')));
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    // Done: nothing is asked any more, and the next swap can be made
    QVERIFY(test.look("completed"));
    QCOMPARE(test.text("swapsState"), SwapsPage::stateText(Record("completed")));
    const int looks = test.backend.count("swap ");
    test.page.poll();
    QTest::qWait(20);
    QCOMPARE(test.backend.count("swap "), looks);
    QVERIFY(test.quoteFor("20"));
    QVERIFY(test.w.button("buttonSwap")->isEnabled());

    // The timer looks by itself
    PageTest timed;
    timed.page.setPollInterval(10);
    timed.backend.sequence << Record("funded") << Record("completed");
    QVERIFY(timed.connectNow());
    QVERIFY(timed.quoteFor("10"));
    QVERIFY(timed.start());
    QVERIFY(waitUntil([&timed]() { return timed.page.swap().state == "completed"; }));
    QVERIFY(timed.settle());
    QCOMPARE(timed.backend.count("swap "), 2);
    QTest::qWait(50);
    QCOMPARE(timed.backend.count("swap "), 2);
}

void SwapsTests::pageStatesTest()
{
    // While the swap service is asked, which takes up to a minute, the page says so and takes no second swap
    PageTest test;
    QVERIFY(test.connectNow());
    QVERIFY(test.quoteFor("10"));
    answerBox(QMessageBox::Yes);
    test.w.button("buttonSwap")->click();
    QCOMPARE(test.page.swap().state, QString("taking"));
    QCOMPARE(test.text("swapsState"), SwapsPage::stateText(Record("taking")));
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(!test.w.find<QPlainTextEdit>("swapsInvoice")->isVisible());
    QVERIFY(test.settle());
    QCOMPARE(test.page.swap().state, QString("invoice"));

    // The seller did not deliver: the payment comes back, the invoice stays for the record, a new swap can be made
    test.backend.sequence << Record("expired");
    QVERIFY(test.look("expired"));
    QVERIFY(test.text("swapsState").contains("returned by Lightning"));
    QVERIFY(!test.w.label("swapsCountdown")->isVisible());
    QVERIFY(test.quoteFor("11"));
    QVERIFY(test.w.button("buttonSwap")->isEnabled());

    // Refused: the reason of the daemon is shown
    PageTest failed;
    failed.backend.sequence << Record("failed");
    QVERIFY(failed.connectNow());
    QVERIFY(failed.quoteFor("10"));
    QVERIFY(failed.start());
    QVERIFY(failed.look("failed"));
    QVERIFY(failed.text("swapsState").contains("swapservice: offer expired"));
    QVERIFY(failed.text("swapsState").contains("nothing was claimed"));

    // The answer to another swap is not shown
    PageTest other;
    QVERIFY(other.connectNow());
    QVERIFY(other.quoteFor("10"));
    QVERIFY(other.start());
    SwapRecord foreign = Record("completed");
    foreign.id = QString(32, '9');
    other.backend.sequence << foreign;
    other.page.poll();
    QTest::qWait(30);
    QCOMPARE(other.page.swap().state, QString("invoice"));
}

void SwapsTests::pageAssetTest()
{
    PageTest test;
    QVERIFY(test.connectNow());
    QVERIFY(test.w.choose("swapsAsset", "GOLD"));
    QCOMPARE(test.table("swapsOffers")->rowCount(), 1);
    QCOMPARE(test.table("swapsOffers")->item(0, 0)->text(), QString("20000 GOLD"));
    QCOMPARE(test.table("swapsOffers")->item(0, 4)->text(), QString("0.5 RVN"));
    QVERIFY(test.quoteFor("2"));
    QCOMPARE(test.backend.calls.last(), QString("quote ravencoin regtest cccc 2"));
    // The coin that comes with the asset is told
    QVERIFY(test.text("swapsQuote").startsWith("2 GOLD for 2526 sats."));
    QVERIFY(test.text("swapsQuote").contains("0.5 RVN"));
    QString question;
    QVERIFY(test.start(QMessageBox::Yes, &question));
    QVERIFY(question.contains("2 GOLD"));
    QCOMPARE(test.backend.request.offerId, GOLD_OFFER);
    QCOMPARE(test.backend.request.amount, 2.0);
    QCOMPARE(test.wallet.labels, QStringList() << "Lightning swap");

    // Offers that came in the meantime keep what was chosen
    PageTest more;
    SwapOffer second = more.backend.offers[0];
    second.id = QString(64, 'd');
    second.ratePerBtc = 390000;
    more.backend.offers << second;
    QVERIFY(more.connectNow());
    // Two offers for the coin: none is chosen for the user
    QCOMPARE(more.table("swapsOffers")->rowCount(), 2);
    more.w.line("swapsAmount")->setText("10");
    QVERIFY(!more.w.button("buttonSwapsQuote")->isEnabled());
    more.table("swapsOffers")->selectRow(1);
    QVERIFY(more.w.button("buttonSwapsQuote")->isEnabled());
    more.w.button("buttonSwapsOffers")->click();
    QVERIFY(more.settle());
    QCOMPARE(more.table("swapsOffers")->currentRow(), 1);
    QVERIFY(more.quoteFor("10"));
    QCOMPARE(more.backend.calls.last(), QString("quote ravencoin regtest dddd 10"));
}

void SwapsTests::pageInputTest()
{
    PageTest test;
    QVERIFY(test.connectNow());
    const int calls = test.backend.calls.size();
    // What is not an amount, or outside of what the offer sells, is not asked for
    for (const QString& bad : {"ten", "0", "1.123456789", "-5"}) {
        test.w.line("swapsAmount")->setText(bad);
        test.w.button("buttonSwapsQuote")->click();
        QVERIFY2(test.text("swapsInputNotice").contains("number above zero"), qPrintable(bad));
    }
    test.w.line("swapsAmount")->setText("9.99");
    test.w.button("buttonSwapsQuote")->click();
    QCOMPARE(test.text("swapsInputNotice"), QString("This offer sells from 10 RVN up to 200 RVN."));
    test.w.line("swapsAmount")->setText("200.5");
    test.w.button("buttonSwapsQuote")->click();
    QVERIFY(test.w.label("swapsInputNotice")->isVisible());
    QCOMPARE(test.backend.calls.size(), calls);
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());

    // A quote is for one amount and one offer: changing either takes it away
    QVERIFY(test.quoteFor("200"));
    QVERIFY(!test.w.label("swapsInputNotice")->isVisible());
    QVERIFY(test.w.button("buttonSwap")->isEnabled());
    test.w.line("swapsAmount")->setText("20");
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(test.text("swapsQuote").isEmpty());
    QVERIFY(test.quoteFor("20"));
    QVERIFY(test.w.button("buttonSwap")->isEnabled());
    QVERIFY(test.w.choose("swapsAsset", "GOLD"));
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(test.text("swapsQuote").isEmpty());

    // A quote that arrives after the amount was changed is dropped
    QVERIFY(test.w.choose("swapsAsset", ""));
    test.w.line("swapsAmount")->setText("30");
    test.w.button("buttonSwapsQuote")->click();
    test.w.line("swapsAmount")->setText("31");
    QVERIFY(test.settle());
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(test.text("swapsQuote").isEmpty());

    // A quote without a price is not one
    test.backend.totalSats = 0;
    QVERIFY(test.quoteFor("40"));
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
}

void SwapsTests::pageErrorTest()
{
    // The offer was replaced: said, and the offers are read again
    PageTest gone;
    QVERIFY(gone.connectNow());
    gone.backend.fail[SwapsBackend::Quote] = qMakePair(404, QString("unknown or replaced offer"));
    QVERIFY(gone.quoteFor("10"));
    QVERIFY(gone.text("swapsInputNotice").contains("unknown or replaced offer"));
    QVERIFY(gone.w.label("swapsInputNotice")->isVisible());
    QCOMPARE(gone.backend.count("offers"), 2);
    QVERIFY(!gone.w.button("buttonSwap")->isEnabled());
    QVERIFY(gone.page.isConnected());

    // The price went above what was confirmed: nothing is started, nothing to pay, and a new quote is needed
    PageTest moved;
    QVERIFY(moved.connectNow());
    QVERIFY(moved.quoteFor("10"));
    moved.backend.fail[SwapsBackend::Create] = qMakePair(409, QString("price 2600 sats is above max_total_sats"));
    QVERIFY(moved.start());
    QCOMPARE(moved.backend.request.maxTotalSats, (qint64)2526);
    QVERIFY(moved.text("swapsInputNotice").contains("price 2600 sats is above max_total_sats"));
    QVERIFY(moved.text("swapsInputNotice").contains("nothing is to be paid"));
    QVERIFY(moved.page.swap().state.isEmpty());
    QVERIFY(!moved.w.find<QPlainTextEdit>("swapsInvoice")->isVisible());
    QVERIFY(!moved.w.button("buttonSwap")->isEnabled());
    QVERIFY(moved.w.button("buttonSwapsQuote")->isEnabled());
    QVERIFY(moved.page.isConnected());
    // With a new quote it can be tried again
    moved.backend.fail.clear();
    moved.backend.totalSats = 2600;
    QVERIFY(moved.quoteFor("10"));
    QVERIFY(moved.start());
    QCOMPARE(moved.backend.request.maxTotalSats, (qint64)2600);
    QCOMPARE(moved.page.swap().state, QString("invoice"));
    QCOMPARE(moved.wallet.labels.size(), 2);

    // The wallet has no address to give (locked, no keys left): no swap is asked for
    PageTest locked;
    QVERIFY(locked.connectNow());
    QVERIFY(locked.quoteFor("10"));
    locked.wallet.addressError = "Keypool ran out, please call keypoolrefill first";
    QVERIFY(locked.start());
    QCOMPARE(locked.backend.count("create"), 0);
    QVERIFY(locked.text("swapsInputNotice").contains("Keypool ran out"));

    // The token is refused: said with where the token comes from
    PageTest token;
    token.backend.fail[SwapsBackend::Info] = qMakePair(401, QString("missing or wrong bearer token (see .cookie)"));
    QVERIFY(token.connectNow());
    QVERIFY(!token.page.isConnected());
    QVERIFY(token.text("swapsNotice").contains("missing or wrong bearer token"));
    QVERIFY(token.text("swapsNotice").contains(".cookie"));
    QVERIFY(!token.w.button("buttonSwapsQuote")->isEnabled());

    // The daemon forgot the swap: the page stops asking
    PageTest lost;
    lost.page.setPollInterval(10);
    QVERIFY(lost.connectNow());
    QVERIFY(lost.quoteFor("10"));
    lost.backend.fail[SwapsBackend::Swap] = qMakePair(404, QString("no such swap"));
    QVERIFY(lost.start());
    QVERIFY(waitUntil([&lost]() { return lost.w.label("swapsInputNotice")->text().contains("no such swap"); }));
    const int looks = lost.backend.count("swap ");
    QTest::qWait(60);
    QCOMPARE(lost.backend.count("swap "), looks);
}

void SwapsTests::pageUnreachableTest()
{
    // No daemon: a clear notice, and nothing can be started
    PageTest test;
    test.backend.fail[SwapsBackend::Info] = qMakePair(0, QString("Connection refused"));
    QVERIFY(test.connectNow());
    QVERIFY(!test.page.isConnected());
    QVERIFY(test.w.label("swapsNotice")->isVisible());
    QVERIFY(test.text("swapsNotice").contains("does not answer at http://127.0.0.1:7857"));
    QVERIFY(test.text("swapsNotice").contains("Connection refused"));
    QVERIFY(test.text("swapsNotice").contains("Start it"));
    QVERIFY(test.text("swapsStatus").isEmpty());
    QVERIFY(!test.w.button("buttonSwapsOffers")->isEnabled());
    QVERIFY(!test.w.button("buttonSwapsQuote")->isEnabled());
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(!test.w.button("buttonSwapsHistory")->isEnabled());
    QCOMPARE(test.backend.count("offers"), 0);
    // It is started: connecting again works
    test.backend.fail.clear();
    QVERIFY(test.connectNow());
    QVERIFY(test.page.isConnected());
    QVERIFY(!test.w.label("swapsNotice")->isVisible());

    // The daemon goes away while a swap is under way: said, the page goes on asking, and takes up where it was
    QVERIFY(test.quoteFor("10"));
    QVERIFY(test.start());
    test.backend.fail[SwapsBackend::Swap] = qMakePair(0, QString("Connection refused"));
    test.page.poll();
    QVERIFY(waitUntil([&test]() { return !test.page.isConnected(); }));
    QVERIFY(test.text("swapsNotice").contains("is not lost"));
    QCOMPARE(test.page.swap().state, QString("invoice"));
    QVERIFY(test.w.find<QPlainTextEdit>("swapsInvoice")->isVisible());
    test.backend.fail.clear();
    test.backend.sequence << Record("funded");
    QVERIFY(test.look("funded"));
    QVERIFY(test.page.isConnected());
    QVERIFY(!test.w.label("swapsNotice")->isVisible());

    // Making the swap got no answer: it may exist all the same, so the history is the place to look
    PageTest silent;
    QVERIFY(silent.connectNow());
    QVERIFY(silent.quoteFor("10"));
    silent.backend.fail[SwapsBackend::Create] = qMakePair(0, QString("The swap daemon did not answer in time"));
    QVERIFY(silent.start());
    QVERIFY(silent.text("swapsInputNotice").contains("history"));
    QVERIFY(silent.page.swap().state.isEmpty());
}

void SwapsTests::pageIndexNoticeTest()
{
    // The daemon reads the chain from a node with the address index: a wallet without it says so
    PageTest none;
    none.wallet.fAddressIndex = none.wallet.fAssetIndex = false;
    QVERIFY(none.connectNow());
    QVERIFY(none.w.label("swapsIndexNotice")->isVisible());
    QVERIFY(none.text("swapsIndexNotice").contains("-addressindex -assetindex"));
    // It is a notice: the daemon may use another node
    QVERIFY(none.w.button("buttonSwapsOffers")->isEnabled());

    PageTest address;
    address.wallet.fAddressIndex = false;
    QVERIFY(address.connectNow());
    QVERIFY(address.text("swapsIndexNotice").contains("without -addressindex."));

    PageTest assets;
    assets.wallet.fAssetIndex = false;
    QVERIFY(assets.connectNow());
    QVERIFY(assets.text("swapsIndexNotice").contains("assets can't be bought"));
    QVERIFY(!assets.text("swapsIndexNotice").contains("-addressindex"));

    PageTest both;
    QVERIFY(both.connectNow());
    QVERIFY(!both.w.label("swapsIndexNotice")->isVisible());

    // A daemon that reads the chain from an Electrum server needs neither
    PageTest electrum;
    electrum.wallet.fAddressIndex = electrum.wallet.fAssetIndex = false;
    electrum.backend.info.chains[0].backend = "electrum";
    QVERIFY(electrum.connectNow());
    QVERIFY(!electrum.w.label("swapsIndexNotice")->isVisible());
}

void SwapsTests::pageHistoryTest()
{
    PageTest test;
    SwapRecord done = Record("completed");
    done.id = QString(32, '2');
    done.created = 1796370000000LL;
    SwapRecord failed = Record("failed");
    failed.id = QString(32, '3');
    failed.asset = "GOLD";
    failed.amount = 2;
    failed.created = 1796390000000LL;
    test.backend.swaps << done << Record("invoice") << failed;
    QVERIFY(test.connectNow());
    test.page.tabs()->setCurrentIndex(1);
    QTableWidget* table = test.table("swapsHistory");
    // The newest first: what was bought, for how much, and how it ended
    QCOMPARE(table->rowCount(), 3);
    QCOMPARE(table->item(0, 4)->text(), QString(32, '3'));
    QCOMPARE(table->item(0, 1)->text(), QString("2 GOLD"));
    QCOMPARE(table->item(0, 3)->text(), QString("failed"));
    QCOMPARE(table->item(1, 4)->text(), SWAP_ID);
    QCOMPARE(table->item(1, 1)->text(), QString("10 RVN"));
    QCOMPARE(table->item(1, 2)->text(), QString("2526"));
    QCOMPARE(table->item(1, 3)->text(), QString("invoice"));
    QCOMPARE(table->item(2, 3)->text(), QString("completed"));
    QVERIFY(!test.w.button("buttonSwapsFollow")->isEnabled());
    table->selectRow(0);
    QVERIFY(test.text("swapsHistoryDetail").contains("swapservice: offer expired"));
    table->selectRow(2);
    QVERIFY(test.text("swapsHistoryDetail").contains(QString(64, '5')));
    QVERIFY(test.w.button("buttonSwapsFollow")->isEnabled());

    // Reading again keeps the selection
    test.w.button("buttonSwapsHistory")->click();
    QVERIFY(test.settle());
    QCOMPARE(table->currentRow(), 2);

    // A swap that is under way, from before the wallet was started, is taken up again: invoice, progress
    table->selectRow(1);
    test.backend.sequence << Record("funded");
    test.w.button("buttonSwapsFollow")->click();
    QCOMPARE(test.page.tabs()->currentIndex(), 0);
    QCOMPARE(test.page.swap().id, SWAP_ID);
    QCOMPARE(test.w.find<QPlainTextEdit>("swapsInvoice")->toPlainText(), QString("lnbcrt25260n1fake"));
    QVERIFY(!test.w.button("buttonSwap")->isEnabled());
    QVERIFY(test.look("funded"));
    // One that is over is only shown
    test.page.tabs()->setCurrentIndex(1);
    table->selectRow(2);
    test.w.button("buttonSwapsFollow")->click();
    QCOMPARE(test.page.swap().state, QString("completed"));
    const int looks = test.backend.count("swap ");
    test.page.poll();
    QTest::qWait(20);
    QCOMPARE(test.backend.count("swap "), looks);
}

void SwapsTests::pageLooksTest()
{
    // Names for screen readers, shortcuts that are used once, and contrast, in the light and the dark mode: before the daemon
    // answered, with offers, with an invoice, with a notice, and in the history
    inBothModes([]() {
        PageTest test;
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
        QCOMPARE(contrastProblem(&test.page), QString());
        test.wallet.fAddressIndex = false;
        test.backend.swaps << Record("completed") << Record("failed");
        QVERIFY(test.connectNow());
        QVERIFY(test.w.label("swapsIndexNotice")->isVisible());
        QVERIFY(test.quoteFor("10"));
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
        QCOMPARE(contrastProblem(&test.page), QString());
        QVERIFY(test.start());
        test.w.line("swapsAmount")->setText("ten");
        test.w.button("buttonSwapsQuote")->click();
        QVERIFY(test.w.label("swapsInputNotice")->isVisible());
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.tabs()->setCurrentIndex(1);
        test.table("swapsHistory")->selectRow(0);
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
        QCOMPARE(contrastProblem(&test.page), QString());
        // The warnings are told as such
        QCOMPARE(test.w.label("swapsIndexNotice")->accessibleName(), QString("Warning"));
        QCOMPARE(test.w.label("swapsIndexNotice")->accessibleDescription(), test.w.label("swapsIndexNotice")->text());
        QCOMPARE(test.w.find<QPlainTextEdit>("swapsInvoice")->accessibleName(), QString("Lightning invoice"));
        // Every button says what it does, and none acts on Enter by accident
        for (QPushButton* button : test.page.findChildren<QPushButton*>()) {
            QVERIFY2(!button->toolTip().isEmpty(), qPrintable(button->objectName()));
            QVERIFY2(!button->autoDefault(), qPrintable(button->objectName()));
        }
        // The shortcuts of the tabs and of what is on them, over both tabs
        QStringList keys;
        for (int i = 0; i < test.page.tabs()->count(); i++)
            keys << QKeySequence::mnemonic(test.page.tabs()->tabText(i)).toString();
        for (QAbstractButton* button : test.page.findChildren<QAbstractButton*>()) {
            const QString key = QKeySequence::mnemonic(button->text()).toString();
            if (!key.isEmpty())
                keys << key;
        }
        for (QLabel* label : test.page.findChildren<QLabel*>()) {
            const QString key = label->buddy() ? QKeySequence::mnemonic(label->text()).toString() : QString();
            if (!key.isEmpty())
                keys << key;
        }
        QCOMPARE(keys.removeDuplicates(), 0);
        QVERIFY2(keys.size() >= 12, qPrintable(keys.join(" ")));
        for (const QString& menu : {"Alt+F", "Alt+W", "Alt+H"})
            QVERIFY2(!keys.contains(menu), qPrintable(menu));
    });
}

// ---------------------------------------------------------------- the HTTP backend

void SwapsTests::httpFixturesTest()
{
    HttpTest test;
    // GET /v1/info
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.infos.size(), 1);
    const SwapInfo info = test.heard.infos[0];
    QCOMPARE(info.api, 1);
    QCOMPARE(info.version, QString("0.1.0"));
    QVERIFY(!info.fPayNode);
    QCOMPARE(info.chains.size(), 1);
    QCOMPARE(info.chains[0].chain, QString("ravencoin"));
    QCOMPARE(info.chains[0].network, QString("regtest"));
    QCOMPARE(info.chains[0].name, QString("Ravencoin"));
    QCOMPARE(info.chains[0].ticker, QString("RVN"));
    QCOMPARE(info.chains[0].backend, QString("rpc"));
    QCOMPARE(info.chains[0].nodeHeight, 500);
    QCOMPARE(info.chains[0].offers, 2);

    // GET /v1/offers
    test.backend.requestOffers("ravencoin", "regtest");
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.offers.size(), 1);
    const QList<SwapOffer> offers = test.heard.offers[0];
    QCOMPARE(offers.size(), 2);
    QCOMPARE(offers[0].id, COIN_OFFER);
    QCOMPARE(offers[0].swapservice, QString(64, 'b'));
    QVERIFY(offers[0].asset.isEmpty());
    QCOMPARE(offers[0].min, 10.0);
    QCOMPARE(offers[0].max, 200.0);
    QCOMPARE(offers[0].ratePerBtc, 400000.0);
    QCOMPARE(offers[0].coinRatePerBtc, 400000.0);
    QCOMPARE(offers[0].bundle, 0.0);
    QCOMPARE(offers[0].fee, 1.0);
    QCOMPARE(offers[0].feeType, QString("percentage"));
    QCOMPARE(offers[0].created, (qint64)1796380000);
    QCOMPARE(offers[1].id, GOLD_OFFER);
    QCOMPARE(offers[1].asset, QString("GOLD"));
    QCOMPARE(offers[1].ratePerBtc, 20000.0);
    QCOMPARE(offers[1].bundle, 0.5);

    // POST /v1/quote
    test.backend.requestQuote("ravencoin", "regtest", COIN_OFFER, 10);
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.quotes.size(), 1);
    QCOMPARE(test.heard.quotes[0].offerId, COIN_OFFER);
    QVERIFY(test.heard.quotes[0].asset.isEmpty());
    QCOMPARE(test.heard.quotes[0].amount, 10.0);
    QCOMPARE(test.heard.quotes[0].takeAmount, 10.0035);
    QCOMPARE(test.heard.quotes[0].totalSats, (qint64)2526);
    QCOMPARE(test.heard.quotes[0].htlcSats, (qint64)1000350000);
    QCOMPARE(test.heard.quotes[0].assetSats, (qint64)0);

    // POST /v1/swaps: the body is that of the recording, max_total_sats included
    test.backend.createSwap(test.request(2526, "fixture"));
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.created.size(), 1);
    const SwapRecord swap = test.heard.created[0];
    QCOMPARE(swap.id, SWAP_ID);
    QCOMPARE(swap.chain, QString("ravencoin"));
    QCOMPARE(swap.network, QString("regtest"));
    QCOMPARE(swap.state, QString("invoice"));
    QCOMPARE(swap.label, QString("fixture"));
    QCOMPARE(swap.bolt11, QString("lnbcrt25260n1fixture"));
    QCOMPARE(swap.invoiceExpiresAt, (qint64)1796380300000LL);
    QCOMPARE(swap.totalSats, (qint64)2526);
    QVERIFY(swap.asset.isEmpty());
    QCOMPARE(swap.amount, 10.0);
    QCOMPARE(swap.receiveAddress, FIXTURE_ADDRESS);
    QCOMPARE(swap.paymentHash, QString(64, 'd'));
    QCOMPARE(swap.htlcAddress, QString("2NFixtureHtlcAddress000000000000000"));
    QCOMPARE(swap.timelock, 600);
    QCOMPARE(swap.swapservice, QString(64, 'b'));
    QCOMPARE(swap.offerId, COIN_OFFER);
    QCOMPARE(swap.created, (qint64)1796380000000LL);
    QCOMPARE(swap.updated, (qint64)1796380001000LL);
    QVERIFY(!swap.isTerminal());
    const QJsonObject sent = QJsonDocument::fromJson(test.daemon.requests.last().body).object();
    QCOMPARE(sent["max_total_sats"].toDouble(), 2526.0);
    QCOMPARE(sent["receive_address"].toString(), FIXTURE_ADDRESS);
    QCOMPARE(sent.keys(), QStringList() << "amount" << "chain" << "label" << "max_total_sats" << "network" << "offer_id" << "receive_address");
    QCOMPARE(test.daemon.requests.last().headers.value("content-type"), QString("application/json"));

    // GET /v1/swaps/{id}
    test.backend.requestSwap(SWAP_ID);
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.swaps.size(), 1);
    QCOMPARE(test.heard.swaps[0].id, SWAP_ID);
    QCOMPARE(test.heard.swaps[0].state, QString("invoice"));
    QCOMPARE(test.heard.swaps[0].bolt11, QString("lnbcrt25260n1fixture"));

    // GET /v1/swaps
    test.backend.requestSwaps();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.lists.size(), 1);
    QCOMPARE(test.heard.lists[0].size(), 3);
    QCOMPARE(test.heard.lists[0][0].state, QString("invoice"));
    QCOMPARE(test.heard.lists[0][1].state, QString("failed"));
    QCOMPARE(test.heard.lists[0][1].error, QString("swapservice: offer expired"));
    QVERIFY(test.heard.lists[0][1].isTerminal());
    QCOMPARE(test.heard.lists[0][2].state, QString("expired"));

    QVERIFY(test.heard.failedCalls.isEmpty());
    QCOMPARE(test.daemon.paths(), QStringList() << "GET /v1/info" << "GET /v1/offers?chain=ravencoin&network=regtest" << "POST /v1/quote" << "POST /v1/swaps"
                                                << "GET /v1/swaps/" + SWAP_ID << "GET /v1/swaps");
    // Every request has the token, names this computer as its host, and does not look like a web page
    for (const Received& request : test.daemon.requests) {
        QCOMPARE(request.headers.value("authorization"), QString("Bearer fixture-token"));
        QCOMPARE(request.headers.value("host"), QString("127.0.0.1:%1").arg(test.daemon.serverPort()));
        QVERIFY(!request.headers.contains("origin"));
        QVERIFY(!request.headers.contains("cookie"));
    }
}

void SwapsTests::httpErrorsTest()
{
    HttpTest test;
    // 404: the offer was replaced
    test.backend.requestQuote("ravencoin", "regtest", QString(64, 'f'), 10);
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.failedCalls.last(), (int)SwapsBackend::Quote);
    QCOMPARE(test.heard.statuses.last(), 404);
    QCOMPARE(test.heard.errors.last(), QString("unknown or replaced offer"));
    // 409: the price is above max_total_sats
    test.backend.createSwap(test.request(2000));
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.failedCalls.last(), (int)SwapsBackend::Create);
    QCOMPARE(test.heard.statuses.last(), 409);
    QCOMPARE(test.heard.errors.last(), QString("price 2526 sats is above max_total_sats"));
    QCOMPARE(QJsonDocument::fromJson(test.daemon.requests.last().body).object()["max_total_sats"].toDouble(), 2000.0);
    QVERIFY(!QJsonDocument::fromJson(test.daemon.requests.last().body).object().contains("label"));
    // 404: no such swap
    test.backend.requestSwap(QString(32, '9'));
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.failedCalls.last(), (int)SwapsBackend::Swap);
    QCOMPARE(test.heard.statuses.last(), 404);
    QCOMPARE(test.heard.errors.last(), QString("no such swap"));
    QVERIFY(test.heard.created.isEmpty() && test.heard.quotes.isEmpty() && test.heard.swaps.isEmpty());

    // What is not the id of a swap never becomes a path
    const int sent = test.daemon.requests.size();
    for (const QString& bad : {"../info", "1111/../../v1/info", "", "11 11", "1111?active=1", "http://elsewhere.example.org/"}) {
        test.backend.requestSwap(bad);
        QVERIFY(test.heard.next());
        QCOMPARE(test.heard.statuses.last(), 400);
    }
    QCOMPARE(test.daemon.requests.size(), sent);
}

void SwapsTests::httpTokenTest()
{
    HttpTest test;
    // The wrong token: 401, with what the daemon says
    test.writeToken("an-old-token");
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.statuses.last(), 401);
    QCOMPARE(test.heard.errors.last(), QString("missing or wrong bearer token (see .cookie)"));
    QCOMPARE(test.daemon.requests.last().headers.value("authorization"), QString("Bearer an-old-token"));
    // The daemon was started again and wrote a new token: it is read for the next request
    test.writeToken(test.daemon.token);
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.infos.size(), 1);
    // No cookie file: the request goes without a token, and the daemon refuses it
    QVERIFY(QFile::remove(test.cookie));
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.statuses.last(), 401);
    QVERIFY(!test.daemon.requests.last().headers.contains("authorization"));
    // A file that is not a token is not sent as one
    test.writeToken("two\nlines");
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.statuses.last(), 401);
    QVERIFY(!test.daemon.requests.last().headers.contains("authorization"));
}

void SwapsTests::httpSequenceTest()
{
    // Looking at a swap again and again gives every state of the recorded events
    HttpTest test;
    QCOMPARE(test.daemon.states.size(), 5);
    test.daemon.next = 0;
    QStringList states;
    for (int i = 0; i < 6; i++) {
        test.backend.requestSwap(SWAP_ID);
        QVERIFY(test.heard.next());
        states << test.heard.swaps.last().state;
    }
    QCOMPARE(states, QStringList() << "taking" << "invoice" << "funded" << "swept" << "completed" << "completed");
    QVERIFY(test.heard.swaps[0].bolt11.isEmpty());
    QVERIFY(!test.heard.swaps[1].bolt11.isEmpty());
    QVERIFY(test.heard.swaps[1].fundingTxid.isEmpty());
    QCOMPARE(test.heard.swaps[2].fundingTxid, QString(64, '4'));
    QVERIFY(test.heard.swaps[2].sweepTxid.isEmpty());
    QCOMPARE(test.heard.swaps[3].sweepTxid, QString(64, '5'));
    QVERIFY(test.heard.swaps[4].isTerminal());
    QVERIFY(test.heard.failedCalls.isEmpty());
}

void SwapsTests::httpNowhereElseTest()
{
    // An answer that sends the wallet elsewhere is not followed: the other place never sees a request, or the token
    HttpTest test;
    FakeDaemon elsewhere;
    test.daemon.redirect = elsewhere.url().toLatin1() + "/v1/info";
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.statuses.last(), 302);
    QVERIFY(test.heard.infos.isEmpty());
    test.backend.createSwap(test.request(2526));
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.statuses.last(), 302);
    QTest::qWait(50);
    QCOMPARE(elsewhere.requests.size(), 0);
    QCOMPARE(test.daemon.requests.size(), 2);

    // An address that is refused leaves the backend without one: nothing is sent to the old one either
    QString error;
    QVERIFY(!test.backend.setEndpoint("http://swaps.example.org:7857", test.cookie, error));
    test.backend.requestInfo();
    QVERIFY(test.heard.next());
    QCOMPARE(test.heard.statuses.last(), 0);
    QCOMPARE(test.daemon.requests.size(), 2);
}

void SwapsTests::httpUnreachableTest()
{
    // Nothing listens: status 0 and the reason
    quint16 port;
    {
        FakeDaemon gone;
        port = gone.serverPort();
    }
    HttpSwapsBackend backend;
    Heard heard(&backend);
    QString error;
    QVERIFY(backend.setEndpoint(QString("http://127.0.0.1:%1").arg(port), "", error));
    backend.requestInfo();
    QVERIFY(heard.next());
    QCOMPARE(heard.failedCalls.last(), (int)SwapsBackend::Info);
    QCOMPARE(heard.statuses.last(), 0);
    QVERIFY(!heard.errors.last().isEmpty());

    // A daemon that never answers: given up after the time that is set
    HttpTest silent;
    silent.daemon.fSilent = true;
    silent.backend.setTimeouts(100, 1500);
    QElapsedTimer timer;
    timer.start();
    silent.backend.requestInfo();
    QVERIFY(silent.heard.next());
    QCOMPARE(silent.heard.statuses.last(), 0);
    QCOMPARE(silent.heard.errors.last(), QString("The swap daemon did not answer in time"));
    QVERIFY(timer.elapsed() < 1400);
    // Making a swap waits longer, for the swap service
    timer.restart();
    silent.backend.createSwap(silent.request(2526));
    QVERIFY(silent.heard.next());
    QCOMPARE(silent.heard.statuses.last(), 0);
    QVERIFY(timer.elapsed() >= 1400);
    // Garbage for an answer is an error, not a swap
    HttpTest garbage;
    garbage.daemon.fixtures[0].response = "<html>not the daemon</html>";
    garbage.backend.requestInfo();
    QVERIFY(garbage.heard.next());
    QCOMPARE(garbage.heard.statuses.last(), 200);
    QVERIFY(garbage.heard.errors.last().contains("not understood"));
    QVERIFY(garbage.heard.infos.isEmpty());
}

// ---------------------------------------------------------------- the page with the HTTP backend

void SwapsTests::pageHttpTest()
{
    HttpTest http;
    FakeWallet wallet;
    wallet.address = FIXTURE_ADDRESS;
    SwapsPage page(style());
    Widgets w(&page);
    page.setWallet(&wallet);
    page.setBackend(&http.backend);
    page.setPollInterval(3600000);
    page.setEndpoint(http.daemon.url(), http.cookie);
    page.show();
    auto settle = [&page]() { return waitUntil([&page]() { return !page.isBusy(); }); };

    w.button("buttonSwapsConnect")->click();
    QVERIFY(settle());
    QVERIFY(page.isConnected());
    QVERIFY(w.label("swapsStatus")->text().contains("0.1.0"));
    QCOMPARE(w.combo("swapsChain")->currentText(), QString("Ravencoin (regtest)"));
    QCOMPARE(w.combo("swapsAsset")->count(), 2);
    QTableWidget* offers = w.find<QTableWidget>("swapsOffers");
    QCOMPARE(offers->rowCount(), 1);
    QCOMPARE(offers->item(0, 0)->text(), QString("400000 RVN"));
    // The history of the daemon, the newest first (two were made at the same time)
    QTableWidget* history = w.find<QTableWidget>("swapsHistory");
    QCOMPARE(history->rowCount(), 3);

    // The quote of the recording
    w.line("swapsAmount")->setText("10");
    w.button("buttonSwapsQuote")->click();
    QVERIFY(settle());
    QVERIFY(w.label("swapsQuote")->text().startsWith("10 RVN for 2526 sats."));

    // The swap: the address of the wallet and the quoted price as the most to pay, as recorded
    answerBox(QMessageBox::Yes);
    w.button("buttonSwap")->click();
    QVERIFY(settle());
    QCOMPARE(wallet.labels, QStringList() << "Lightning swap");
    QCOMPARE(page.swap().id, SWAP_ID);
    QCOMPARE(page.swap().state, QString("invoice"));
    QCOMPARE(w.find<QPlainTextEdit>("swapsInvoice")->toPlainText(), QString("lnbcrt25260n1fixture"));
    QJsonObject sent;
    for (const Received& request : http.daemon.requests) {
        if (request.method == "POST" && request.path == "/v1/swaps")
            sent = QJsonDocument::fromJson(request.body).object();
    }
    QCOMPARE(sent["max_total_sats"].toDouble(), 2526.0);
    QCOMPARE(sent["receive_address"].toString(), FIXTURE_ADDRESS);
    QCOMPARE(sent["amount"].toDouble(), 10.0);

    // Through the states of the recorded events, to the end
    http.daemon.next = 2;
    for (const QString& state : {"funded", "swept", "completed"}) {
        page.poll();
        QVERIFY2(waitUntil([&page, &state]() { return page.swap().state == state; }), qPrintable(state));
        QCOMPARE(w.label("swapsState")->text(), SwapsPage::stateText(page.swap()));
        QVERIFY(settle());
    }
    QVERIFY(w.label("swapsDetails")->text().contains(QString(64, '4')));
    QVERIFY(w.label("swapsDetails")->text().contains(QString(64, '5')));
    QVERIFY(page.swap().isTerminal());

    // Only the daemon was ever asked
    QVERIFY(http.heard.failedCalls.isEmpty());
    for (const Received& request : http.daemon.requests) {
        QCOMPARE(request.headers.value("host"), QString("127.0.0.1:%1").arg(http.daemon.serverPort()));
        QCOMPARE(request.headers.value("authorization"), QString("Bearer fixture-token"));
    }

    // The daemon stops: the page says so
    http.daemon.close();
    w.button("buttonSwapsConnect")->click();
    QVERIFY(waitUntil([&w]() { return w.label("swapsNotice")->isVisible(); }));
    QVERIFY(!page.isConnected());
    QVERIFY(w.label("swapsNotice")->text().contains("does not answer at " + http.daemon.url().section(':', 0, 1)));
}
