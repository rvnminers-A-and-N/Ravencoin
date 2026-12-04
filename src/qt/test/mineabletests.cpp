// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "mineabletests.h"

#include "assettesthelpers.h"

#include "qt/coremineablebackend.h"
#include "qt/mineablepage.h"

#include "chainparams.h"
#include "test/test_raven.h"

#include <QSignalSpy>

using namespace AssetTest;

namespace {

class FakeMineable : public MineableBackend
{
public:
    AssetFeatureStatus currentStatus;
    QList<MineableEntry> entryList;
    QList<MineableClaim> claimList;
    QStringList nameList;
    bool fWorking = false;
    bool fLocked = false;
    bool fUnlock = true;
    QStringList calls;
    MineableTerms lastTerms;
    std::weak_ptr<void> unlockHandle;

    AssetFeatureStatus status() const override { return currentStatus; }
    int height() const override { return 1000; }
    int claimLimit() const override { return 10; }
    int assetLimit() const override { return 16; }
    int minInterval() const override { return 1; }
    int maxInterval() const override { return 10080; }
    QList<MineableEntry> entries() const override { return entryList; }
    QList<MineableClaim> claims() const override { return claimList; }
    QStringList names() const override { return nameList; }
    bool checkHash(const QString& hash) const override { return hash.startsWith("Qm"); }
    QStringList requiredTokens(const QString& name) const override { return name == "&ALPHA" ? QStringList("ALPHA!") : QStringList({"ALPHA/SUB!", "ALPHA!"}); }
    bool testRun(const MineableTerms& terms, MineableTestRun& run, QString& error) const override
    {
        if (terms.total % terms.perPayout != 0) {
            error = "not a multiple";
            return false;
        }
        run.payouts = terms.total / terms.perPayout;
        run.cost = std::max<qint64>(run.payouts, 500) * UNIT;
        run.blocks = run.payouts * terms.interval;
        run.seconds = run.blocks * 60;
        run.toFund = run.payouts * terms.fundAmount;
        run.toMiners = terms.total - run.toFund;
        return true;
    }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startPrepare(const MineableTerms& terms) override { lastTerms = terms; return start("prepare"); }
    bool startRegister() override { return start("register"); }
    bool isWorking() const override { return fWorking; }
    bool isWalletLocked() const override { return fLocked; }
    std::shared_ptr<void> unlockWallet() override
    {
        if (!fUnlock)
            return nullptr;
        std::shared_ptr<void> handle = std::make_shared<int>(1);
        unlockHandle = handle;
        return handle;
    }
    QString formatCoins(qint64 amount) const override { return QString::number(amount / 100000000.0, 'f', 8) + " COIN"; }

    void changed() { Q_EMIT statusChanged(); }
    void finishPrepare(qint64 fee, const QString& error = QString()) { fWorking = false; Q_EMIT prepared(lastTerms, fee, error); }
    void finishRegister(const QString& error = QString()) { fWorking = false; Q_EMIT registered(lastTerms, "txid", error); }
};

MineableEntry Entry(const QString& name, qint64 matured, qint64 claimed, qint64 fund, bool fTokenHere)
{
    MineableEntry entry;
    entry.terms.name = name;
    entry.terms.total = 21000 * UNIT;
    entry.terms.perPayout = 100 * UNIT;
    entry.terms.interval = 60;
    entry.terms.units = 2;
    entry.terms.fundAmount = fund;
    entry.fundToken = name.mid(1) + "!";
    entry.fundAddress = "Rholder";
    entry.fTokenHere = fTokenHere;
    entry.startHeight = 100;
    entry.payouts = 210;
    entry.lastHeight = 100 + 210 * 60;
    entry.matured = matured;
    entry.claimed = claimed;
    entry.backlog = matured - claimed;
    entry.claimable = qMin<qint64>(entry.backlog, 10);
    entry.fComplete = claimed == entry.payouts;
    entry.nextHeight = entry.fComplete ? -1 : 1060;
    return entry;
}

struct TestPage : public Widgets
{
    FakeMineable backend;
    MineablePage page;

    TestPage() : Widgets(&page), page(style())
    {
        page.confirmDelay = 0;
        backend.entryList << Entry("&ALPHA", 40, 3, 5 * UNIT, true) << Entry("&BETA", 15, 15, 0, false) << Entry("&DONE", 210, 210, 5 * UNIT, true) << Entry("&SMALL", 8, 4, 5 * UNIT, false);
        MineableClaim claim;
        claim.name = "&ALPHA";
        claim.txid = "c1";
        claim.height = 990;
        claim.time = 1700000000;
        claim.payouts = 3;
        claim.mined = 285 * UNIT;
        claim.funded = 15 * UNIT;
        claim.units = 2;
        claim.blocksToMaturity = 90;
        backend.claimList << claim;
        claim.txid = "c2";
        claim.height = 800;
        claim.mined = 0;
        claim.blocksToMaturity = 0;
        backend.claimList << claim;
        backend.nameList << "&ALPHA" << "&ALPHA/SUB";
        page.setBackend(&backend);
    }
    void fill(const QString& total = "21000", const QString& payout = "100", const QString& fund = "5")
    {
        page.showTab(MineablePage::TAB_REGISTER);
        choose("formName", "&ALPHA/SUB");
        line("formTotal")->setText(total);
        line("formPayout")->setText(payout);
        find<QSpinBox>("formInterval")->setValue(60);
        find<QSpinBox>("formUnits")->setValue(2);
        line("formFund")->setText(fund);
    }
};

} // namespace

void MineableTests::initTestCase()
{
    qRegisterMetaType<MineableTerms>("MineableTerms");
}

void MineableTests::statesTest()
{
    TestPage test;
    QCOMPARE(test.view("scheduleView")->model()->rowCount(), 4);
    // The rules of the claims are told, with the limits of the core
    QVERIFY(test.label("scheduleHelp")->text().contains("don't expire"));
    QVERIFY(test.label("scheduleHelp")->text().contains("up to 10 payouts"));
    QVERIFY(test.label("scheduleHelp")->text().contains("up to 16 assets"));
    QVERIFY(test.label("claimHelp")->text().contains("up to 10 payouts"));

    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, "not active");
    test.backend.changed();
    QCOMPARE(test.page.banner()->text(), QString("not active"));
    QCOMPARE(test.view("scheduleView")->model()->rowCount(), 0);
    QVERIFY(!test.button("buttonRegister")->isEnabled());
    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.entryList.clear();
    test.backend.claimList.clear();
    test.backend.nameList.clear();
    test.backend.changed();
    QVERIFY(!test.view("scheduleView")->shownEmptyText().isEmpty());
    QVERIFY(!test.view("claimView")->shownEmptyText().isEmpty());
    QVERIFY(test.label("formText")->text().contains("no owner token"));
}

void MineableTests::schedulesTest()
{
    TestPage test;
    test.page.show();
    const QString texts = test.texts("scheduleView");
    QVERIFY(texts.contains("&ALPHA | Can be claimed | 1060 (in 60) | 37 | 300.00 of 21000.00 | 100.00"));
    QVERIFY(texts.contains("&BETA | Waiting | 1060 (in 60) | 0"));
    QVERIFY(texts.contains("&DONE | Complete | None | 0"));

    // A backlog that one block can't claim
    QVERIFY(test.select("scheduleView", "&ALPHA"));
    QString details = test.label("scheduleDetails")->text().remove(QChar(0x2009));
    QVERIFY(details.contains("can claim 10 of the 37 payouts in the backlog (1000.00)"));
    QVERIFY(details.contains("rolls over"));
    QVERIFY(details.contains("5.00 goes to whoever holds ALPHA! when it is claimed, now this wallet (Rholder)"));
    QVERIFY(test.label("scheduleWarning")->isVisible());
    QVERIFY(test.label("scheduleWarning")->text().contains("sell or send ALPHA!"));
    QVERIFY(test.label("scheduleWarning")->text().contains("37 payouts"));
    // One that it can
    QVERIFY(test.select("scheduleView", "&SMALL"));
    details = test.label("scheduleDetails")->text().remove(QChar(0x2009));
    QVERIFY(details.contains("the whole backlog: 4 payouts (400.00)"));
    QVERIFY(details.contains("now Rholder"));
    QVERIFY(!test.label("scheduleWarning")->isVisible()); // not this wallet's token
    QVERIFY(test.select("scheduleView", "&BETA"));
    QVERIFY(test.label("scheduleDetails")->text().contains("nothing to claim"));
    QVERIFY(test.label("scheduleDetails")->text().contains("Everything goes to the miners"));
    QVERIFY(test.select("scheduleView", "&DONE"));
    QVERIFY(test.label("scheduleDetails")->text().contains("Everything has been claimed"));
    QVERIFY(!test.label("scheduleWarning")->isVisible());

    QSignalSpy spy(&test.page, SIGNAL(assetDetailsRequested(QString)));
    test.button("buttonDetails")->click();
    QCOMPARE(spy.first().first().toString(), QString("&DONE"));
    test.line("scheduleText")->setText("small");
    QCOMPARE(test.view("scheduleView")->model()->rowCount(), 1);
}

void MineableTests::testRunTest()
{
    TestPage test;
    test.fill();
    const QString run = test.label("formRun")->text().remove(QChar(0x2009));
    for (const QString& part : {"500.00000000 COIN", "210, of 100.00 each", "12600 blocks, about 8.8 days", "21000.00", "19950.00", "1050.00"})
        QVERIFY2(run.contains(part), qPrintable(part + " not in " + run));
    QVERIFY(test.label("formWarning")->text().contains("whoever holds ALPHA/SUB!"));
    test.line("formFund")->clear();
    QVERIFY(test.label("formWarning")->text().isEmpty());

    for (const QStringList& bad : {QStringList({"", "100", "total"}), QStringList({"100", "", "payout"}), QStringList({"1.234", "100", "total"}), QStringList({"100", "x", "payout"}), QStringList({"100", "0", "payout"}), QStringList({"100", "7", "multiple"})}) {
        test.line("formTotal")->setText(bad[0]);
        test.line("formPayout")->setText(bad[1]);
        QVERIFY2(test.label("formText")->text().contains(bad[2]), qPrintable(bad.join(" ") + ": " + test.label("formText")->text()));
        QVERIFY(!test.button("buttonRegister")->isEnabled());
        QVERIFY(test.label("formRun")->text().contains("Fill in"));
    }
    test.fill();
    test.line("formHash")->setText("xx");
    QVERIFY(test.label("formText")->text().contains("IPFS"));

    QCOMPARE(MineablePage::durationText(3600 * 5), QString("5.0 hours"));
    QCOMPARE(MineablePage::durationText(86400 * 3), QString("3.0 days"));
    QCOMPARE(MineablePage::durationText(86400 * 365), QString("12.0 months"));
    QCOMPARE(MineablePage::durationText(qint64(86400) * 3650), QString("10.0 years"));
}

void MineableTests::registerTest()
{
    TestPage test;
    test.fill();
    test.backend.fUnlock = false;
    test.button("buttonRegister")->click();
    QVERIFY(test.backend.calls.isEmpty());
    test.backend.fUnlock = true;
    test.button("buttonRegister")->click();
    QCOMPARE(test.backend.lastTerms.name, QString("&ALPHA/SUB"));
    QCOMPARE(test.backend.lastTerms.total, 21000 * UNIT);
    QCOMPARE(test.backend.lastTerms.fundAmount, 5 * UNIT);
    QCOMPARE(test.backend.lastTerms.interval, 60);
    QString text;
    answerBox(QMessageBox::Cancel, &text);
    test.backend.finishPrepare(12345);
    for (const QString& part : {"&amp;ALPHA/SUB", "500.00000000 COIN", "0.00012345 COIN", "final", "only be registered once", "roll over", "up to 10", "ALPHA/SUB!, ALPHA!", "goes with it, the backlog included"})
        QVERIFY2(text.contains(part), qPrintable(part));
    QVERIFY(test.backend.unlockHandle.expired());
    QCOMPARE(test.backend.calls, QStringList("prepare"));

    test.button("buttonRegister")->click();
    answerBox(QMessageBox::Yes);
    test.backend.finishPrepare(12345);
    QCOMPARE(test.backend.calls.last(), QString("register"));
    test.backend.finishRegister();
    QVERIFY(test.label("formText")->text().contains("&ALPHA/SUB: txid"));
    QVERIFY(test.backend.unlockHandle.expired());

    // The form changes meanwhile; errors
    test.fill();
    test.button("buttonRegister")->click();
    test.line("formTotal")->setText("42000");
    test.backend.finishPrepare(1);
    QCOMPARE(test.backend.calls.last(), QString("prepare"));
    test.button("buttonRegister")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishPrepare(0, "no token");
    QVERIFY(text.contains("no token"));
    test.button("buttonRegister")->click();
    answerBox(QMessageBox::Yes);
    test.backend.finishPrepare(1);
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishRegister("refused");
    QVERIFY(text.contains("refused"));
    QCOMPARE(test.line("formTotal")->text(), QString("42000")); // can be tried again
}

void MineableTests::claimsTest()
{
    TestPage test;
    const QString texts = test.texts("claimView");
    QVERIFY(texts.startsWith("990 | ")); // the newest first
    QVERIFY(texts.contains("&ALPHA | 3 | 285.00 | 15.00 | Immature, 90 blocks to go"));
    QVERIFY(texts.contains("&ALPHA | 3 | - | 15.00 | Available"));
}

void MineableTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1000, 700);
    test.page.show();
    for (int tab = MineablePage::TAB_SCHEDULES; tab <= MineablePage::TAB_CLAIMS; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
}

void MineableTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 720);
        test.page.show();
        test.select("scheduleView", "&ALPHA");
        QVERIFY(test.label("scheduleWarning")->isVisible());
        QCOMPARE(contrastProblem(&test.page), QString());
        test.fill();
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(MineablePage::TAB_CLAIMS);
        QCOMPARE(contrastProblem(&test.page), QString());
    });
}

void MineableTests::coreTest()
{
    // The test run of the core, without a node
    SelectParams(CBaseChainParams::REGTEST);
    CoreMineableBackend backend;
    MineableTerms terms;
    terms.name = "&ALPHA";
    terms.total = 21000000 * UNIT;
    terms.perPayout = 1000 * UNIT;
    terms.interval = 60;
    terms.fundAmount = 50 * UNIT;
    MineableTestRun run;
    QString error;
    QVERIFY(backend.testRun(terms, run, error));
    QCOMPARE(run.payouts, (qint64)21000);
    QCOMPARE(run.cost, 21000 * UNIT);
    QCOMPARE(run.blocks, (qint64)1260000);
    QCOMPARE(run.toFund, 1050000 * UNIT);
    QCOMPARE(run.toMiners, 19950000 * UNIT);
    QCOMPARE(run.seconds, (qint64)1260000 * GetParams().GetConsensus().nPowTargetSpacing);
    terms.perPayout = 1000000 * UNIT;
    QVERIFY(backend.testRun(terms, run, error));
    QCOMPARE(run.cost, 500 * UNIT); // at least

    // Every reason in words
    auto reason = [&backend](MineableTerms changed) {
        MineableTestRun run;
        QString error;
        return backend.testRun(changed, run, error) ? QString() : error;
    };
    MineableTerms bad = terms;
    bad.perPayout = 11 * UNIT;
    QVERIFY(reason(bad).contains("multiple"));
    bad = terms;
    bad.fundAmount = bad.perPayout;
    QVERIFY(reason(bad).contains("less than the payout"));
    bad = terms;
    bad.interval = 10081;
    QVERIFY(reason(bad).contains("10080"));
    bad = terms;
    bad.name = "ALPHA";
    QVERIFY(reason(bad).contains("not a name"));
    bad = terms;
    bad.units = 9;
    QVERIFY(reason(bad).contains("decimals"));
    for (const char* code : {"bad-mineable-name", "bad-mineable-units", "bad-mineable-amounts", "bad-mineable-total-not-multiple-of-per-block", "bad-mineable-amount-units", "bad-mineable-fund-amount", "bad-mineable-interval", "bad-mineable-hash", "bad-mineable-already-exists"})
        QVERIFY2(CoreMineableBackend::reasonText(code) != code, code);
    QCOMPARE(CoreMineableBackend::reasonText("something else"), QString("something else"));

    QCOMPARE(backend.requiredTokens("&ALPHA"), QStringList("ALPHA!"));
    QCOMPARE(backend.requiredTokens("&ALPHA/SUB").first(), QString("ALPHA/SUB!")); // the one that gets the share
    QVERIFY(backend.requiredTokens("&ALPHA/SUB").contains("ALPHA!"));
    QVERIFY(backend.checkHash("QmZPGfJojdTzaqCWJu2m3krark38X1rqEHBo4SjeqHKB26"));
    QVERIFY(!backend.checkHash("QmZPG"));
    QCOMPARE(backend.claimLimit(), 10);
    QCOMPARE(backend.assetLimit(), 16);
}

void MineableTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("mineable", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1100, 720);
        test.page.show();
        test.select("scheduleView", "&ALPHA");
        shot(&test.page, prefix + "1-schedules");
        test.fill();
        shot(&test.page, prefix + "2-register");
        test.button("buttonRegister")->click();
        shotBox("confirmMineable", prefix + "3-confirm");
        test.backend.finishPrepare(1234567);
        test.page.showTab(MineablePage::TAB_CLAIMS);
        shot(&test.page, prefix + "4-claims");
    });
}
