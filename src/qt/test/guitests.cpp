// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "guitests.h"

#include "qt/assetfilterproxy.h"
#include "qt/assettablemodel.h"
#include "qt/clientmodel.h"
#include "qt/coreassetdetailsbackend.h"
#include "qt/corerewardsbackend.h"
#include "qt/darkstyle.h"
#include "qt/guiconstants.h"
#include "qt/guiutil.h"
#include "qt/myrestrictedassettablemodel.h"
#include "qt/networkstyle.h"
#include "qt/optionsdialog.h"
#include "qt/optionsmodel.h"
#include "qt/platformstyle.h"
#include "qt/pricefeed.h"
#include "qt/ravengui.h"
#include "qt/recentrequeststablemodel.h"
#include "qt/reissueassetdialog.h"
#include "qt/restrictedassetsdialog.h"
#include "qt/rpcconsole.h"
#include "qt/transactionrecord.h"
#include "qt/walletframe.h"
#include "qt/walletmodel.h"
#include "qt/walletview.h"

#include "assets/assets.h"
#include "assets/myassetsdb.h"
#include "base58.h"
#include "key.h"
#include "rpc/server.h"
#include "script/sign.h"
#include "script/standard.h"
#include "test/test_raven.h"
#include "validation.h"
#include "wallet/db.h"
#include "wallet/wallet.h"

#include <QAbstractButton>
#include <QAbstractItemModel>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalSpy>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStringListModel>
#include <QTabWidget>
#include <QTableView>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextEdit>
#include <QTimer>

#include <cmath>

namespace {

void AddWallet(CWallet& wallet, const CMutableTransaction& tx)
{
    CWalletTx wtx(&wallet, MakeTransactionRef(tx));
    wallet.mapWallet.insert(std::make_pair(wtx.GetHash(), wtx));
    wallet.mapWallet.at(wtx.GetHash()).BindWallet(&wallet);
}

/** A web server of our own. It answers everything with the same text, or not at all if that is empty. */
struct FakeServer
{
    QTcpServer server;
    QStringList requests;
    QByteArray answer;

    FakeServer()
    {
        if (!server.listen(QHostAddress::LocalHost))
            qFatal("no server");
        QObject::connect(&server, &QTcpServer::newConnection, [this]() {
            QTcpSocket* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, [this, socket]() {
                requests.append(QString::fromLatin1(socket->readAll()));
                if (answer.isEmpty())
                    return;
                socket->write(answer);
                socket->disconnectFromHost();
            });
        });
    }
    QString url() const { return QString("http://127.0.0.1:%1").arg(server.serverPort()); }
    void reply(const QByteArray& status, const QByteArray& body, const QByteArray& header = QByteArray())
    {
        answer = "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\n" + header + "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
};

/** The real source, but it trusts our server, which has no TLS */
class TestSource : public CoinGeckoSource
{
public:
    explicit TestSource(const FakeServer& _server) : CoinGeckoSource("somecoin", _server.url()), trusted(_server.url()) {}

protected:
    bool mayHaveKey(const QUrl& url) const override { return url.host() == trusted.host() && url.port() == trusted.port(); }

private:
    const QUrl trusted;
};

static const QString KEY = "CG-Secret_0123456789";
static QStringList messages;

void CollectMessages(QtMsgType, const QMessageLogContext&, const QString& message)
{
    messages.append(message);
}

/** A wallet with its models, in memory */
struct TestWallet
{
    TestingSetup setup;
    std::unique_ptr<const PlatformStyle> style;
    CMyRestrictedDB restrictedDb;
    CMyRestrictedDB* restrictedBefore;
    std::unique_ptr<CWallet> wallet;
    std::unique_ptr<OptionsModel> options;
    std::unique_ptr<WalletModel> model;

    TestWallet() : setup(CBaseChainParams::REGTEST), style(PlatformStyle::instantiate("other")), restrictedDb(1 << 20, true, true), restrictedBefore(pmyrestricteddb)
    {
        pmyrestricteddb = &restrictedDb;
        bitdb.MakeMock();
        wallet.reset(new CWallet(std::unique_ptr<CWalletDBWrapper>(new CWalletDBWrapper(&bitdb, "wallet_gui.dat"))));
        bool fFirstRun;
        wallet->LoadWallet(fFirstRun);
        options.reset(new OptionsModel);
        model.reset(new WalletModel(style.get(), wallet.get(), options.get()));
    }
    ~TestWallet()
    {
        model.reset();
        wallet.reset();
        bitdb.Flush(true);
        bitdb.Reset();
        pmyrestricteddb = restrictedBefore;
    }
};

void AnswerBox(const QString& object, QMessageBox::StandardButton answer, QString* text = nullptr, QMessageBox::StandardButton* defaultButton = nullptr)
{
    QTimer::singleShot(0, qApp, [object, answer, text, defaultButton]() {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            QMessageBox* box = qobject_cast<QMessageBox*>(widget);
            if (!box || !box->isVisible() || box->objectName() != object)
                continue;
            if (text)
                *text = box->text() + "\n" + box->informativeText();
            if (defaultButton)
                *defaultButton = box->standardButton(box->defaultButton());
            box->button(answer)->click();
            return;
        }
        qWarning("no message box");
    });
}

} // namespace

void GuiTests::initTestCase()
{
    QVERIFY(settingsDir.isValid());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
}

void GuiTests::contrastTest()
{
    QVERIFY(std::abs(GUIUtil::contrast(Qt::black, Qt::white) - 21) < 0.001);
    QVERIFY(std::abs(GUIUtil::contrast(QColor("#777777"), Qt::white) - 4.48) < 0.01);

    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    const bool fBefore = darkModeEnabled;
    for (bool fDark : {false, true}) {
        darkModeEnabled = fDark;
        auto check = [fDark](const char* what, const QColor& text, const QColor& background, double least = 4.5) {
            const double contrast = GUIUtil::contrast(text, background);
            QVERIFY2(contrast >= least, qPrintable(QString("%1, %2 mode: %3 on %4 is %5").arg(what, fDark ? "dark" : "light", text.name(), background.name()).arg(contrast, 0, 'f', 2)));
        };

        // The left bar, at both ends of its gradient
        for (const QColor& background : {style->LightBlueColor(), style->DarkBlueColor()}) {
            check("left bar", style->ToolBarNotSelectedTextColor(), background);
            check("left bar, selected", style->ToolBarSelectedTextColor(), background);
            check("left bar, below the pointer", style->ToolBarHoverTextColor(), background);
        }

        // Where labels are: the bar with the market price, the pages and their frames, and the lists
        QPalette palette;
        if (fDark)
            DarkStyle().polish(palette);
        else
            palette = QPalette(QColor("#efefef"), QColor("#efefef"));
        const QColor base = fDark ? palette.color(QPalette::Base) : QColor(Qt::white);
        const QColor alternate = fDark ? palette.color(QPalette::AlternateBase) : QColor("#f5f5f5");
        const QColor window = palette.color(QPalette::Window);
        const QList<QColor> places = {style->TopWidgetBackGroundColor(), style->MainBackGroundColor(), style->WidgetBackGroundColor(), style->SendEntriesBackGroundColor(), window, base, alternate};
        for (const QColor& background : places) {
            check("label", COLOR_LABELS, background);
            check("unit", COLOR_UNIT, background);
            check("price, down", COLOR_NEGATIVE, background);
            check("price, up", COLOR_POSITIVE, background);
            check("warning", COLOR_WARNING, background);
            check("unconfirmed", COLOR_UNCONFIRMED, background);
            check("address without a label", COLOR_BAREADDRESS, background);
            check("abandoned", COLOR_TX_STATUS_DANGER, background);
            check("asset name", style->AssetTxColor(), background);
            check("open transaction, a mark", COLOR_TX_STATUS_OPENUNTILDATE, background, 3);
        }
        QVERIFY(QString(STRING_LABEL_COLOR).contains(COLOR_LABELS.name()));
        QVERIFY(QString(STRING_LABEL_COLOR_WARNING).contains(COLOR_WARNING.name()));

        // The cards of the assets
        if (fDark) {
            check("card", COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_ADMIN_CARD_DARK);
            check("card", COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_REGULAR_CARD_LIGHT_BLUE_DARK_MODE);
            check("card", COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_REGULAR_CARD_DARK_BLUE_DARK_MODE);
            check("text", palette.color(QPalette::WindowText), window);
            check("text", palette.color(QPalette::Text), alternate);
            check("link", palette.color(QPalette::Link), window);
            check("selection", palette.color(QPalette::HighlightedText), palette.color(QPalette::Highlight));
            check("button", palette.color(QPalette::ButtonText), palette.color(QPalette::Button));
            check("tool tip", palette.color(QPalette::ToolTipText), palette.color(QPalette::ToolTipBase));
        } else {
            check("card", COLOR_ADMIN_CARD_TEXT, COLOR_LIGHT_ORANGE);
            check("card", COLOR_ADMIN_CARD_TEXT, COLOR_DARK_ORANGE);
            check("card", COLOR_WHITE, COLOR_LIGHT_BLUE);
            check("card", COLOR_WHITE, COLOR_DARK_BLUE);
        }
    }
    darkModeEnabled = fBefore;
}

void GuiTests::webSitesTest()
{
    QSettings().clear();
    {
        OptionsModel model;
        QVERIFY(!model.getFetchPrice()); // asked for only if the user wants it
        QVERIFY(model.getCheckUpdates());

        QSignalSpy price(&model, SIGNAL(fetchPriceChanged(bool)));
        QSignalSpy updates(&model, SIGNAL(checkUpdatesChanged(bool)));
        const QModelIndex priceIndex = model.index(OptionsModel::FetchPrice, 0);
        const QModelIndex updatesIndex = model.index(OptionsModel::CheckUpdates, 0);
        QVERIFY(model.setData(priceIndex, model.getFetchPrice()));
        QCOMPARE(price.count(), 0); // nothing changed
        QVERIFY(model.setData(priceIndex, !model.getFetchPrice()));
        QVERIFY(model.setData(updatesIndex, false));
        QCOMPARE(price.count(), 1);
        QCOMPARE(updates.count(), 1);
        QCOMPARE(updates.first().at(0).toBool(), false);
        QCOMPARE(model.data(updatesIndex, Qt::EditRole).toBool(), false);
    }
    // It is remembered
    OptionsModel model;
    QVERIFY(model.getFetchPrice());
    QVERIFY(!model.getCheckUpdates());
    QSettings().clear();
}

void GuiTests::priceSourceTest()
{
    const CoinGeckoSource source("somecoin");
    QCOMPARE(source.url().toString(), QString("https://api.coingecko.com/api/v3/simple/price?ids=somecoin&vs_currencies=usd,btc"));
    QCOMPARE(source.host(), QString("api.coingecko.com"));
    QVERIFY(source.attributionText().contains("CoinGecko"));
    QVERIFY(QUrl(source.attributionUrl()).host().endsWith("coingecko.com"));
    QVERIFY(!CoinGeckoSource::defaultCoin().isEmpty());

    QMap<QString, double> prices;
    QVERIFY(source.parse("{\"somecoin\":{\"usd\":0.0123,\"btc\":1.5e-07}}", prices));
    QCOMPARE(prices.size(), 2);
    QCOMPARE(prices["usd"], 0.0123);
    QCOMPARE(prices["btc"], 1.5e-07);
    QVERIFY(source.parse("{\"somecoin\":{\"usd\":1}}", prices));
    QCOMPARE(prices.size(), 1);
    for (const QByteArray& bad : {QByteArray(), QByteArray("null"), QByteArray("[]"), QByteArray("{}"), QByteArray("<html>"), QByteArray("{\"other\":{\"usd\":1}}"),
                                  QByteArray("{\"somecoin\":{\"usd\":\"1\"}}"), QByteArray("{\"somecoin\":{\"usd\":-1,\"btc\":0}}"), QByteArray("{\"somecoin\":5}")}) {
        QVERIFY(!source.parse(bad, prices));
        QVERIFY(prices.isEmpty());
    }
}

void GuiTests::priceFeedTest()
{
    // A server of our own, so that no test asks the real one
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QStringList requests;
    QByteArray answer;
    connect(&server, &QTcpServer::newConnection, [&]() {
        QTcpSocket* socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, [&requests, &answer, socket]() {
            requests.append(QString::fromLatin1(socket->readAll()));
            if (answer.isEmpty())
                return; // a server that hangs
            socket->write(answer);
            socket->disconnectFromHost();
        });
    });
    auto reply = [](const QByteArray& status, const QByteArray& body, const QByteArray& header = QByteArray()) {
        return "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\n" + header + "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    };
    const QByteArray good = "{\"somecoin\":{\"usd\":0.5,\"btc\":0.00000001}}";

    PriceFeed feed(std::unique_ptr<PriceSource>(new CoinGeckoSource("somecoin", QString("http://127.0.0.1:%1").arg(server.serverPort()))), nullptr);
    feed.setTimes(50, 400, 300);
    QList<QMap<QString, double> > results;
    connect(&feed, &PriceFeed::pricesChanged, [&results](const QMap<QString, double>& prices) { results.append(prices); });

    // Nothing is asked before it is started
    QTest::qWait(150);
    QVERIFY(requests.isEmpty());

    answer = reply("200 OK", good, "Set-Cookie: id=1\r\n");
    feed.start();
    QTRY_VERIFY(results.size() >= 2); // asked again after a while
    QCOMPARE(results.first()["usd"], 0.5);
    // Nothing but the request: no cookie, not even one that was set, no language of the user
    const QString request = requests.at(1);
    QVERIFY2(request.startsWith("GET /api/v3/simple/price?ids=somecoin&vs_currencies=usd,btc HTTP/1.1"), qPrintable(request));
    for (const QString& line : request.split("\r\n").mid(1)) {
        const QString name = line.section(':', 0, 0).toLower();
        QVERIFY2(QStringList({"", "host", "connection", "accept", "accept-encoding", "accept-language", "user-agent"}).contains(name), qPrintable(line));
    }
    QVERIFY(request.contains("Accept-Language: en\r\n"));
    QVERIFY(request.contains("User-Agent: Mozilla/5.0\r\n"));

    // Stopped: hidden at once, and nothing is asked any more
    feed.stop();
    QVERIFY(results.last().isEmpty());
    const int count = requests.size();
    QTest::qWait(200);
    QCOMPARE(requests.size(), count);

    // Refusals, junk and redirections to another place give no price
    for (const QByteArray& bad : {reply("451 Unavailable", "{}"), reply("429 Too Many Requests", good), reply("200 OK", "<html>"), reply("302 Found", good, QString("Location: http://127.0.0.1:%1/else\r\n").arg(server.serverPort()).toLatin1())}) {
        answer = bad;
        results.clear();
        requests.clear();
        feed.start();
        QTRY_VERIFY(!results.isEmpty());
        feed.stop();
        for (const QMap<QString, double>& prices : results)
            QVERIFY(prices.isEmpty());
        QVERIFY(!requests.join("").contains("/else"));
    }

    // A server that doesn't answer is given up, and asked less often
    answer.clear();
    results.clear();
    requests.clear();
    QElapsedTimer timer;
    timer.start();
    feed.start();
    QTRY_COMPARE(results.size(), 2);
    QVERIFY(timer.elapsed() >= 300 + 100 + 300 - 50); // the timeout, twice the interval, the timeout
    QCOMPARE(requests.size(), 2);
    QVERIFY(results.first().isEmpty());
    // Back again
    answer = reply("200 OK", good);
    QTRY_VERIFY(!results.last().isEmpty());
    feed.stop();
}

void GuiTests::priceKeyTest()
{
    // Only a key can be a key
    QVERIFY(CoinGeckoSource::isKey(KEY));
    for (const QString& bad : {QString(), QString("a b"), QString("a\r\nHost: evil"), QString("a\n"), QString("k\u00e9y"), QString(101, 'a')})
        QVERIFY(!CoinGeckoSource::isKey(bad));
    QCOMPARE(QUrl(CoinGeckoSource::keyUrl()).scheme(), QString("https"));
    QVERIFY(QUrl(CoinGeckoSource::keyUrl()).host().endsWith("coingecko.com"));

    // Only the source itself gets it, over TLS
    CoinGeckoSource real;
    QVERIFY(!real.hasKey());
    QVERIFY(real.headers(real.url()).isEmpty());
    real.setKey(KEY);
    QVERIFY(real.hasKey());
    QCOMPARE(real.headers(real.url()).size(), 1);
    QCOMPARE(real.headers(real.url()).first().first, QByteArray("x-cg-demo-api-key"));
    QCOMPARE(real.headers(real.url()).first().second, KEY.toLatin1());
    QVERIFY(!real.url().toString().contains(KEY));
    for (const QString& url : {"http://api.coingecko.com/api/v3/simple/price", "https://pro-api.coingecko.com/", "https://coingecko.com/", "https://api.coingecko.com.example/", "https://api.coingecko.com:8443/", "https://127.0.0.1/", "https://example.com/?api.coingecko.com"})
        QVERIFY2(real.headers(QUrl(url)).isEmpty(), qPrintable(url));
    real.setKey("a\r\nb");
    QVERIFY(!real.hasKey());
    QVERIFY(real.isKeyRefused(401, QByteArray()) == false);

    const QByteArray good = "{\"somecoin\":{\"usd\":0.5}}";
    messages.clear();
    QtMessageHandler handler = qInstallMessageHandler(CollectMessages);
    QLoggingCategory::setFilterRules("*.debug=true");
    {
        // In the header, and nowhere else
        FakeServer server;
        server.reply("200 OK", good);
        PriceFeed feed(std::unique_ptr<PriceSource>(new TestSource(server)), nullptr);
        feed.setTimes(100000, 200000, 2000);
        feed.setKey(KEY);
        feed.start();
        QTRY_COMPARE(feed.status(), PriceFeed::Good);
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(server.requests[0].contains("x-cg-demo-api-key: " + KEY + "\r\n"));
        QCOMPARE(server.requests[0].count(KEY), 1);
        QVERIFY(!server.requests[0].section("\r\n", 0, 0).contains(KEY));

        // Another key is used at once, and none is sent when it is taken away
        feed.setKey("CG-other");
        QTRY_COMPARE(server.requests.size(), 2);
        QVERIFY(server.requests[1].contains("x-cg-demo-api-key: CG-other\r\n"));
        feed.setKey(QString());
        QTRY_COMPARE(server.requests.size(), 3);
        QVERIFY(!server.requests[2].contains("x-cg-demo-api-key"));

        // A key and a start at the same time are one request
        feed.stop();
        feed.start();
        feed.setKey(KEY);
        QTRY_COMPARE(server.requests.size(), 4);
        QVERIFY(server.requests[3].contains(KEY));
        QTest::qWait(100);
        QCOMPARE(server.requests.size(), 4);
    }
    {
        // A redirection to another host isn't followed, so nothing is sent there
        FakeServer server, other;
        other.reply("200 OK", good);
        for (const QByteArray& status : {"301 Moved Permanently", "302 Found", "303 See Other", "307 Temporary Redirect", "308 Permanent Redirect"}) {
            server.requests.clear();
            server.reply(status, good, "Location: " + other.url().toLatin1() + "/api\r\n");
            PriceFeed feed(std::unique_ptr<PriceSource>(new TestSource(server)), nullptr);
            feed.setTimes(100000, 200000, 2000);
            feed.setKey(KEY);
            feed.start();
            QTRY_COMPARE(feed.status(), PriceFeed::Refused);
            QCOMPARE(server.requests.size(), 1);
            QTest::qWait(50);
            QCOMPARE(other.requests.size(), 0);
        }
    }
    {
        // The real source doesn't send it to a server without TLS, whatever the address
        FakeServer server;
        server.reply("200 OK", good);
        PriceFeed feed(std::unique_ptr<PriceSource>(new CoinGeckoSource("somecoin", server.url())), nullptr);
        feed.setKey(KEY);
        feed.start();
        QTRY_COMPARE(feed.status(), PriceFeed::Good);
        QVERIFY(!server.requests[0].contains(KEY));
    }
    {
        FakeServer server;
        server.reply("401 Unauthorized", "{\"status\":{\"error_code\":10002}}");
        PriceFeed feed(std::unique_ptr<PriceSource>(new TestSource(server)), nullptr);
        feed.setKey(KEY);
        feed.start();
        QTRY_COMPARE(feed.status(), PriceFeed::KeyRefused);
        QVERIFY(!feed.statusText().contains(KEY));
    }
    QLoggingCategory::setFilterRules(QString());
    qInstallMessageHandler(handler);
    for (const QString& message : messages)
        QVERIFY2(!message.contains(KEY), qPrintable(message));
}

void GuiTests::priceStatusTest()
{
    FakeServer server;
    PriceFeed feed(std::unique_ptr<PriceSource>(new TestSource(server)), nullptr);
    feed.setTimes(60, 100000, 250);
    QCOMPARE(feed.status(), PriceFeed::Off);
    QVERIFY(feed.statusText().isEmpty());

    struct Case { QByteArray status; QByteArray body; bool fKey; PriceFeed::Status expected; const char* words; };
    const QByteArray good = "{\"somecoin\":{\"usd\":0.5}}";
    const QList<Case> cases = {
        {"200 OK", good, true, PriceFeed::Good, ""},
        {"200 OK", "{}", true, PriceFeed::NoPrice, "has none"},
        {"401 Unauthorized", "", true, PriceFeed::KeyRefused, "refuses your API key"},
        {"401 Unauthorized", "", false, PriceFeed::Refused, "refuses to answer"},
        {"400 Bad Request", "{\"error_code\":10011}", true, PriceFeed::KeyRefused, "refuses your API key"},
        {"403 Forbidden", "", true, PriceFeed::Refused, "refuses to answer"},
        {"429 Too Many Requests", "", true, PriceFeed::RateLimited, "limits how often it is asked."},
        {"429 Too Many Requests", "", false, PriceFeed::RateLimited, "A free API key helps"},
        {"500 Internal Server Error", "", true, PriceFeed::Refused, "refuses to answer"}};
    for (const Case& test : cases) {
        server.reply(test.status, test.body);
        feed.stop();
        feed.setKey(test.fKey ? KEY : QString());
        feed.start();
        QCOMPARE(feed.status(), PriceFeed::Waiting);
        QVERIFY(feed.statusText().startsWith("Asking"));
        QTRY_VERIFY(feed.status() != PriceFeed::Waiting);
        QCOMPARE(feed.status(), test.expected);
        QVERIFY2(feed.statusText().contains(test.words), qPrintable(feed.statusText()));
    }

    // A server that says when to come back isn't asked before
    server.requests.clear();
    server.reply("429 Too Many Requests", "", "Retry-After: 1\r\n");
    feed.stop();
    feed.start();
    QTRY_COMPARE(server.requests.size(), 1);
    QTest::qWait(600); // twice the interval is long over
    QCOMPARE(server.requests.size(), 1);
    QTRY_COMPARE(server.requests.size(), 2);

    server.answer.clear();
    feed.stop();
    feed.start();
    QTRY_COMPARE(feed.status(), PriceFeed::NoAnswer);
    feed.stop();
    server.server.close();
    feed.start();
    QTRY_COMPARE(feed.status(), PriceFeed::NoNetwork);
    QVERIFY(feed.statusText().contains("can't be reached"));
    feed.stop();
    QVERIFY(feed.statusText().isEmpty());
}

void GuiTests::priceOptionsTest()
{
    QSettings().clear();
    OptionsModel model;
    QSignalSpy keys(&model, SIGNAL(priceKeyChanged(QString)));
    auto open = [&model]() {
        std::unique_ptr<OptionsDialog> dialog(new OptionsDialog(nullptr, false));
        dialog->setModel(&model);
        return dialog;
    };
    {
        std::unique_ptr<OptionsDialog> dialog = open();
        QLineEdit* key = dialog->findChild<QLineEdit*>("priceKey");
        QPushButton* show = dialog->findChild<QPushButton*>("priceKeyShow");
        QCheckBox* fetch = dialog->findChild<QCheckBox*>("fetchPrice");
        QPushButton* ok = dialog->findChild<QPushButton*>("okButton");
        QVERIFY(!fetch->isChecked());
        QVERIFY(dialog->findChild<QLabel*>("priceKeyNote")->text().contains("unencrypted"));
        QVERIFY(dialog->findChild<QLabel*>("priceKeyNote")->text().contains("api.coingecko.com"));

        // Masked until it is shown
        QCOMPARE(key->echoMode(), QLineEdit::Password);
        key->setText(KEY);
        QVERIFY(!key->displayText().contains(KEY));
        show->click();
        QCOMPARE(key->displayText(), KEY);
        show->click();
        QVERIFY(!key->displayText().contains(KEY));

        // The page of the keys is only opened by a click
        QList<QUrl> opened;
        dialog->urlOpener = [&opened](const QUrl& url) { opened.append(url); };
        key->clear();
        QVERIFY(opened.isEmpty());
        dialog->findChild<QPushButton*>("priceKeyGet")->click();
        QCOMPARE(opened, QList<QUrl>({QUrl(CoinGeckoSource::keyUrl())}));

        // Without a key there is a warning, and the user can go back
        fetch->setChecked(true);
        QString text;
        QMessageBox::StandardButton defaultButton;
        AnswerBox("priceWithoutKey", QMessageBox::No, &text, &defaultButton);
        ok->click();
        QCOMPARE(defaultButton, QMessageBox::No);
        QVERIFY(text.contains("production"));
        QVERIFY(text.contains("limited"));
        QVERIFY(!model.getFetchPrice());

        // Something that can't be a key is refused
        key->setText("no key");
        AnswerBox(QString(), QMessageBox::Ok, &text);
        ok->click();
        QVERIFY(text.contains("letters"));
        QVERIFY(!text.contains("no key"));
        QVERIFY(model.getPriceKey().isEmpty());

        // With a key there is nothing to ask
        key->setText(" " + KEY + " ");
        ok->click();
        QVERIFY(model.getFetchPrice());
        QCOMPARE(model.getPriceKey(), KEY);
        QCOMPARE(QSettings().value("strPriceKey").toString(), KEY);
        QCOMPARE(keys.count(), 1);
    }
    {
        // It is masked again, and not asked about if nothing changes
        std::unique_ptr<OptionsDialog> dialog = open();
        QLineEdit* key = dialog->findChild<QLineEdit*>("priceKey");
        QCOMPARE(key->text(), KEY);
        QCOMPARE(key->echoMode(), QLineEdit::Password);
        dialog->findChild<QPushButton*>("okButton")->click();
        QCOMPARE(keys.count(), 1);

        // The key is taken away
        key->clear();
        AnswerBox("priceWithoutKey", QMessageBox::Yes);
        dialog->findChild<QPushButton*>("okButton")->click();
        QVERIFY(model.getPriceKey().isEmpty());
        QVERIFY(!QSettings().contains("strPriceKey"));
        QVERIFY(model.getFetchPrice());
        QCOMPARE(keys.count(), 2);
    }
    {
        // Who has gone on without a key once isn't asked again
        std::unique_ptr<OptionsDialog> dialog = open();
        dialog->findChild<QPushButton*>("okButton")->click();
        QVERIFY(model.getFetchPrice());
    }
    QSettings().clear();
}

void GuiTests::selectionTest()
{
    QPalette palette;
    for (const char* highlight : {"#308cc6", "#2a82da", "#ffffff", "#ff8000", "#000000"}) {
        palette.setColor(QPalette::Highlight, QColor(highlight));
        palette.setColor(QPalette::HighlightedText, Qt::white);
        const QPalette readable = GUIUtil::readableSelection(palette);
        for (QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive})
            QVERIFY(GUIUtil::contrast(readable.color(group, QPalette::HighlightedText), readable.color(group, QPalette::Highlight)) >= 4.5);
    }
    palette.setColor(QPalette::Highlight, QColor("#404040"));
    palette.setColor(QPalette::HighlightedText, Qt::black);
    QPalette readable = GUIUtil::readableSelection(palette);
    QVERIFY(GUIUtil::contrast(readable.color(QPalette::HighlightedText), readable.color(QPalette::Highlight)) >= 4.5);
    // What can be read stays as it is
    palette.setColor(QPalette::HighlightedText, Qt::white);
    readable = GUIUtil::readableSelection(palette);
    QCOMPARE(readable.color(QPalette::Highlight), QColor("#404040"));
}

void GuiTests::receivedTest()
{
    TestWallet test;
    CKey key, unused;
    key.MakeNewKey(true);
    unused.MakeNewKey(true);
    const CTxDestination dest = key.GetPubKey().GetID();
    const QString address = QString::fromStdString(EncodeDestination(dest));
    SendCoinsRecipient request(address, "label", 5 * COIN, "");
    RecentRequestsTableModel* model = test.model->getRecentRequestsTableModel();
    model->addNewRequest(request);
    SendCoinsRecipient other(QString::fromStdString(EncodeDestination(unused.GetPubKey().GetID())), "other", 0, "");
    model->addNewRequest(other);
    auto received = [model](const QString& label) {
        for (int row = 0; row < model->rowCount(QModelIndex()); row++) {
            if (model->index(row, RecentRequestsTableModel::Label, QModelIndex()).data(Qt::EditRole).toString() == label)
                return model->index(row, RecentRequestsTableModel::Received, QModelIndex()).data(Qt::EditRole).toString();
        }
        return QString("no such row");
    };
    QCOMPARE(model->columnCount(QModelIndex()), (int)RecentRequestsTableModel::NUMBER_OF_COLUMNS);
    QVERIFY(model->headerData(RecentRequestsTableModel::Received, Qt::Horizontal, Qt::DisplayRole).toString().startsWith("Received"));
    QCOMPARE(received("label"), QString("0.00000000"));

    // Two payments in the chain, one that isn't, and an output to the other address
    const CScript script = GetScriptForDestination(dest);
    auto add = [&test](const std::vector<CTxOut>& outputs, bool fInChain) {
        CMutableTransaction tx;
        tx.vin.push_back(CTxIn(COutPoint(GetRandHash(), 0)));
        tx.vout = outputs;
        CWalletTx wtx(test.wallet.get(), MakeTransactionRef(tx));
        if (fInChain)
            wtx.SetMerkleBranch(chainActive.Tip(), 0);
        LOCK2(cs_main, test.wallet->cs_wallet);
        test.wallet->AddToWallet(wtx);
    };
    add({CTxOut(2 * COIN, script), CTxOut(7 * COIN, GetScriptForDestination(unused.GetPubKey().GetID()))}, true);
    add({CTxOut(COIN / 4, script), CTxOut(COIN / 4, script)}, true);
    add({CTxOut(100 * COIN, script)}, false);
    QSignalSpy changed(model, SIGNAL(dataChanged(QModelIndex,QModelIndex,QVector<int>)));
    model->updateReceived();
    QCOMPARE(changed.count(), 1);
    QCOMPARE(received("label"), QString("2.50000000"));
    QCOMPARE(received("other"), QString("7.00000000"));
    model->updateReceived();
    QCOMPARE(changed.count(), 1); // nothing new

    model->sort(RecentRequestsTableModel::Received, Qt::DescendingOrder);
    QCOMPARE(model->index(0, RecentRequestsTableModel::Label, QModelIndex()).data(Qt::EditRole).toString(), QString("other"));
    model->sort(RecentRequestsTableModel::Received, Qt::AscendingOrder);
    QCOMPARE(model->index(0, RecentRequestsTableModel::Label, QModelIndex()).data(Qt::EditRole).toString(), QString("label"));
}

void GuiTests::reissueTest()
{
    TestWallet test;
    CAssetsCache* cacheBefore = passets;
    CAssetsCache cache;
    passets = &cache;
    {
        LOCK(cs_main);
        QVERIFY(passets->AddNewAsset(CNewAsset("TWO", 1000 * COIN, 2, 1, 0, ""), "", 1, uint256()));
        QVERIFY(passets->AddNewAsset(CNewAsset("EIGHT", 1000 * COIN + 1, 8, 1, 0, ""), "", 1, uint256()));
    }
    {
        ReissueAssetDialog dialog(test.style.get());
        dialog.setModel(test.model.get());
        QComboBox* assets = dialog.findChild<QComboBox*>("comboBox");
        QLabel* note = dialog.findChild<QLabel*>("unitNoteLabel");
        QSpinBox* units = dialog.findChild<QSpinBox*>("unitSpinBox");
        QDoubleSpinBox* quantity = dialog.findChild<QDoubleSpinBox*>("quantitySpinBox");
        QVERIFY(note->isHidden());

        QSortFilterProxyModel* proxy = qobject_cast<QSortFilterProxyModel*>(assets->model());
        QVERIFY(proxy);
        QStringListModel* list = qobject_cast<QStringListModel*>(proxy->sourceModel());
        QVERIFY(list);
        list->setStringList({"", "TWO", "EIGHT"});

        assets->setCurrentIndex(1);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onAssetSelected", Q_ARG(int, 1)));
        QVERIFY(!note->isHidden());
        QVERIFY(note->text().contains("raised from 2 up to 8, but never lowered"));
        QCOMPARE(note->text(), units->accessibleDescription());
        QVERIFY(units->isEnabled());
        QCOMPARE(units->minimum(), 2);
        QCOMPARE(quantity->decimals(), 2);
        units->setValue(1); // can't be lowered
        QCOMPARE(units->value(), 2);

        // The new total has the new decimals, and is exact
        quantity->setValue(0.29);
        units->setValue(4);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onQuantityChanged", Q_ARG(double, 0.29)));
        QWidget* updated = dialog.findChild<QWidget*>("updatedAssetData");
        QVERIFY(updated);
        QVERIFY2(updated->property("plainText").toString().contains("1000.2900"), qPrintable(updated->property("plainText").toString()));

        assets->setCurrentIndex(2);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onAssetSelected", Q_ARG(int, 2)));
        QVERIFY(note->text().contains("the most decimals there are"));
        QVERIFY(!units->isEnabled());
        QCOMPARE(quantity->decimals(), 8);
        QVERIFY(dialog.findChild<QWidget*>("currentAssetData")->property("plainText").toString().contains("1000.00000001"));
    }
    passets = cacheBefore;
}

void GuiTests::restrictedPageTest()
{
    TestWallet test;
    RestrictedAssetsDialog dialog(test.style.get());
    dialog.setModel(test.model.get());

    // The forms keep their size in a small window and can be scrolled
    QTabWidget* tabs = dialog.findChild<QTabWidget*>("tabWidget");
    QCOMPARE(tabs->count(), 2);
    dialog.resize(400, 300);
    dialog.show();
    for (int i = 0; i < tabs->count(); i++) {
        tabs->setCurrentIndex(i);
        QScrollArea* area = qobject_cast<QScrollArea*>(tabs->widget(i));
        QVERIFY(area);
        QVERIFY(area->widget()->height() >= area->widget()->sizeHint().height());
        QVERIFY(area->widget()->width() >= area->widget()->minimumSizeHint().width());
    }

    // What applies to one address and to all is apart, but only one thing is chosen
    QGroupBox* single = dialog.findChild<QGroupBox*>("groupBoxAddress");
    QGroupBox* global = dialog.findChild<QGroupBox*>("groupBoxGlobal");
    QVERIFY(single && global);
    QVERIFY(!single->title().isEmpty() && !global->title().isEmpty());
    QRadioButton* freeze = single->findChild<QRadioButton*>("radioButtonFreezeAddress");
    QRadioButton* freezeAll = global->findChild<QRadioButton*>("radioButtonGlobalFreeze");
    QVERIFY(freeze && freezeAll);
    QVERIFY(freeze->isChecked());
    freezeAll->setChecked(true);
    QVERIFY(!freeze->isChecked());
    QVERIFY(dialog.findChild<QLabel*>("labelWarning")->wordWrap());

    // The search fields reach the lists
    QAbstractItemModel* assets = dialog.findChild<QTableView*>("listAssets")->model();
    AssetFilterProxy* assetProxy = qobject_cast<AssetFilterProxy*>(assets);
    QVERIFY(assetProxy);
    QStandardItemModel names;
    for (const QString& name : {"$ONE", "$TWO", "#ONE"}) {
        QStandardItem* item = new QStandardItem(name);
        item->setData(name, AssetTableModel::AssetNameRole);
        names.appendRow(item);
    }
    assetProxy->setSourceModel(&names);
    QCOMPARE(assets->rowCount(), 2);
    dialog.findChild<QLineEdit*>("lineEditAssetSearch")->setText("two");
    QCOMPARE(assets->rowCount(), 1);

    QSortFilterProxyModel* addresses = qobject_cast<QSortFilterProxyModel*>(dialog.findChild<QTableView*>("myAddressList")->model());
    QVERIFY(addresses);
    QStandardItemModel rows(2, 3);
    rows.setItem(0, 0, new QStandardItem("first"));
    rows.setItem(0, 2, new QStandardItem("Raddress1"));
    rows.setItem(1, 2, new QStandardItem("Raddress2"));
    addresses->setSourceModel(&rows);
    dialog.findChild<QLineEdit*>("lineEditAddressSearch")->setText("ADDRESS2"); // any column, any case
    QCOMPARE(addresses->rowCount(), 1);
    dialog.findChild<QLineEdit*>("lineEditAddressSearch")->clear();
    QCOMPARE(addresses->rowCount(), 2);
}

void GuiTests::confirmationsTest()
{
    const int nRecommended = TransactionRecord::RecommendedNumConfirmations;
    QCOMPARE(nRecommended, 60);
    QCOMPARE(TransactionRecord::confirmationIcon(1), 1);
    QCOMPARE(TransactionRecord::confirmationIcon(11), 1);
    QCOMPARE(TransactionRecord::confirmationIcon(12), 2);
    QCOMPARE(TransactionRecord::confirmationIcon(59), 5);
    QCOMPARE(TransactionRecord::confirmationIcon(1000), 5);
}

void GuiTests::assetFeeTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    CAssetsCache* cacheBefore = passets;
    CAssetsCache cache;
    passets = &cache;
    {
        CWallet wallet;
        LOCK2(cs_main, wallet.cs_wallet);
        CKey key, other;
        key.MakeNewKey(true);
        other.MakeNewKey(true);
        wallet.AddKeyPubKey(key, key.GetPubKey());
        const CScript mine = GetScriptForDestination(key.GetPubKey().GetID());
        const CScript theirs = GetScriptForDestination(other.GetPubKey().GetID());

        CMutableTransaction funding;
        funding.vout.push_back(CTxOut(10 * COIN, mine));
        AddWallet(wallet, funding);

        // An asset is sent to somebody, and the coins come back but for the fee
        CMutableTransaction send;
        send.vin.push_back(CTxIn(COutPoint(funding.GetHash(), 0)));
        CScript assetScript = theirs;
        CAssetTransfer("FEE", 5 * COIN).ConstructTransaction(assetScript);
        send.vout.push_back(CTxOut(0, assetScript));
        send.vout.push_back(CTxOut(9 * COIN, mine));
        CWalletTx wtx(&wallet, MakeTransactionRef(send));
        QList<TransactionRecord> records = TransactionRecord::decomposeTransaction(&wallet, wtx);
        QVERIFY(records.size() >= 1);
        QCOMPARE(records[0].type, TransactionRecord::AssetFee);
        QCOMPARE((qint64)(records[0].credit + records[0].debit), (qint64)-COIN);
        QVERIFY(!records[0].isAsset());
        bool fSent = false;
        for (const TransactionRecord& record : records) {
            QVERIFY(record.type != TransactionRecord::SendToSelf);
            if (record.type == TransactionRecord::TransferTo) {
                fSent = true;
                QVERIFY(record.isAsset());
                QCOMPARE(QString::fromStdString(record.assetName), QString("FEE"));
                QVERIFY(record.fromAddress.empty());
            }
        }
        QCOMPARE(fSent, AreAssetsDeployed()); // the asset has a record of its own, where assets are active from the first block

        // Without assets it is a payment to yourself, as before
        send.vout.erase(send.vout.begin());
        records = TransactionRecord::decomposeTransaction(&wallet, CWalletTx(&wallet, MakeTransactionRef(send)));
        QCOMPARE(records.size(), 1);
        QCOMPARE(records[0].type, TransactionRecord::SendToSelf);
    }
    passets = cacheBefore;
}

void GuiTests::sourceAddressTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    CWallet wallet;
    LOCK2(cs_main, wallet.cs_wallet);
    CBasicKeyStore keystore;
    CKey key, other;
    key.MakeNewKey(true);
    other.MakeNewKey(true);
    wallet.AddKeyPubKey(key, key.GetPubKey());
    keystore.AddKey(other);
    const CScript mine = GetScriptForDestination(key.GetPubKey().GetID());
    const CScript theirs = GetScriptForDestination(other.GetPubKey().GetID());

    // Somebody pays this wallet; what they spend isn't in the wallet
    CMutableTransaction unknown;
    unknown.vout.push_back(CTxOut(10 * COIN, theirs));
    CMutableTransaction payment;
    payment.vin.push_back(CTxIn(COutPoint(unknown.GetHash(), 0)));
    payment.vout.push_back(CTxOut(9 * COIN, mine));
    QVERIFY(SignSignature(keystore, CTransaction(unknown), payment, 0, SIGHASH_ALL));

    bool fUnknown;
    std::vector<std::string> from = TransactionRecord::sourceAddresses(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)), fUnknown);
    QCOMPARE(from.size(), (size_t)1);
    QCOMPARE(from[0], EncodeDestination(other.GetPubKey().GetID()));
    QVERIFY(!fUnknown);
    QList<TransactionRecord> records = TransactionRecord::decomposeTransaction(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)));
    QCOMPARE(records.size(), 1);
    QCOMPARE(records[0].type, TransactionRecord::RecvWithAddress);
    QCOMPARE(records[0].fromAddress, from[0]);

    // Known from the wallet, whatever the input looks like
    AddWallet(wallet, unknown);
    payment.vin[0].scriptSig = CScript();
    from = TransactionRecord::sourceAddresses(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)), fUnknown);
    QCOMPARE(from.size(), (size_t)1);
    QVERIFY(!fUnknown);

    // Inputs that tell nothing: empty, a lone signature, junk of the right shape, something that isn't a key
    const std::vector<unsigned char> signature(71, 0x30), junk(33, 0x02 + 0x40), short_(5, 1);
    for (const CScript& script : {CScript(), CScript() << signature, CScript() << signature << junk, CScript() << short_ << ToByteVector(other.GetPubKey()), CScript() << signature << ToByteVector(other.GetPubKey()) << OP_1}) {
        payment.vin[0].prevout.hash = uint256S("01");
        payment.vin[0].scriptSig = script;
        from = TransactionRecord::sourceAddresses(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)), fUnknown);
        QVERIFY(from.empty());
        QVERIFY(fUnknown);
    }
}

void GuiTests::assetFilterTest()
{
    QStandardItemModel model;
    for (const QString& name : {"$ONE", "$TWO", "ONE", "#ONE"}) {
        QStandardItem* item = new QStandardItem(name);
        item->setData(name, AssetTableModel::AssetNameRole);
        model.appendRow(item);
    }
    AssetFilterProxy proxy;
    proxy.setSourceModel(&model);
    proxy.setAssetNamePrefix("$");
    QCOMPARE(proxy.rowCount(), 2);
    proxy.setAssetNameContains("one"); // the search doesn't bring back assets of another kind
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data().toString(), QString("$ONE"));
    proxy.setAssetNameContains("");
    QCOMPARE(proxy.rowCount(), 2);
    proxy.setAssetNamePrefix("");
    proxy.setAssetNameContains("ONE");
    QCOMPARE(proxy.rowCount(), 3);
}

namespace {
UniValue echouri(const JSONRPCRequest& request)
{
    return request.URI;
}
const CRPCCommand echoUriCommand = {"test", "echouri", &echouri, {}};
} // namespace

void WalletsTests::initTestCase()
{
    QVERIFY(settingsDir.isValid());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
}

void WalletsTests::walletsTest()
{
    // Assets are active from height 432 on regtest
    TestChain100Setup setup;
    const CScript coinbase = GetScriptForRawPubKey(setup.coinbaseKey.GetPubKey());
    while (!AreAssetsDeployed() && chainActive.Height() < 600)
        setup.CreateAndProcessBlock({}, coinbase);
    QVERIFY(AreAssetsDeployed());

    CAssetsCache* cacheBefore = passets;
    CAssetsCache cache;
    passets = &cache;
    CMyRestrictedDB* restrictedBefore = pmyrestricteddb;
    CMyRestrictedDB restrictedDb(1 << 20, true, true);
    pmyrestricteddb = &restrictedDb;
    bitdb.MakeMock();
    {
        LOCK(cs_main);
        QVERIFY(passets->AddNewAsset(CNewAsset("ALPHA", 100 * COIN, 0, 1, 0, ""), "", 1, uint256()));
        QVERIFY(passets->AddNewAsset(CNewAsset("BETA", 100 * COIN, 0, 1, 0, ""), "", 1, uint256()));
    }

    // Two wallets, each with an asset, its owner token and a tagged address
    std::unique_ptr<CWallet> wallets[2];
    std::string addresses[2];
    const char* names[2] = {"ALPHA", "BETA"};
    for (int i = 0; i < 2; i++) {
        wallets[i].reset(new CWallet(std::unique_ptr<CWalletDBWrapper>(new CWalletDBWrapper(&bitdb, i ? "wallet_two.dat" : "wallet_one.dat"))));
        bool fFirstRun;
        wallets[i]->LoadWallet(fFirstRun);
        CKey key;
        key.MakeNewKey(true);
        LOCK2(cs_main, wallets[i]->cs_wallet);
        wallets[i]->AddKeyPubKey(key, key.GetPubKey());
        const CTxDestination dest = key.GetPubKey().GetID();
        addresses[i] = EncodeDestination(dest);
        CMutableTransaction tx;
        tx.vin.push_back(CTxIn(COutPoint(GetRandHash(), 0)));
        CScript asset = GetScriptForDestination(dest);
        CAssetTransfer(names[i], (i + 5) * COIN).ConstructTransaction(asset);
        CScript owner = GetScriptForDestination(dest);
        CAssetTransfer(std::string(names[i]) + OWNER_TAG, OWNER_ASSET_AMOUNT).ConstructTransaction(owner);
        tx.vout.push_back(CTxOut(0, asset));
        tx.vout.push_back(CTxOut(0, owner));
        CWalletTx wtx(wallets[i].get(), MakeTransactionRef(tx));
        wtx.SetMerkleBranch(chainActive.Tip(), 0);
        wallets[i]->AddToWallet(wtx);
        QVERIFY(restrictedDb.WriteTaggedAddress(addresses[i], "#TAG", true, 1));
    }

    // The balances are those of the wallet that is asked
    {
        LOCK2(cs_main, wallets[1]->cs_wallet);
        std::map<std::string, std::vector<COutput> > outputs;
        std::map<std::string, CAmount> balances;
        QVERIFY(GetAllMyAssetBalances(wallets[1].get(), outputs, balances));
        QCOMPARE((int)balances.size(), 2);
        QCOMPARE((qint64)balances["BETA"], (qint64)(6 * COIN));
        QCOMPARE((qint64)balances["BETA!"], (qint64)OWNER_ASSET_AMOUNT);
        CAmount balance = 0;
        QVERIFY(GetMyAssetBalance(wallets[0].get(), "ALPHA", balance, 0));
        QCOMPARE((qint64)balance, (qint64)(5 * COIN));
        balance = 0;
        QVERIFY(GetMyAssetBalance(wallets[0].get(), "BETA", balance, 0));
        QCOMPARE((qint64)balance, (qint64)0);
        QVERIFY(!GetAllMyAssetBalances(nullptr, outputs, balances));
    }

    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    QSettings().setValue("fCheckUpdates", false);
    OptionsModel options;
    std::unique_ptr<WalletModel> models[2];
    for (int i = 0; i < 2; i++) {
        models[i].reset(new WalletModel(style.get(), wallets[i].get(), &options));
        QCOMPARE(models[i]->getWalletName(), QString(i ? "wallet_two" : "wallet_one"));

        // Each wallet lists its own assets, and the addresses of its own that have tags
        AssetTableModel* assets = models[i]->getAssetTableModel();
        QCOMPARE(assets->rowCount(QModelIndex()), 1);
        QCOMPARE(assets->index(0, 0).data(AssetTableModel::AssetNameRole).toString(), QString(names[i]));
        QVERIFY(assets->index(0, 0).data(AssetTableModel::AdministratorRole).toBool());
        MyRestrictedAssetsTableModel* tagged = models[i]->getMyRestrictedAssetsTableModel();
        QCOMPARE(tagged->rowCount(QModelIndex()), 1);
        QCOMPARE(tagged->index(0, 0).data(MyRestrictedAssetsTableModel::AddressRole).toString(), QString::fromStdString(addresses[i]));
    }

    {
        // The main window offers both wallets, and the pages follow the one that is chosen
        std::unique_ptr<const NetworkStyle> network(NetworkStyle::instantiate("regtest"));
        ClientModel client(&options);
        RavenGUI window(style.get(), network.get());
        window.setClientModel(&client);
        QComboBox* selector = window.findChild<QComboBox*>("walletSelector");
        QVERIFY(selector);
        QVERIFY(window.addWallet(models[0].get()));
        QVERIFY(selector->isHidden()); // nothing to choose with one wallet
        QVERIFY(window.addWallet(models[1].get()));
        QVERIFY(!selector->isHidden());
        QVERIFY(!selector->parentWidget()->isHidden()); // the top bar is there also without a price
        QCOMPARE(selector->count(), 2);
        QCOMPARE(selector->itemText(1), QString("wallet_two"));
        QVERIFY(!selector->accessibleName().isEmpty());
        WalletFrame* frame = window.findChild<WalletFrame*>();
        QVERIFY(frame);
        QVERIFY(window.setCurrentWallet("wallet_one"));
        for (int i : {1, 0, 1}) {
            selector->setCurrentIndex(i);
            WalletView* view = frame->currentWalletView();
            QVERIFY(view);
            QCOMPARE(view->getWalletModel(), models[i].get());
            CoreRewardsBackend* rewards = view->findChild<CoreRewardsBackend*>();
            QVERIFY(rewards);
            QCOMPARE(rewards->assets(), QStringList(names[i]));
            CoreAssetDetailsBackend* details = view->findChild<CoreAssetDetailsBackend*>();
            QVERIFY(details);
            QVERIFY(details->assets().contains(names[i]));
            QVERIFY(!details->assets().contains(names[1 - i]));
        }
        window.removeAllWallets();
        window.setClientModel(nullptr); // stops the console thread, as at shutdown
    }

    {
        // The console runs commands with the wallet chosen there
        QVERIFY(tableRPC.appendCommand("echouri", &echoUriCommand));
        if (RPCIsInWarmup(nullptr))
            SetRPCWarmupFinished();
        ClientModel client(&options);
        RPCConsole console(style.get(), nullptr);
        console.setClientModel(&client); // starts the thread that runs commands
        console.addWallet(models[0].get());
        console.addWallet(models[1].get());
        QComboBox* selector = console.findChild<QComboBox*>("WalletSelector");
        QVERIFY(selector);
        QCOMPARE(selector->count(), 3);
        QCOMPARE(selector->currentIndex(), 1);
        QLineEdit* line = console.findChild<QLineEdit*>("lineEdit");
        QTextEdit* messages = console.findChild<QTextEdit*>("messagesWidget");
        QVERIFY(line && messages);
        selector->setCurrentIndex(2);
        line->setText("echouri");
        QVERIFY(QMetaObject::invokeMethod(&console, "on_lineEdit_returnPressed"));
        QTRY_VERIFY2(messages->toPlainText().contains("/wallet/wallet_two"), qPrintable(messages->toPlainText()));
        QVERIFY(!messages->toPlainText().contains("/wallet/wallet_one"));
        console.setClientModel(nullptr);
    }

    for (int i = 0; i < 2; i++) {
        models[i].reset();
        wallets[i].reset();
    }
    bitdb.Flush(true);
    bitdb.Reset();
    pmyrestricteddb = restrictedBefore;
    passets = cacheBefore;
}
