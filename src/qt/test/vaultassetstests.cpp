// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "vaultassetstests.h"

#include "assettesthelpers.h"

#include "qt/corevaultassetsbackend.h"
#include "qt/vaultassetspage.h"

#include <univalue.h>

#include <QCheckBox>
#include <QMessageBox>
#include <QSignalSpy>
#include <QSpinBox>

using namespace AssetTest;

namespace {

class FakeVaults : public VaultAssetsBackend
{
public:
    AssetFeatureStatus currentStatus;
    QList<VaultAssetEntry> entryList;
    QStringList names;
    QList<VaultAssetSource> sourceList;
    bool fWorking = false;
    bool fUnlock = true;
    QList<VaultAssetRequest> requests;

    AssetFeatureStatus status() const override { return currentStatus; }
    int height() const override { return 1000; }
    QList<VaultAssetEntry> entries() const override { return entryList; }
    QStringList issuableNames() const override { return names; }
    QList<VaultAssetSource> sources() const override { return sourceList; }
    bool schedule(const QString& name, int periods, QList<VaultAssetPeriod>& rows, QString& error) const override
    {
        for (int i = 1; i <= periods; i++) {
            VaultAssetPeriod p;
            p.period = i;
            p.height = 1000 + i * 1440;
            p.change = UNIT;
            p.fund = (500 + i) * UNIT;
            p.reserve = (20 - i) * UNIT;
            p.faceValue = (500 + i) * UNIT / 1000;
            rows.append(p);
        }
        return true;
    }
    bool checkHash(const QString& hash) const override { return hash.startsWith("Qm"); }
    bool checkAddress(const QString& address) const override { return address.startsWith("m") || address.startsWith("n"); }
    QString actionHash(const VaultAssetRequest& request, QString& error) const override { return "ab" + request.actionType; }
    bool startSend(const VaultAssetRequest& request) override
    {
        if (fWorking)
            return false;
        requests << request;
        return fWorking = true;
    }
    bool isWorking() const override { return fWorking; }
    bool isWalletLocked() const override { return false; }
    std::shared_ptr<void> unlockWallet() override { return fUnlock ? std::make_shared<int>(1) : nullptr; }
    QString formatCoins(qint64 amount) const override { return QString::number(amount / 100000000.0, 'f', 8) + " COIN"; }
    QString formatUnits(qint64 amount, int units) const override { return QString::number(amount / 100000000.0, 'f', units); }

    void changed() { Q_EMIT statusChanged(); }
    void finish(const QString& error = QString()) { fWorking = false; Q_EMIT sent(requests.last(), error.isEmpty() ? "txid" : QString(), QString(), error); }
    void needSignatures() { fWorking = false; Q_EMIT signaturesNeeded(requests.last(), "cHNidP8BAA==", QStringList() << "KEYA!" << "KEYB!", QString()); }
};

VaultAssetEntry Vault(const QString& name, const QString& kind, bool fOwner)
{
    VaultAssetEntry e;
    e.name = name;
    e.ownerToken = name.mid(1) + "!";
    e.total = 1000 * UNIT;
    e.circulating = 990 * UNIT;
    e.melted = 10 * UNIT;
    e.units = 8;
    e.fund = 495 * UNIT;
    e.reserve = kind == "interest" ? 20 * UNIT : 0;
    e.faceValue = UNIT / 2;
    e.fRemintable = true;
    e.kind = kind;
    e.period = 1440;
    e.rate = kind == "interest" ? 10000000 : kind == "demurrage" ? -5000000 : 0;
    e.interestAddress = kind == "none" ? QString() : "mInterest";
    e.nextBoundary = 2440;
    e.nextChange = kind == "interest" ? 495 * UNIT / 100 : kind == "demurrage" ? -(495 * UNIT / 200) : 0;
    e.quorumMin = 5000;
    e.thresholdMin = 5001;
    e.held = 100 * UNIT;
    e.fOwner = fOwner;
    return e;
}

struct TestPage : public Widgets {
    FakeVaults backend;
    VaultAssetsPage page;
    TestPage() : Widgets(&page), page(style())
    {
        backend.entryList << Vault("^ACME", "interest", true) << Vault("^RUST", "demurrage", false) << Vault("^PLAIN", "none", true);
        VaultAssetEntry voted = Vault("^DAO", "none", true);
        voted.fZeroRemintByVote = true;
        voted.fProposal = true;
        voted.proposal.txid = QString(64, 'c');
        voted.proposal.state = "voting";
        voted.proposal.snapshotHeight = 900;
        voted.proposal.votingStarts = 960;
        voted.proposal.endHeight = 1100;
        voted.proposal.quorum = 5000;
        voted.proposal.threshold = 6000;
        voted.proposal.yes = 600 * UNIT;
        voted.proposal.no = 300 * UNIT;
        voted.proposal.eligible = 990 * UNIT;
        voted.proposal.fPassed = true;
        backend.entryList << voted;
        backend.names << "^NEW" << "^NEW/SUB";
        VaultAssetSource council;
        council.address = "rCouncil";
        council.required = 2;
        council.names << "KEYA!" << "KEYB!";
        council.held << "KEYA!";
        council.coins = 20 * UNIT;
        council.units["^ACME"] = 60 * UNIT;
        council.units["^DAO"] = 50 * UNIT;
        VaultAssetSource alone;
        alone.address = "rAlone";
        alone.required = 1;
        alone.names << "KEYA!";
        alone.held << "KEYA!";
        alone.units["^PLAIN"] = 3 * UNIT;
        VaultAssetSource empty; // a token's own address with nothing at it: not offered
        empty.address = "rEmpty";
        empty.required = 1;
        empty.names << "ACME!";
        backend.sourceList << council << alone << empty;
        page.setConfirmDelay(0);
        page.setAutoConfirm(QMessageBox::Yes);
        page.setBackend(&backend);
    }
};

} // namespace

void VaultAssetsTests::initTestCase()
{
    qRegisterMetaType<VaultAssetRequest>("VaultAssetRequest");
}

void VaultAssetsTests::statesTest()
{
    TestPage test;
    QCOMPARE(test.view("vaultAssetView")->model()->rowCount(), 4);
    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, "not active");
    test.backend.changed();
    QCOMPARE(test.page.banner()->text(), QString("not active"));
    QCOMPARE(test.view("vaultAssetView")->model()->rowCount(), 0);
    QVERIFY(!test.button("vaultIssueButton")->isEnabled());
    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.entryList.clear();
    test.backend.names.clear();
    test.backend.changed();
    QVERIFY(test.view("vaultAssetView")->shownEmptyText().contains("No vault asset exists"));
    QVERIFY(test.label("vaultIssueSummary")->text().contains("no owner token"));
}

void VaultAssetsTests::detailsTest()
{
    TestPage test;
    QVERIFY(test.select("vaultAssetView", "^ACME"));
    const QString details = test.label("vaultAssetDetails")->text();
    QVERIFY(details.contains("990.00000000 units circulate"));
    QVERIFY(details.contains("Interest"));
    QVERIFY(details.contains("reserve"));
    QCOMPARE(test.view("vaultAssetSchedule")->model()->rowCount(), 12);
    // Owner buttons: unmelt (melted units, no vote needed), remint; withdraw locked while interest is paid
    QVERIFY(test.button("vaultAssetMelt")->isEnabled());
    QVERIFY(test.button("vaultAssetUnmelt")->isEnabled());
    QVERIFY(test.button("vaultAssetRemint")->isEnabled());
    QVERIFY(!test.button("vaultAssetWithdraw")->isEnabled());
    QVERIFY(test.select("vaultAssetView", "^RUST"));
    QVERIFY(test.label("vaultAssetWarning")->text().contains("face value shrinks"));
    QVERIFY(!test.button("vaultAssetUnmelt")->isEnabled()); // not the owner
    QVERIFY(test.select("vaultAssetView", "^PLAIN"));
    QVERIFY(test.view("vaultAssetSchedule")->shownEmptyText().contains("no interest"));
    // An empty reserve with interest is warned about
    test.backend.entryList[0].reserve = 0;
    test.backend.changed();
    QVERIFY(test.select("vaultAssetView", "^ACME"));
    QVERIFY(test.label("vaultAssetWarning")->text().contains("reserve is empty"));
    // One operation at a time: while one is in the mempool the vault's operations wait, with the reason
    test.backend.entryList[0].pendingTxid = QString(64, 'e');
    test.backend.changed();
    QVERIFY(test.select("vaultAssetView", "^ACME"));
    QVERIFY(test.label("vaultAssetWarning")->text().contains("waiting to be mined"));
    QVERIFY(test.label("vaultAssetWarning")->text().contains("one at a time"));
    for (const char* name : {"vaultAssetMelt", "vaultAssetTopUp", "vaultAssetReserve", "vaultAssetUnmelt", "vaultAssetRemint"})
        QVERIFY(!test.button(name)->isEnabled());
    QVERIFY(test.button("vaultAssetDetailsButton")->isEnabled());
}

void VaultAssetsTests::actionsTest()
{
    TestPage test;
    QVERIFY(test.select("vaultAssetView", "^ACME"));
    test.line("vaultAssetAmount")->setText("2");
    test.button("vaultAssetMelt")->click();
    QCOMPARE(test.backend.requests.size(), 1);
    QCOMPARE((int)test.backend.requests[0].op, (int)VaultAssetRequest::Melt);
    QCOMPARE(test.backend.requests[0].amount, 2 * UNIT);
    QVERIFY(test.page.lastQuestion().contains("Melt"));
    QVERIFY(test.page.lastQuestion().contains("1.00000000 COIN")); // 2 of 990 units of a 495 coin fund
    QVERIFY(!test.button("vaultAssetTopUp")->isEnabled()); // one at a time
    test.backend.finish();
    QVERIFY(test.label("vaultAssetResult")->text().contains("txid"));
    for (auto op : {VaultAssetRequest::TopUp, VaultAssetRequest::Reserve, VaultAssetRequest::Unmelt, VaultAssetRequest::Remint}) {
        test.line("vaultAssetAmount")->setText("3");
        const char* name = op == VaultAssetRequest::TopUp ? "vaultAssetTopUp" : op == VaultAssetRequest::Reserve ? "vaultAssetReserve" :
                           op == VaultAssetRequest::Unmelt ? "vaultAssetUnmelt" : "vaultAssetRemint";
        test.button(name)->click();
        QCOMPARE((int)test.backend.requests.last().op, (int)op);
        QCOMPARE(test.backend.requests.last().amount, 3 * UNIT);
        test.backend.finish();
    }
    QVERIFY(test.page.lastQuestion().contains("100 coins")); // remint burns
    // Refused and failed
    test.page.setAutoConfirm(QMessageBox::No);
    test.line("vaultAssetAmount")->setText("1");
    const int before = test.backend.requests.size();
    test.button("vaultAssetMelt")->click();
    QCOMPARE(test.backend.requests.size(), before);
    test.page.setAutoConfirm(QMessageBox::Yes);
    test.button("vaultAssetMelt")->click();
    test.backend.finish("bad-vault-payout");
    QVERIFY(test.label("vaultAssetResult")->text().contains("bad-vault-payout"));
    // Bad address is refused before asking
    test.line("vaultAssetAddress")->setText("xyz");
    test.button("vaultAssetMelt")->click();
    QVERIFY(test.label("vaultAssetResult")->text().contains("not valid"));
}

void VaultAssetsTests::issueTest()
{
    TestPage test;
    test.page.showTab(VaultAssetsPage::TabIssue);
    QCOMPARE(test.combo("vaultIssueName")->count(), 2);
    QVERIFY(!test.button("vaultIssueButton")->isEnabled());
    test.line("vaultIssueQty")->setText("1000");
    test.line("vaultIssueFund")->setText("500");
    QVERIFY(test.button("vaultIssueButton")->isEnabled());
    QVERIFY(test.label("vaultIssueSummary")->text().contains("0.50000000 COIN"));
    // Interest needs a rate and an interest address
    QVERIFY(test.choose("vaultIssueKind", "interest"));
    QVERIFY(!test.button("vaultIssueButton")->isEnabled());
    test.line("vaultIssueRate")->setText("0.01");
    QVERIFY(test.label("vaultIssueSummary")->text().contains("interest address"));
    test.line("vaultIssueInterestAddress")->setText("mInterest");
    QVERIFY(test.button("vaultIssueButton")->isEnabled());
    test.line("vaultIssueRate")->setText("11");
    QVERIFY(!test.button("vaultIssueButton")->isEnabled());
    test.line("vaultIssueRate")->setText("0.01");
    test.box("vaultIssueZeroRemint")->setChecked(true);
    QVERIFY(test.label("vaultIssueWarning")->text().contains("zero value"));
    test.button("vaultIssueButton")->click();
    const VaultAssetRequest& r = test.backend.requests.last();
    QCOMPARE((int)r.op, (int)VaultAssetRequest::Issue);
    QCOMPARE(r.name, QString("^NEW"));
    QCOMPARE(r.amount, 1000 * UNIT);
    QCOMPARE(r.fund, 500 * UNIT);
    QCOMPARE(r.rate, (qint64)100000);   // 0.01% = 100000 parts per 10^9
    QCOMPARE(r.interestAddress, QString("mInterest"));
    QVERIFY(r.fZeroRemintByVote);
    QVERIFY(test.page.lastQuestion().contains("legal"));
    // Demurrage: negative
    test.backend.finish();
    test.line("vaultIssueQty")->setText("10");
    test.line("vaultIssueFund")->setText("10");
    QVERIFY(test.choose("vaultIssueKind", "demurrage"));
    test.button("vaultIssueButton")->click();
    QCOMPARE(test.backend.requests.last().rate, (qint64)-100000);
}

// The owner-approved defaults (spec section 16) as the forms offer them
void VaultAssetsTests::decisionsTest()
{
    TestPage test;
    test.page.showTab(VaultAssetsPage::TabIssue);
    QSpinBox* period = test.page.findChild<QSpinBox*>("vaultIssuePeriod");
    QSpinBox* quorum = test.page.findChild<QSpinBox*>("vaultIssueQuorum");
    QSpinBox* threshold = test.page.findChild<QSpinBox*>("vaultIssueThreshold");
    QSpinBox* votePeriod = test.page.findChild<QSpinBox*>("vaultVotePeriod");
    QVERIFY(period && quorum && threshold && votePeriod);
    QCOMPARE(period->minimum(), 60);                // VD-5
    QCOMPARE(period->maximum(), 525600);
    QCOMPARE(votePeriod->minimum(), 60);
    QCOMPARE(votePeriod->maximum(), 525600);
    QCOMPARE(quorum->value(), 5000);                // VD-7
    QCOMPARE(threshold->value(), 5001);
    QCOMPARE(threshold->minimum(), 5001);
    test.line("vaultIssueQty")->setText("10");      // VD-6: at most 10% per period
    test.line("vaultIssueFund")->setText("10");
    QVERIFY(test.choose("vaultIssueKind", "interest"));
    test.line("vaultIssueInterestAddress")->setText("mInterest");
    test.line("vaultIssueRate")->setText("10");
    QVERIFY(test.button("vaultIssueButton")->isEnabled());
    test.line("vaultIssueRate")->setText("10.0000001");
    QVERIFY(!test.button("vaultIssueButton")->isEnabled());
    QVERIFY(test.label("vaultIssueSummary")->text().contains("between 0 and 10"));
}

void VaultAssetsTests::votesTest()
{
    TestPage test;
    QVERIFY(test.select("vaultAssetView", "^DAO"));
    test.page.showTab(VaultAssetsPage::TabVotes);
    QVERIFY(test.label("vaultVoteDetails")->text().contains("voting in blocks 960 to 1100"));
    QVERIFY(test.label("vaultVoteDetails")->text().contains("passes"));
    QVERIFY(test.button("vaultVoteYes")->isEnabled());
    QVERIFY(!test.button("vaultVoteExecute")->isEnabled());
    QVERIFY(!test.button("vaultVotePropose")->isEnabled()); // open until 1100
    QVERIFY(test.label("vaultVoteWarning")->text().contains("open until"));
    test.button("vaultVoteNo")->click();
    QCOMPARE(test.backend.requests.last().choice, QString("no"));
    QCOMPARE(test.backend.requests.last().proposal, QString(64, 'c'));
    test.backend.finish();
    // After the end: executable
    test.backend.entryList[3].proposal.endHeight = 999;
    test.backend.entryList[3].proposal.fExecutable = true;
    test.backend.changed();
    QVERIFY(test.select("vaultAssetView", "^DAO"));
    QVERIFY(!test.button("vaultVoteYes")->isEnabled());
    QVERIFY(test.button("vaultVoteExecute")->isEnabled());
    QVERIFY(test.choose("vaultVoteAction", "zero_remint"));
    test.line("vaultVoteAmount")->setText("10");
    test.button("vaultVoteExecute")->click();
    QCOMPARE((int)test.backend.requests.last().op, (int)VaultAssetRequest::Execute);
    QCOMPARE(test.backend.requests.last().actionAmount, 10 * UNIT);
    test.backend.finish();
    // A new proposal: the hash is shown; terms need the right
    QVERIFY(test.button("vaultVotePropose")->isEnabled());
    QVERIFY(test.label("vaultVoteHash")->text().contains("abzero_remint"));
    QVERIFY(test.choose("vaultVoteAction", "terms"));
    QVERIFY(test.label("vaultVoteWarning")->text().contains("doesn't let holders change"));
    QVERIFY(test.choose("vaultVoteAction", "zero_remint"));
    test.button("vaultVotePropose")->click();
    QCOMPARE((int)test.backend.requests.last().op, (int)VaultAssetRequest::Propose);
    // Not the owner: no proposal
    QVERIFY(test.select("vaultAssetView", "^RUST"));
    QVERIFY(test.label("vaultVoteWarning")->text().contains("owner token"));
}

void VaultAssetsTests::fromAddressTest()
{
    TestPage test;
    QVERIFY(test.select("vaultAssetView", "^ACME"));
    QCOMPARE(test.combo("vaultAssetFrom")->count(), 3);
    QVERIFY(!test.choose("vaultAssetFrom", "rEmpty"));
    QVERIFY(!test.line("vaultAssetRoots")->isEnabled());
    // A 2-of-2 address of which this wallet holds one token: the other one's place is needed
    QVERIFY(test.choose("vaultAssetFrom", "rCouncil"));
    QVERIFY(test.line("vaultAssetRoots")->isEnabled());
    QVERIFY(test.label("vaultAssetFromNote")->text().contains("holders of KEYB! sign"));
    QVERIFY(test.button("vaultAssetMelt")->isEnabled());
    QVERIFY(test.button("vaultAssetTopUp")->isEnabled());
    for (const char* name : {"vaultAssetReserve", "vaultAssetUnmelt", "vaultAssetRemint", "vaultAssetWithdraw"})
        QVERIFY(!test.button(name)->isEnabled()); // the owner's operations stay with the wallet
    test.line("vaultAssetAmount")->setText("5");
    test.button("vaultAssetMelt")->click();
    QVERIFY(test.label("vaultAssetResult")->text().contains("have to sign"));
    test.line("vaultAssetRoots")->setText("KEYC! " + QString(64, 'a') + ":1");
    test.button("vaultAssetMelt")->click();
    QVERIFY(test.label("vaultAssetResult")->text().contains("not a token"));
    QVERIFY(test.backend.requests.isEmpty());
    test.line("vaultAssetRoots")->setText("KEYB! " + QString(64, 'a') + ":1");
    test.button("vaultAssetMelt")->click();
    QCOMPARE(test.backend.requests.size(), 1);
    QCOMPARE(test.backend.requests[0].from, QString("rCouncil"));
    QCOMPARE(test.backend.requests[0].roots.value("KEYB!"), QString(64, 'a') + ":1");
    QVERIFY(test.page.lastQuestion().contains("rCouncil"));
    QVERIFY(test.page.lastQuestion().contains("PSBT"));
    QVERIFY(test.page.lastQuestion().contains("It receives about"));
    test.backend.needSignatures();
    QCOMPARE(test.page.lastPsbt(), QString("cHNidP8BAA=="));
    QVERIFY(test.label("vaultAssetResult")->text().contains("waiting for the other holders"));
    // This wallet's tokens are enough: no box, sent at once
    QVERIFY(test.choose("vaultAssetFrom", "rAlone"));
    QVERIFY(!test.line("vaultAssetRoots")->isEnabled());
    QVERIFY(!test.button("vaultAssetMelt")->isEnabled()); // no units there
    QVERIFY(!test.button("vaultAssetTopUp")->isEnabled()); // no coins there
    QVERIFY(test.label("vaultAssetFromNote")->text().contains("enough to send it at once"));

    // Votes with the token-controlled address
    QVERIFY(test.select("vaultAssetView", "^DAO"));
    test.page.showTab(VaultAssetsPage::TabVotes);
    QVERIFY(test.choose("vaultVoteFrom", "rCouncil"));
    QVERIFY(test.button("vaultVoteYes")->isEnabled());
    test.line("vaultVoteRoots")->setText("KEYB! " + QString(64, 'b') + ":0");
    test.button("vaultVoteYes")->click();
    QCOMPARE(test.backend.requests.last().from, QString("rCouncil"));
    QCOMPARE((int)test.backend.requests.last().op, (int)VaultAssetRequest::Vote);
    QVERIFY(test.page.lastQuestion().contains("token-controlled address weighs"));
    test.backend.finish();
    QVERIFY(test.choose("vaultVoteFrom", "rAlone"));
    QVERIFY(!test.button("vaultVoteYes")->isEnabled()); // neither units nor coins
}

void VaultAssetsTests::coreCallsTest()
{
    // The page's requests become the RPC calls of the contract
    VaultAssetRequest r;
    r.name = "^ACME";
    std::string method;
    UniValue params;
    QString error;
    r.op = VaultAssetRequest::Issue;
    r.amount = 1000 * UNIT;
    r.fund = 500 * UNIT;
    r.rate = -5000000;
    r.fixed = -UNIT;
    r.interestAddress = "mInterest";
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(method), QString("issuevault"));
    QCOMPARE(QString::fromStdString(params[2].getValStr()), QString("500.00000000"));
    QCOMPARE(QString::fromStdString(params[3]["fixed"].getValStr()), QString("-1.00000000"));
    QCOMPARE(params[3]["rate"].get_int64(), (int64_t)-5000000);
    QVERIFY(params[3]["remintable"].isBool()); // the RPC refuses a number for a flag
    r.op = VaultAssetRequest::Melt;
    r.amount = 2 * UNIT;
    r.coins = UNIT;
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(method), QString("meltvault"));
    QCOMPARE(QString::fromStdString(params[3]["payout"].getValStr()), QString("1.00000000"));
    QVERIFY(!params[3].exists("from_address"));
    r.from = "rCouncil";
    r.roots["KEYB!"] = QString(64, 'a') + ":3";
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(params[3]["from_address"].get_str()), QString("rCouncil"));
    QCOMPARE(params[3]["roots"]["KEYB!"]["vout"].get_int(), 3);
    r.op = VaultAssetRequest::TopUp;
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(method), QString("topupvault"));
    QCOMPARE(QString::fromStdString(params[2]["from_address"].get_str()), QString("rCouncil"));
    r.op = VaultAssetRequest::Reserve;
    QVERIFY(!CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QVERIFY(error.contains("Only melt, top-up and votes"));
    r.from.clear();
    r.roots.clear();
    r.op = VaultAssetRequest::Execute;
    r.actionType = "terms";
    r.period = 120;
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(params[1]["type"].get_str()), QString("terms"));
    QCOMPARE(params[1]["period"].get_int(), 120);
    r.op = VaultAssetRequest::Vote;
    r.proposal = "ff";
    r.choice = "abstain";
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(method), QString("votevault"));
    QCOMPARE((int)params.size(), 2);
    r.from = "rCouncil";
    QVERIFY(CoreVaultAssetsBackend::RequestToCall(r, method, params, error));
    QCOMPARE(QString::fromStdString(params[2]["from_address"].get_str()), QString("rCouncil"));
    QVERIFY(CoreVaultAssetsBackend::reasonText("bad-vault-reserve-locked").contains("holder vote"));
}

void VaultAssetsTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1100, 760);
    test.page.show();
    QVERIFY(test.select("vaultAssetView", "^ACME"));
    for (int tab = VaultAssetsPage::TabVaults; tab <= VaultAssetsPage::TabVotes; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
}

void VaultAssetsTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 760);
        test.page.show();
        QVERIFY(test.select("vaultAssetView", "^RUST"));
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(VaultAssetsPage::TabIssue);
        test.box("vaultIssueZeroRemint")->setChecked(true);
        QCOMPARE(contrastProblem(&test.page), QString());
    });
}

void VaultAssetsTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("vault-assets", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1100, 760);
        test.page.show();
        test.select("vaultAssetView", "^ACME");
        shot(&test.page, prefix + "1-vaults");
        test.page.showTab(VaultAssetsPage::TabIssue);
        test.line("vaultIssueQty")->setText("1000");
        test.line("vaultIssueFund")->setText("500");
        test.choose("vaultIssueKind", "interest");
        test.line("vaultIssueRate")->setText("0.01");
        test.line("vaultIssueInterestAddress")->setText("mInterest");
        shot(&test.page, prefix + "2-issue");
        test.page.showTab(VaultAssetsPage::TabVaults);
        test.select("vaultAssetView", "^DAO");
        test.page.showTab(VaultAssetsPage::TabVotes);
        shot(&test.page, prefix + "3-votes");
        test.choose("vaultVoteFrom", "rCouncil");
        test.line("vaultVoteRoots")->setText("KEYB! " + QString(64, 'b') + ":0");
        shot(&test.page, prefix + "4-vote-from-address");
        test.page.showTab(VaultAssetsPage::TabVaults);
        test.select("vaultAssetView", "^ACME");
        test.choose("vaultAssetFrom", "rCouncil");
        test.line("vaultAssetAmount")->setText("5");
        shot(&test.page, prefix + "5-melt-from-address");
    });
}
