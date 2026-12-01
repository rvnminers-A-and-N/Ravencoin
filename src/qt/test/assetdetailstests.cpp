// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetdetailstests.h"

#include "qt/assetamount.h"
#include "qt/assetdetailsdialog.h"
#include "qt/assetlistmodel.h"
#include "qt/coreassetdetailsbackend.h"
#include "qt/darkstyle.h"
#include "qt/platformstyle.h"

#include "assets/assetdb.h"
#include "assets/assets.h"
#include "test/test_raven.h"
#include "validation.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>

static const qint64 UNIT = 100000000;
static const QString IPFS_HASH = "QmZPGfJojdTzaqCWJu2m3krark38X1rqEHBo4SjeqHKB26";
static const QString TXID = "6d539a227b256e0fce13c57d75a9135aa133533d10a0bde055e9322c6bac9435";

namespace {

class FakeDetails : public AssetDetailsBackend
{
public:
    AssetFeatureStatus currentStatus;
    bool fIndexed = true;
    bool fWorking = false;
    QMap<QString, AssetDetails> map;
    QList<AssetHistoryEntry> historyList;
    QList<AssetCoin> coinList;
    QString gateway = "https://gateway.example/ipfs/%s";
    QStringList calls;
    mutable int reads = 0;

    AssetFeatureStatus status() const override { return currentStatus; }
    bool isIndexed() const override { return fIndexed; }
    QStringList assets() const override { return map.keys(); }
    bool details(const QString& name, AssetDetails& details, QString& error) const override
    {
        reads++;
        if (!map.contains(name)) {
            error = "There is no asset with this name.";
            return false;
        }
        details = map[name];
        return true;
    }
    QList<AssetHistoryEntry> history(const QString&) const override { return historyList; }
    QList<AssetCoin> coins(const QString&) const override { return coinList; }
    void setLocked(const AssetCoin& coin, bool fLocked) override
    {
        for (AssetCoin& entry : coinList) {
            if (entry.id() == coin.id())
                entry.fLocked = fLocked;
        }
    }
    bool startHolders(const QString& name) override { if (fWorking) return false; calls << "holders " + name; return fWorking = true; }
    bool startTagged(const QString& name) override { if (fWorking) return false; calls << "tagged " + name; return fWorking = true; }
    bool isWorking() const override { return fWorking; }
    QString gatewayUrl() const override { return gateway; }

    void finishHolders(const QString& name, const QList<HolderEntry>& holders, int count, qint64 total, const QString& error = QString()) { fWorking = false; Q_EMIT holdersReady(name, holders, count, total, error); }
    void finishTagged(const QString& name, const QList<HolderEntry>& holders, int count) { fWorking = false; Q_EMIT taggedReady(name, holders, count, QString()); }
    void changed() { Q_EMIT statusChanged(); }
    void chain() { Q_EMIT chainChanged(); }
};

AssetDetails Details(const QString& name, AssetDetails::Kind kind, qint64 amount, int units)
{
    AssetDetails details;
    details.name = name;
    details.kind = kind;
    details.amount = amount;
    details.units = units;
    details.height = 1234;
    return details;
}

void FillBackend(FakeDetails& backend)
{
    AssetDetails alpha = Details("ALPHA", AssetDetails::Root, 2100000000000000000LL, 3);
    alpha.fReissuable = true;
    alpha.hash = IPFS_HASH;
    alpha.ownerToken = "ALPHA!";
    alpha.fOwner = true;
    alpha.balance = 12345 * UNIT + 67800000;
    alpha.locked = 5 * UNIT;
    backend.map["ALPHA"] = alpha;

    AssetDetails restricted = Details("$ALPHA", AssetDetails::Restricted, 1000 * UNIT, 0);
    restricted.ownerToken = "ALPHA!";
    restricted.verifier = "#KYC&!#BANNED";
    restricted.fFrozen = true;
    restricted.hash = TXID;
    backend.map["$ALPHA"] = restricted;

    backend.map["#KYC"] = Details("#KYC", AssetDetails::Qualifier, 5 * UNIT, 0);
    backend.map["ALPHA#1"] = Details("ALPHA#1", AssetDetails::Unique, UNIT, 0);

    AssetHistoryEntry a;
    a.txid = TXID;
    a.time = 1800000000;
    a.type = "Assets Received";
    a.address = "Rsender";
    a.amount = 1000 * UNIT + 50000000;
    a.fConfirmed = true;
    AssetHistoryEntry b = a;
    b.n = 1;
    b.time += 1000;
    b.type = "Assets Sent";
    b.amount = -2 * UNIT;
    b.fConfirmed = false;
    backend.historyList = {a, b};

    AssetCoin coin;
    coin.txid = TXID;
    coin.address = "Rmine";
    coin.amount = 12345 * UNIT + 67800000;
    coin.confirmations = 100;
    AssetCoin locked = coin;
    locked.n = 1;
    locked.amount = 5 * UNIT;
    locked.fLocked = true;
    backend.coinList = {coin, locked};
}

std::unique_ptr<const PlatformStyle>& Style()
{
    static std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    return style;
}

struct TestPage
{
    FakeDetails backend;
    AssetDetailsPage page;
    QList<QUrl> opened;

    TestPage() : page(Style().get())
    {
        page.urlOpener = [this](const QUrl& url) { opened.append(url); };
        FillBackend(backend);
        page.setBackend(&backend);
        page.showAsset("ALPHA");
    }
    template <typename T> T* find(const char* name) { T* widget = page.findChild<T*>(name); Q_ASSERT(widget); return widget; }
    QPushButton* button(const char* name) { return find<QPushButton>(name); }
    /** Without the separators */
    QString text(const char* name) { return find<QLabel>(name)->text().remove(QChar(0x2009)); }
    AssetTableView* view(const char* name) { return find<AssetTableView>(name); }
};

void AnswerBox(QMessageBox::StandardButton answer, QString* text = nullptr, QMessageBox::StandardButton* defaultButton = nullptr)
{
    QTimer::singleShot(0, qApp, [answer, text, defaultButton]() {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            QMessageBox* box = qobject_cast<QMessageBox*>(widget);
            if (!box || !box->isVisible())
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

HolderEntry Holder(const QString& address, qint64 amount)
{
    HolderEntry entry;
    entry.address = address;
    entry.amount = amount;
    return entry;
}

} // namespace

void AssetDetailsTests::initTestCase()
{
    qRegisterMetaType<QList<HolderEntry> >("QList<HolderEntry>");
}

void AssetDetailsTests::amountTest()
{
    QCOMPARE(AssetAmount::format(0, 0), QString("0"));
    QCOMPARE(AssetAmount::format(150000000, 8), QString("1.50000000"));
    QCOMPARE(AssetAmount::format(150000000, 1), QString("1.5"));
    QCOMPARE(AssetAmount::format(150000000, 0), QString("1.5")); // never hides what is there
    QCOMPARE(AssetAmount::format(-1, 8), QString("-0.00000001"));
    QCOMPARE(AssetAmount::format(2100000000000000000LL, 0), QString("21000000000"));
    QCOMPARE(AssetAmount::format(2099999999999999999LL, 8), QString("20999999999.99999999"));
    QCOMPARE(AssetAmount::format(2099999999999999999LL, 8, true), QStringList({"20", "999", "999", "999.99999999"}).join(QChar(0x2009)));

    qint64 amount = -1;
    QVERIFY(AssetAmount::parse("20999999999.99999999", 8, amount));
    QCOMPARE(amount, 2099999999999999999LL);
    QVERIFY(AssetAmount::parse(" 1 000.50 ", 1, amount));
    QCOMPARE(amount, 100050000000LL);
    QVERIFY(AssetAmount::parse(".5", 1, amount));
    QCOMPARE(amount, 50000000LL);
    QVERIFY(AssetAmount::parse("5.", 0, amount));
    QCOMPARE(amount, 500000000LL);
    QVERIFY(AssetAmount::parse("21000000000", 0, amount));
    amount = 7;
    for (const QString& bad : {"", ".", "-1", "+1", "1e3", "0x1", "1,5", "1.5.5", "21000000000.00000001", "99999999999", "999999999999999999999"})
        QVERIFY2(!AssetAmount::parse(bad, 8, amount), qPrintable(bad));
    QVERIFY(!AssetAmount::parse("1.55", 1, amount));
    QVERIFY(!AssetAmount::parse("1.5", 0, amount));
    QCOMPARE(amount, 7LL);
    // What is formatted can be parsed
    for (qint64 n : {1LL, 99999999LL, 100000000LL, 123456789012345678LL}) {
        QVERIFY(AssetAmount::parse(AssetAmount::format(n, 8, true), 8, amount));
        QCOMPARE(amount, n);
    }

    // 0.29 is a little less as a double
    QCOMPARE(AssetAmount::fromDouble(0.29, 2), 29000000LL);
    QCOMPARE(AssetAmount::fromDouble(0.29, 8), 29000000LL);
    QCOMPARE(AssetAmount::fromDouble(1234567.1, 1), 123456710000000LL);
    QCOMPARE(AssetAmount::fromDouble(21000000000.0, 0), 2100000000000000000LL);
}

void AssetDetailsTests::detailsTest()
{
    TestPage test;
    QCOMPARE(test.text("detailName"), QString("ALPHA"));
    QCOMPARE(test.text("detailKind"), QString("Asset"));
    QCOMPARE(test.text("detailAmount"), QString("21000000000.000"));
    QCOMPARE(test.text("detailUnits"), QString("3"));
    QVERIFY(test.text("detailReissuable").startsWith("Yes"));
    QVERIFY(test.text("detailHeight").startsWith("1234"));
    QCOMPARE(test.text("detailHash"), IPFS_HASH);
    QCOMPARE(test.text("detailOwner"), QString("ALPHA!, in this wallet"));
    QCOMPARE(test.text("detailRestrictions"), QString("None"));
    QCOMPARE(test.text("detailBalance"), QString("12345.678 and 5.000 locked or frozen"));
    test.button("buttonCopyHash")->click();
    QCOMPARE(QApplication::clipboard()->text(), IPFS_HASH);

    // A name that isn't there
    QComboBox* name = test.find<QComboBox>("nameBox");
    name->setEditText("NOTHING");
    test.button("buttonShow")->click();
    QVERIFY(!test.find<QLabel>("problemText")->isHidden());
    QVERIFY(test.text("problemText").contains("no asset"));
    QVERIFY(test.text("detailName").isEmpty());
    QVERIFY(!test.button("buttonCopyHash")->isEnabled());
    QVERIFY(!test.button("buttonHolders")->isEnabled());
    QVERIFY(!test.button("buttonSnapshot")->isEnabled());

    name->setEditText("ALPHA#1");
    test.button("buttonShow")->click();
    QVERIFY(test.find<QLabel>("problemText")->isHidden());
    QCOMPARE(test.text("detailKind"), QString("Unique asset"));
    QCOMPARE(test.text("detailOwner"), QString("None"));
    QCOMPARE(test.text("detailHash"), QString("None"));
    QVERIFY(!test.button("buttonSnapshot")->isEnabled());
    QVERIFY(!test.button("buttonOpen")->isEnabled());

    QSignalSpy wanted(&test.page, SIGNAL(snapshotRequested(QString)));
    test.page.showAsset("ALPHA");
    test.button("buttonSnapshot")->click();
    QCOMPARE(wanted.first().at(0).toString(), QString("ALPHA"));

    for (int kind = AssetDetails::Root; kind <= AssetDetails::Other; kind++)
        QVERIFY(!AssetDetailsPage::kindText((AssetDetails::Kind)kind).isEmpty());

    // A window that isn't shown doesn't read with every block, one that is does
    const int reads = test.backend.reads;
    test.backend.chain();
    QCOMPARE(test.backend.reads, reads);
    test.page.show();
    test.backend.map["ALPHA"].amount = 5 * UNIT;
    test.backend.chain();
    QCOMPARE(test.text("detailAmount"), QString("5.000"));
}

void AssetDetailsTests::restrictedTest()
{
    TestPage test;
    test.page.showAsset("$ALPHA");
    QCOMPARE(test.text("detailKind"), QString("Restricted asset"));
    QCOMPARE(test.text("detailOwner"), QString("ALPHA!, not in this wallet"));
    QVERIFY(test.text("detailRestrictions").contains("Frozen for everyone"));
    QVERIFY(test.text("detailRestrictions").contains("#KYC&!#BANNED"));
    QVERIFY(!test.button("buttonOpen")->isEnabled()); // a transaction, not a file
    QVERIFY(test.button("buttonCopyHash")->isEnabled());

    test.backend.map["$ALPHA"].verifier = "true";
    test.backend.map["$ALPHA"].fFrozen = false;
    test.page.showAsset("$ALPHA");
    QVERIFY(test.text("detailRestrictions").contains("Any address"));
    QVERIFY(test.text("detailRestrictions").contains("Not frozen"));
}

void AssetDetailsTests::gatewayTest()
{
    TestPage test;
    QString text;
    QMessageBox::StandardButton defaultButton;
    AnswerBox(QMessageBox::No, &text, &defaultButton);
    test.button("buttonOpen")->click();
    QCOMPARE(defaultButton, QMessageBox::No);
    QVERIFY(text.contains("https://gateway.example/ipfs/" + IPFS_HASH));
    QVERIFY(text.contains("gateway.example learns"));
    QVERIFY(test.opened.isEmpty());

    AnswerBox(QMessageBox::Yes);
    test.button("buttonOpen")->click();
    QCOMPARE(test.opened, QList<QUrl>({QUrl("https://gateway.example/ipfs/" + IPFS_HASH)}));

    for (const QString& gateway : {"", "gateway", "file:///%s", "javascript:%s", "https://no-hash.example/"}) {
        test.backend.gateway = gateway;
        AnswerBox(QMessageBox::Ok, &text);
        test.button("buttonOpen")->click();
        QVERIFY(text.contains("not a web address"));
    }
    QCOMPARE(test.opened.size(), 1);
}

void AssetDetailsTests::holdersTest()
{
    TestPage test;
    AssetTableView* view = test.view("holderView");
    QCOMPARE(view->model()->rowCount(), 0);
    QVERIFY(test.button("buttonTagged")->isHidden());
    test.button("buttonHolders")->click();
    QCOMPARE(test.backend.calls, QStringList({"holders ALPHA"}));
    QVERIFY(!test.button("buttonHolders")->isEnabled());
    test.backend.finishHolders("ALPHA", {Holder("Rbob", 25 * UNIT), Holder("Ralice", 75 * UNIT)}, 2, 100 * UNIT);
    QCOMPARE(view->model()->index(0, 0).data().toString(), QString("Ralice"));
    QCOMPARE(view->model()->index(0, 1).data().toString(), QString("75.000"));
    QCOMPARE(view->model()->index(0, 2).data().toString(), QString("75.0000 %"));
    QVERIFY(test.text("holdersTitle").contains("Holders: 2"));
    test.button("buttonCopyHolders")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("Ralice,75.000\nRbob,25.000"));

    test.button("buttonHolders")->click();
    test.backend.finishHolders("ALPHA", {Holder("Ralice", 75 * UNIT)}, 30000, 100 * UNIT);
    QVERIFY(test.text("holdersTitle").contains("the first 1"));

    // Another asset was chosen meanwhile
    test.button("buttonHolders")->click();
    test.page.showAsset("#KYC");
    test.backend.finishHolders("ALPHA", {Holder("Ralice", 75 * UNIT)}, 1, 75 * UNIT);
    QCOMPARE(view->model()->rowCount(), 0);

    QVERIFY(!test.button("buttonTagged")->isHidden());
    test.button("buttonTagged")->click();
    test.backend.finishTagged("#KYC", {Holder("Rtagged", 0)}, 1);
    QVERIFY(test.text("holdersTitle").contains("Tagged addresses: 1"));
    test.button("buttonCopyHolders")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("Rtagged"));

    test.backend.fIndexed = false;
    test.page.showAsset("ALPHA");
    QVERIFY(!test.button("buttonHolders")->isEnabled());
    QVERIFY(!test.button("buttonSnapshot")->isEnabled());
    QVERIFY(view->shownEmptyText().contains("-assetindex"));
}

void AssetDetailsTests::historyTest()
{
    TestPage test;
    AssetTableView* view = test.view("historyView");
    QCOMPARE(view->model()->rowCount(), 2);
    QCOMPARE(view->model()->index(0, 1).data().toString(), QString("Assets Sent (unconfirmed)")); // the newest first
    QCOMPARE(view->model()->index(0, 2).data().toString(), QString("-2.000"));
    QCOMPARE(view->model()->index(1, 2).data().toString().remove(QChar(0x2009)), QString("1000.500"));
    QVERIFY(!test.button("buttonCopyTxid")->isEnabled());
    view->selectRow(1);
    test.button("buttonCopyTxid")->click();
    QCOMPARE(QApplication::clipboard()->text(), TXID);
}

void AssetDetailsTests::coinsTest()
{
    TestPage test;
    AssetTableView* view = test.view("coinView");
    QCOMPARE(view->model()->rowCount(), 2);
    QVERIFY(test.text("coinsTitle").contains("locked: 1"));
    QVERIFY(!test.button("buttonLock")->isEnabled());
    view->selectRow(1);
    QCOMPARE(view->model()->index(1, 1).data().toString(), QString("Locked"));
    QCOMPARE(test.button("buttonLock")->text(), QString("Unlock"));
    test.button("buttonLock")->click();
    QCOMPARE(view->model()->index(1, 1).data().toString(), QString("Available"));
    QCOMPARE(test.button("buttonLock")->text(), QString("Lock")); // still selected
    test.button("buttonLock")->click();
    QVERIFY(test.backend.coinList[1].fLocked);

    test.backend.coinList[0].fFrozen = true;
    test.page.showAsset("ALPHA");
    QCOMPARE(view->model()->index(0, 1).data().toString(), QString("Frozen"));
}

void AssetDetailsTests::statesTest()
{
    TestPage test;
    test.page.show();
    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, "not yet");
    test.backend.changed();
    QCOMPARE(test.page.banner()->text(), QString("not yet"));
    QVERIFY(test.text("detailName").isEmpty());
    QCOMPARE(test.view("coinView")->model()->rowCount(), 0);
    QVERIFY(!test.button("buttonShow")->isEnabled());
    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.changed();
    QCOMPARE(test.text("detailName"), QString("ALPHA")); // it is remembered

    AssetDetailsPage empty(Style().get());
    empty.showAsset("ALPHA");
    QVERIFY(empty.findChild<QLabel*>("detailName")->text().isEmpty());

    AssetDetailsDialog dialog(Style().get(), &test.backend);
    dialog.showAsset("#KYC");
    QVERIFY(dialog.isVisible());
    QCOMPARE(dialog.page()->findChild<QLabel*>("detailName")->text(), QString("#KYC"));
    // Enter in the name shows the asset, and doesn't close the window
    QComboBox* name = dialog.page()->findChild<QComboBox*>("nameBox");
    name->setEditText("ALPHA");
    QTest::keyClick(name->lineEdit(), Qt::Key_Return);
    QVERIFY(dialog.isVisible());
    QCOMPARE(dialog.page()->findChild<QLabel*>("detailName")->text(), QString("ALPHA"));
}

void AssetDetailsTests::accessibilityTest()
{
    TestPage test;
    for (QWidget* widget : test.page.findChildren<QWidget*>()) {
        if (!widget->objectName().startsWith("qt_") && widget->focusPolicy() != Qt::NoFocus && !widget->objectName().isEmpty()) {
            bool fNamed = !widget->accessibleName().isEmpty();
            if (QAbstractButton* button = qobject_cast<QAbstractButton*>(widget))
                fNamed |= !button->text().isEmpty();
            if (qobject_cast<QTabWidget*>(widget) || qobject_cast<QLabel*>(widget))
                fNamed = true;
            QVERIFY2(fNamed, qPrintable(widget->objectName() + " " + widget->metaObject()->className()));
        }
    }
    for (int tab = 0; tab < test.page.tabs()->count(); tab++) {
        QStringList keys = {QKeySequence::mnemonic(test.button("buttonShow")->text()).toString()};
        QStringList texts;
        for (int i = 0; i < test.page.tabs()->count(); i++)
            texts.append(test.page.tabs()->tabText(i));
        for (QAbstractButton* button : test.page.tabs()->widget(tab)->findChildren<QAbstractButton*>())
            texts.append(button->text());
        for (const QString& text : texts) {
            const QString key = QKeySequence::mnemonic(text).toString();
            QVERIFY2(key.isEmpty() || !keys.contains(key), qPrintable(text));
            keys.append(key);
        }
    }
}

void AssetDetailsTests::coreBackendTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    CAssetsDB* dbBefore = passetsdb;
    CAssetsCache* cacheBefore = passets;
    CLRUCache<std::string, CDatabasedAssetData>* dataBefore = passetsCache;
    CLRUCache<std::string, CDatabasedAssetData> dataCache(100); // a flush writes there where assets are active
    const bool fIndexBefore = fAssetIndex;
    {
        CoreAssetDetailsBackend backend;
        passetsdb = nullptr;
        QCOMPARE(backend.status().state, AssetFeatureStatus::Unavailable);

        std::unique_ptr<CAssetsDB> db(new CAssetsDB(1 << 20, true, true));
        std::unique_ptr<CAssetsCache> cache(new CAssetsCache());
        passetsdb = db.get();
        passets = cache.get();
        passetsCache = &dataCache;

        CNewAsset asset("CORE", 1234567 * COIN, 2, 1, 1, DecodeAssetData(IPFS_HASH.toStdString()));
        QVERIFY(passets->AddNewAsset(asset, "", 77, uint256()));
        AssetDetails details;
        QString error;
        QVERIFY(backend.details("CORE", details, error));
        QCOMPARE(details.kind, AssetDetails::Root);
        QCOMPARE(details.amount, (qint64)(1234567 * COIN));
        QCOMPARE(details.units, 2);
        QVERIFY(details.fReissuable);
        QCOMPARE(details.hash, IPFS_HASH);
        QCOMPARE(details.height, 77);
        QCOMPARE(details.ownerToken, QString("CORE!"));
        QVERIFY(!details.fOwner);
        QCOMPARE(details.balance, 0LL);

        QVERIFY(backend.details("CORE!", details, error));
        QCOMPARE(details.kind, AssetDetails::Owner);
        QCOMPARE(details.amount, (qint64)COIN);
        QCOMPARE(details.units, 0);
        QVERIFY(details.ownerToken.isEmpty());

        QVERIFY(!backend.details("OTHER", details, error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!backend.details("OTHER!", details, error));
        QVERIFY(!backend.details("no name", details, error));
        QVERIFY(backend.assets().isEmpty());
        QVERIFY(backend.history("CORE").isEmpty());
        QVERIFY(backend.coins("CORE").isEmpty());

        // Holders, as the index has them
        QVERIFY(db->WriteAssetAddressQuantity("IDX", "addressA", 5 * COIN));
        QVERIFY(db->WriteAssetAddressQuantity("IDX", "addressB", 7 * COIN));
        QVERIFY(db->WriteAssetAddressQuantity("IDX", "addressC", 0)); // left behind by a reorganisation
        QVERIFY(db->WriteAssetAddressQuantity("IDXTWO", "addressD", 9 * COIN));
        QSignalSpy holders(&backend, SIGNAL(holdersReady(QString,QList<HolderEntry>,int,qint64,QString)));
        fAssetIndex = false;
        QVERIFY(!backend.isIndexed());
        QVERIFY(backend.startHolders("IDX"));
        QVERIFY(holders.count() || holders.wait());
        QVERIFY(!holders.takeFirst().at(4).toString().isEmpty());
        fAssetIndex = true;
        QVERIFY(backend.startHolders("IDX"));
        QVERIFY(holders.count() || holders.wait());
        const QList<QVariant> result = holders.takeFirst();
        QCOMPARE(result.at(4).toString(), QString());
        QCOMPARE(result.at(2).toInt(), 2);
        QCOMPARE(result.at(3).toLongLong(), (qint64)(12 * COIN));

        std::vector<std::pair<std::string, CAmount> > vHolders;
        size_t nHolders;
        CAmount nTotal;
        QVERIFY(db->GetHolders("IDX", 1, vHolders, nHolders, nTotal));
        QCOMPARE(vHolders.size(), (size_t)1);
        QCOMPARE(nHolders, (size_t)2);
        QCOMPARE(nTotal, (CAmount)(12 * COIN));
    }
    passetsdb = dbBefore;
    passets = cacheBefore;
    passetsCache = dataBefore;
    fAssetIndex = fIndexBefore;
}

void AssetDetailsTests::screenshots()
{
    const QString dir = QString::fromLocal8Bit(qgetenv("ASSET_SCREENSHOTS"));
    if (dir.isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    QVERIFY(QDir().mkpath(dir));

    const QFont font = QApplication::font();
    for (bool fDark : {false, true}) {
        if (fDark)
            QApplication::setStyle(new DarkStyle);
        darkModeEnabled = fDark;
        for (bool fLarge : {false, true}) {
            QFont testFont("Open Sans");
            testFont.setPointSizeF(fLarge ? 16 : 10);
            QApplication::setFont(testFont);

            const QString prefix = QString("%1/%2-%3-details-").arg(dir, fDark ? "dark" : "light", fLarge ? "large" : "normal");
            TestPage test;
            AssetDetailsDialog dialog(Style().get(), &test.backend);
            dialog.showAsset("ALPHA");
            auto shot = [&dialog, &prefix](const QString& name) {
                QTest::qWait(50);
                QVERIFY(dialog.grab().save(prefix + name + ".png"));
            };
            shot("asset");
            QTimer::singleShot(50, qApp, [&prefix]() {
                for (QWidget* widget : QApplication::topLevelWidgets()) {
                    if (widget->objectName() == "openWithGateway") {
                        widget->grab().save(prefix + "gateway.png");
                        widget->close();
                    }
                }
            });
            dialog.page()->findChild<QPushButton*>("buttonOpen")->click();
            dialog.page()->showTab(1);
            dialog.page()->findChild<QPushButton*>("buttonHolders")->click();
            test.backend.finishHolders("ALPHA", {Holder("RHolderAddressNumber01xxxxxxxxxxxxx", 75 * UNIT), Holder("RHolderAddressNumber02xxxxxxxxxxxxx", 25 * UNIT)}, 2, 100 * UNIT);
            shot("holders");
            dialog.page()->showTab(2);
            shot("history");
            dialog.page()->showTab(3);
            dialog.page()->findChild<AssetTableView*>("coinView")->selectRow(1);
            shot("coins");
            dialog.showAsset("$ALPHA");
            shot("restricted");
            dialog.showAsset("NOTHING");
            shot("unknown");
        }
    }
    darkModeEnabled = false;
    qApp->setStyleSheet(QString());
    QApplication::setStyle("fusion");
    QApplication::setPalette(QApplication::style()->standardPalette());
    QApplication::setFont(font);
}
