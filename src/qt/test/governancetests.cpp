// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "governancetests.h"

#include "assettesthelpers.h"

#include "qt/coregovernancebackend.h"
#include "qt/governancepage.h"

#include <univalue.h>

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>

using namespace AssetTest;

namespace {

class FakeGovernance : public GovernanceBackend
{
public:
    AssetFeatureStatus currentStatus;
    FeeSplitSummary info;
    QList<FundProposalEntry> list;
    bool fWorking = false;
    bool fUnlock = true;
    QStringList calls;

    AssetFeatureStatus status() const override { return currentStatus; }
    FeeSplitSummary summary() const override { return info; }
    QList<FundProposalEntry> proposals() const override { return list; }
    bool checkAddress(const QString& address) const override { return address.startsWith("R") && address.size() == 34; }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startPropose(qint64 amount, const QString& payee, const QString& title, const QString& hash) override { return start(QString("propose %1 %2 %3 %4").arg(amount).arg(payee, title, hash)); }
    bool startVote(const QString& txid, const QString& choice) override { return start("vote " + txid + " " + choice); }
    bool startExecute(const QString& txid) override { return start("execute " + txid); }
    bool startDonate(const QString& target, qint64 amount) override { return start(QString("donate %1 %2").arg(target).arg(amount)); }
    bool isWorking() const override { return fWorking; }
    bool isWalletLocked() const override { return false; }
    std::shared_ptr<void> unlockWallet() override { return fUnlock ? std::make_shared<int>(1) : nullptr; }
    QString formatCoins(qint64 amount) const override { return QString::number(amount / 100000000.0, 'f', 2) + " COIN"; }
    QStringList vetoed;
    QStringList vetoes() const override { return vetoed; }
    bool setVeto(const QString& txid, bool fVeto, QString& error) override
    {
        calls << QString("veto %1 %2").arg(txid).arg(fVeto);
        if (txid == "fail") { error = "no"; return false; }
        vetoed.removeAll(txid);
        if (fVeto) vetoed << txid;
        return true;
    }
    bool feeSplit(qint64 fee, qint64& burn, qint64& pool, qint64& fund) const override
    {
        pool = fee * 30 / 100;
        fund = fee * 20 / 100;
        burn = fee - pool - fund;
        return true;
    }

    void update() { Q_EMIT statusChanged(); Q_EMIT changed(); }
    void finish(int action, const QString& result, const QString& error = QString()) { fWorking = false; Q_EMIT finished(action, result, error); }
};

FundProposalEntry Proposal(const QString& txid, const QString& title, const QString& status, qint64 amount, qint64 yes, qint64 no)
{
    FundProposalEntry e;
    e.txid = txid;
    e.title = title;
    e.status = status;
    e.amount = amount;
    e.payee = "RPayeeXXXXXXXXXXXXXXXXXXXXXXXXXXXX";
    e.documentHash = QString(64, 'a');
    e.height = 900;
    e.voteEnd = 900 + 10080;
    e.objectionEnd = e.voteEnd + 10080;
    e.executeEnd = e.objectionEnd + 43200;
    e.yes = yes;
    e.no = no;
    e.quorum = 1000 * UNIT;
    e.fQuorumMet = yes + no >= e.quorum;
    e.fPassed = status == "objection" || status == "payable" || status == "executed";
    e.vetoNeeded = 5040;
    e.executedHeight = status == "executed" ? 25000 : 0;
    return e;
}

struct TestPage : public Widgets
{
    FakeGovernance backend;
    GovernancePage page;

    TestPage() : Widgets(&page), page(style())
    {
        page.confirmDelay = 0;
        FeeSplitSummary& s = backend.info;
        s.fActive = true;
        s.height = 30000;
        s.poolBalance = 4500 * UNIT;
        s.nextPayout = 45 * UNIT / 100;
        s.poolPaid = 1200 * UNIT;
        s.fundBalance = 22000 * UNIT;
        s.cap = 2200 * UNIT;
        s.spent = 500 * UNIT;
        s.available = 1700 * UNIT;
        s.periodEnds = 43199;
        s.fees = 110000 * UNIT;
        s.burned = 55000 * UNIT;
        s.toPool = 33000 * UNIT;
        s.toFund = 22000 * UNIT;
        s.deposit = 100 * UNIT;
        s.open = 3;
        s.maxOpen = 32;
        s.voteBlocks = 10080;
        s.objectionBlocks = 10080;
        s.executeBlocks = 43200;
        s.quorumBps = 100;
        s.thresholdBps = 6000;
        backend.list << Proposal("aa01", "Electrum asset support", "voting", 800 * UNIT, 900 * UNIT, 100 * UNIT)
                     << Proposal("aa02", "Explorer hosting, one year", "payable", 1500 * UNIT, 5000 * UNIT, 800 * UNIT)
                     << Proposal("aa03", "Large audit", "payable", 3000 * UNIT, 9000 * UNIT, 100 * UNIT)
                     << Proposal("aa04", "Old grant", "executed", 400 * UNIT, 3000 * UNIT, 0)
                     << Proposal("aa05", "Too few votes", "rejected", 50 * UNIT, 10 * UNIT, 0);
        page.setBackend(&backend);
    }
};

} // namespace

void GovernanceTests::statesTest()
{
    TestPage test;
    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, "The fee split and the community fund are not active on this network yet.");
    test.backend.update();
    QVERIFY(test.page.banner()->text().contains("not active"));
    QVERIFY(!test.page.tabs()->isEnabled());
    QCOMPARE(test.view("proposalView")->model()->rowCount(), 0);
    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.update();
    QVERIFY(test.page.tabs()->isEnabled());
    QCOMPARE(test.view("proposalView")->model()->rowCount(), 3); // open ones
    QVERIFY(test.label("tileFund")->text().contains("22000.00 COIN"));
    QVERIFY(test.label("tileCap")->text().contains("Can still pay 1700.00 COIN"));
    QVERIFY(test.label("tilePool")->text().contains("Next block pays 0.45 COIN"));
    QVERIFY(test.label("tileTotals")->text().contains("Burned 55000.00 COIN (50%)"));
}

void GovernanceTests::proposalsTest()
{
    TestPage test;
    const QString texts = test.texts("proposalView");
    QVERIFY(texts.contains("Electrum asset support | 800.00000000 | Voting | 100% of quorum"));
    QVERIFY(texts.contains("Explorer hosting, one year | 1,500.00000000 | Passed, can be paid") || texts.contains("Explorer hosting, one year | 1500.00000000 | Passed, can be paid"));
    QVERIFY(!texts.contains("Old grant"));
    QVERIFY(test.choose("proposalFilter", ""));
    QCOMPARE(test.view("proposalView")->model()->rowCount(), 5);
    QVERIFY(test.choose("proposalFilter", "executed"));
    QCOMPARE(test.view("proposalView")->model()->rowCount(), 1);
    QVERIFY(test.texts("proposalView").contains("Old grant | 400.00000000 | Paid"));
    QVERIFY(test.select("proposalView", "aa04"));
    QVERIFY(test.label("proposalDetails")->text().contains("Paid at block"));
    QVERIFY(!test.button("buttonYes")->isEnabled());
    QVERIFY(!test.button("buttonExecute")->isEnabled());
    // The selection stays when the list is read again
    test.backend.update();
    QVERIFY(test.label("proposalDetails")->text().contains("Old grant"));
}

void GovernanceTests::voteTest()
{
    TestPage test;
    QVERIFY(test.select("proposalView", "aa01"));
    QVERIFY(test.button("buttonYes")->isEnabled());
    QVERIFY(test.button("buttonNo")->isEnabled());
    QVERIFY(test.button("buttonAbstain")->isEnabled());
    QVERIFY(!test.button("buttonExecute")->isEnabled());
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.button("buttonNo")->click();
    QCOMPARE(test.backend.calls, QStringList("vote aa01 no"));
    QVERIFY(text.contains("older than block 900"));
    QVERIFY(!test.button("buttonYes")->isEnabled()); // while it works
    test.backend.finish(GovernanceBackend::VOTE, QString("3 %1").arg(2500 * UNIT));
    QCOMPARE(test.label("proposalResult")->text(), QString("Voted with 2500.00 COIN in 3 transactions."));
    // Cancelled: nothing is sent
    answerBox(QMessageBox::Cancel);
    test.button("buttonYes")->click();
    QCOMPARE(test.backend.calls.size(), 1);
    // A locked wallet that stays locked: nothing is sent
    test.backend.fUnlock = false;
    test.button("buttonYes")->click();
    QCOMPARE(test.backend.calls.size(), 1);
}

void GovernanceTests::executeTest()
{
    TestPage test;
    QVERIFY(test.select("proposalView", "aa02"));
    QVERIFY(test.button("buttonExecute")->isEnabled());
    QVERIFY(!test.button("buttonYes")->isEnabled());
    // Over the cap: can't be paid in this period
    QVERIFY(test.select("proposalView", "aa03"));
    QVERIFY(!test.button("buttonExecute")->isEnabled());
    QVERIFY(test.button("buttonExecute")->toolTip().contains("1700.00 COIN"));
    QVERIFY(test.select("proposalView", "aa02"));
    answerBox(QMessageBox::Yes);
    test.button("buttonExecute")->click();
    QCOMPARE(test.backend.calls, QStringList("execute aa02"));
    // An error of the rules is shown
    QString text;
    answerBox(QMessageBox::Ok, &text);
    test.backend.finish(GovernanceBackend::EXECUTE, QString(), "The fund can't pay this much in this period.");
    QVERIFY(text.contains("can't pay this much"));
}

void GovernanceTests::vetoTest()
{
    // F-083: this node's miner can veto a proposal in its objection window (setfundveto); the page shows and sets it
    TestPage test;
    test.backend.list << Proposal("aa06", "Disputed grant", "objection", 700 * UNIT, 6000 * UNIT, 100 * UNIT);
    test.backend.update();
    QCheckBox* veto = test.page.findChild<QCheckBox*>("checkVeto");
    QVERIFY(veto);
    QVERIFY(test.select("proposalView", "aa06"));
    QVERIFY(veto->isVisible() || !test.page.isVisible());
    QVERIFY(veto->isEnabled());
    QVERIFY(!veto->isChecked());
    veto->click();
    QCOMPARE(test.backend.calls, QStringList("veto aa06 1"));
    QCOMPARE(test.backend.vetoed, QStringList("aa06"));
    test.backend.update();
    QVERIFY(test.select("proposalView", "aa06"));
    QVERIFY(veto->isChecked());
    QVERIFY(test.label("proposalDetails")->text().contains("this node vetoes it"));
    veto->click();
    QVERIFY(test.backend.vetoed.isEmpty());
    // Outside the objection window there is nothing to veto
    QVERIFY(test.select("proposalView", "aa01"));
    QVERIFY(!veto->isEnabled());
    QVERIFY(veto->toolTip().contains("objection window"));
}

void GovernanceTests::splitTest()
{
    // F-083: how an asset fee of a given size is split (getfeesplitamounts)
    TestPage test;
    test.page.showTab(GovernancePage::TAB_DONATE);
    QLineEdit* fee = test.page.findChild<QLineEdit*>("splitFee");
    QLabel* text = test.page.findChild<QLabel*>("splitText");
    QVERIFY(fee);
    QVERIFY(text);
    fee->setText("500");
    QVERIFY(text->text().contains("250.00 COIN"));
    QVERIFY(text->text().contains("150.00 COIN"));
    QVERIFY(text->text().contains("100.00 COIN"));
    fee->setText("abc");
    QVERIFY(text->text().contains("not a number"));
}

void GovernanceTests::proposeTest()
{
    TestPage test;
    test.page.showTab(GovernancePage::TAB_PROPOSE);
    QVERIFY(test.find<QLabel>("formText")->text().contains("100.00 COIN"));
    QVERIFY(!test.button("buttonPropose")->isEnabled());
    test.line("formAmount")->setText("250.5");
    test.line("formPayee")->setText("RPayeeXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
    test.line("formTitle")->setText("Café meetup");
    QVERIFY(test.label("formWarning")->text().contains("plain characters"));
    test.line("formTitle")->setText("Docs translation");
    test.line("formHash")->setText("abc");
    QVERIFY(test.label("formWarning")->text().contains("64 hex digits"));
    QVERIFY(!test.button("buttonPropose")->isEnabled());
    test.line("formHash")->setText(QString(64, 'B'));
    test.line("formPayee")->setText("nonsense");
    QVERIFY(test.label("formWarning")->text().contains("not an address"));
    test.line("formPayee")->setText("RPayeeXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
    QVERIFY(test.label("formWarning")->text().isEmpty());
    QVERIFY(test.button("buttonPropose")->isEnabled());
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.button("buttonPropose")->click();
    QVERIFY(text.contains("not returned"));
    QCOMPARE(test.backend.calls, QStringList(QString("propose %1 RPayeeXXXXXXXXXXXXXXXXXXXXXXXXXXXX Docs translation %2").arg(25050000000LL).arg(QString(64, 'b'))));
    test.backend.finish(GovernanceBackend::PROPOSE, "feed");
    QVERIFY(test.find<QLabel>("formText")->text().contains("Sent the proposal: feed"));
    QVERIFY(test.line("formTitle")->text().isEmpty());
    // As many open as allowed: no new one
    test.backend.info.open = 32;
    test.backend.update();
    test.line("formAmount")->setText("1");
    test.line("formPayee")->setText("RPayeeXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
    test.line("formTitle")->setText("x");
    test.line("formHash")->setText(QString(64, 'c'));
    QVERIFY(!test.button("buttonPropose")->isEnabled());
}

void GovernanceTests::donateTest()
{
    TestPage test;
    test.page.showTab(GovernancePage::TAB_DONATE);
    QVERIFY(!test.button("buttonDonate")->isEnabled());
    QVERIFY(test.choose("donateTarget", "pool"));
    QVERIFY(test.find<QLabel>("donateText")->text().contains("paid to miners"));
    test.line("donateAmount")->setText("12");
    answerBox(QMessageBox::Yes);
    test.button("buttonDonate")->click();
    QCOMPARE(test.backend.calls, QStringList(QString("donate pool %1").arg(12 * UNIT)));
    test.backend.finish(GovernanceBackend::DONATE, "d0d0");
    QVERIFY(test.find<QLabel>("donateText")->text().contains("d0d0"));
}

void GovernanceTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1100, 760);
    test.page.show();
    for (int tab = GovernancePage::TAB_PROPOSALS; tab <= GovernancePage::TAB_DONATE; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
}

void GovernanceTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 760);
        test.page.show();
        test.select("proposalView", "aa01");
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(GovernancePage::TAB_PROPOSE);
        test.line("formHash")->setText("abc");
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(GovernancePage::TAB_DONATE);
        QCOMPARE(contrastProblem(&test.page), QString());
    });
}

void GovernanceTests::coreTest()
{
    UniValue info;
    QVERIFY(info.read("{\"active\":true,\"height\":500,\"shares\":{\"burn\":50.0,\"pool\":30.0,\"fund\":20.0},"
                      "\"pool\":{\"balance\":135.0,\"next_payout\":13.5,\"release_blocks\":10,\"paid\":15.0,\"returned\":0},"
                      "\"fund\":{\"balance\":110.0,\"cap\":55.0,\"spent\":0,\"available\":55.0,\"period_ends\":549},"
                      "\"totals\":{\"fees\":500.0,\"burned\":250.0,\"to_pool\":150.0,\"to_fund\":100.0}}"));
    UniValue fund;
    QVERIFY(fund.read("{\"deposit\":10.0,\"open\":1,\"max_open\":4,\"vote_blocks\":20,\"objection_blocks\":10,\"execute_blocks\":30,\"quorum_bps\":100,\"threshold_bps\":6000}"));
    const FeeSplitSummary s = CoreGovernanceBackend::SummaryFromJSON(info, fund);
    QVERIFY(s.fActive);
    QCOMPARE(s.height, 500);
    QCOMPARE(s.poolBalance, 135 * UNIT);
    QCOMPARE(s.nextPayout, 1350000000LL);
    QCOMPARE(s.fundBalance, 110 * UNIT);
    QCOMPARE(s.available, 55 * UNIT);
    QCOMPARE(s.periodEnds, 549);
    QCOMPARE(s.burned, 250 * UNIT);
    QCOMPARE(s.fundShare, 20.0);
    QCOMPARE(s.deposit, 10 * UNIT);
    QCOMPARE(s.maxOpen, 4);
    QCOMPARE(s.thresholdBps, 6000);
    UniValue p;
    QVERIFY(p.read("{\"txid\":\"ab\",\"height\":502,\"amount\":60.0,\"payee\":\"Rx\",\"document_hash\":\"00ab\",\"title\":\"Test grant\",\"status\":\"payable\","
                   "\"vote_end\":522,\"objection_end\":532,\"execute_end\":562,\"yes\":1000.0,\"no\":500.0,\"abstain\":0,\"quorum\":75.0,\"quorum_met\":true,"
                   "\"passed\":true,\"vetoes\":0,\"veto_needed\":5,\"executed_height\":0}"));
    const FundProposalEntry e = CoreGovernanceBackend::ProposalFromJSON(p);
    QCOMPARE(e.title, QString("Test grant"));
    QCOMPARE(e.status, QString("payable"));
    QCOMPARE(e.amount, 60 * UNIT);
    QCOMPARE(e.cast(), 1500 * UNIT);
    QCOMPARE(e.objectionEnd, 532);
    QCOMPARE(e.vetoNeeded, 5);
    QVERIFY(e.fQuorumMet && e.fPassed);
    for (const char* code : {"bad-fund-cap", "bad-fund-execute", "bad-fund-too-many", "bad-fund-value", "bad-fund-ballot-window", "bad-fund-ballot-weight", "fund-proposal-in-mempool", "fund-execute-in-mempool", "bad-fund-payload"})
        QVERIFY2(CoreGovernanceBackend::reasonText(code) != code, code);
    QVERIFY(CoreGovernanceBackend::reasonText("bad-fund-cap: more").contains("cap"));
    QCOMPARE(CoreGovernanceBackend::reasonText("something else"), QString("something else"));
    for (const QString& status : {"voting", "objection", "payable", "executed", "rejected", "vetoed", "expired"})
        QVERIFY(GovernancePage::statusText(status) != status);
}

void GovernanceTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("governance", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1150, 780);
        test.page.show();
        test.select("proposalView", "aa01");
        shot(&test.page, prefix + "1-proposals");
        test.select("proposalView", "aa03");
        shot(&test.page, prefix + "2-over-cap");
        test.page.showTab(GovernancePage::TAB_PROPOSE);
        test.line("formAmount")->setText("800");
        test.line("formPayee")->setText("RPayeeXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
        test.line("formTitle")->setText("Electrum asset support");
        test.line("formHash")->setText(QString(64, 'a'));
        shot(&test.page, prefix + "3-propose");
        shotBox("confirmPropose", prefix + "4-confirm");
        test.button("buttonPropose")->click();
        test.page.showTab(GovernancePage::TAB_DONATE);
        shot(&test.page, prefix + "5-donate");
    });
}
