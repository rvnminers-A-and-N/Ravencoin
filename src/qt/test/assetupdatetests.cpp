// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetupdatetests.h"

#include "assettesthelpers.h"

#include "qt/assetrightsfields.h"
#include "qt/assettollfields.h"
#include "qt/assetupdatepage.h"
#include "qt/assetupgrade.h"
#include "qt/coreassetupdatebackend.h"
#include "qt/manageassetspage.h"
#include "qt/mineablepage.h"
#include "qt/tokenwarnings.h"

#include "assets/assets.h"
#include "assets/assetsv2.h"
#include "assets/tolls.h"
#include "chainparams.h"
#include "test/test_raven.h"

#include <algorithm>

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace AssetTest;

static const QString HASH = "QmZPGfJojdTzaqCWJu2m3krark38X1rqEHBo4SjeqHKB26";
static const QString HASH2 = "QmVUXZ1UiwGVuKMPuBagveHexGiRRTQLN8JDrBKauECSFQ";

namespace {

class FakeUpdate : public AssetUpdateBackend
{
public:
    AssetFeatureStatus currentStatus;
    QMap<QString, AssetRecord> records;
    bool fWorking = false;
    bool fLocked = false;
    bool fUnlock = true;
    QString checkError;
    bool fTolls = true;
    bool fV3 = true;
    QStringList calls;
    AssetChange lastChange;
    std::weak_ptr<void> unlockHandle;

    AssetFeatureStatus status() const override { return currentStatus; }
    bool tollsActive() const override { return fTolls; }
    bool assetsV3Active() const override { return fV3; }
    QString consumeAddress() const override { return "RXConsume"; }
    QList<AssetLock> lockList;
    QMap<QString, QList<AssetConsumption> > consumed;
    bool fAddressIndex = true;
    QList<AssetLock> locks(const QString& name) const override
    {
        QList<AssetLock> out;
        for (const AssetLock& lock : lockList)
            if (lock.txid.startsWith(name))
                out << lock;
        return out;
    }
    bool consumptions(const QString& name, QList<AssetConsumption>& out, QString& error) const override
    {
        if (!fAddressIndex) {
            error = "listassetconsumptions needs -addressindex";
            return false;
        }
        out = consumed.value(name);
        return true;
    }
    QStringList assets() const override { return records.keys(); }
    bool record(const QString& name, AssetRecord& record, QString& error) const override
    {
        if (!records.contains(name)) {
            error = "no such asset";
            return false;
        }
        record = records[name];
        return true;
    }
    bool check(const AssetChange& change, AssetRecord& after, QString& error) const override
    {
        error = checkError;
        if (!error.isEmpty())
            return false;
        after = records[change.name];
        if (!change.hash.isEmpty())
            after.hash = change.hash;
        if (!change.permanentHash.isEmpty())
            after.permanentHash = change.permanentHash;
        after.fMetadataMutable = after.fMetadataMutable && !change.fFixMetadata;
        after.fRemintable = after.fRemintable && !change.fFixRemint;
        if (change.operation == AssetChange::Burn) {
            after.currentlyBurned += change.amount;
            after.burnedTotal += change.amount;
            after.balance -= change.amount;
        } else if (change.operation == AssetChange::Remint) {
            after.currentlyBurned -= change.amount;
        } else if (change.operation == AssetChange::Renew) {
            after.expiryHeight = std::max(after.expiryHeight, 101) + change.renewBlocks;
            after.fExpired = false;
        } else if (change.operation == AssetChange::Consume) {
            after.consumedTotal += change.amount;
            after.balance -= change.amount;
        } else if (change.operation == AssetChange::Toll) {
            if (change.tollAmount >= 0)
                after.tollAmount = change.tollAmount;
            if (!change.tollAddress.isEmpty())
                after.tollAddress = change.tollAddress;
            after.fTollAmountMutable = after.fTollAmountMutable && !change.fFixTollAmount;
            after.fTollAddressMutable = after.fTollAddressMutable && !change.fFixTollAddress;
            if (change.tollBps >= 0)
                after.tollBps = change.tollBps;
            after.fTollBpsMutable = after.fTollBpsMutable && !change.fFixTollBps;
        }
        return true;
    }
    bool checkHash(const QString& hash) const override { return hash.startsWith("Qm") || hash.startsWith("bafy"); }
    bool isValidAddress(const QString& address) const override { return address.startsWith("R"); }
    qint64 cost(AssetChange::Operation operation) const override { return operation == AssetChange::Metadata || operation == AssetChange::Toll ? UNIT : operation == AssetChange::Remint ? UNIT / 10 : 0; }
    QString burnAddress() const override { return "RXBurnMint"; }
    qint64 renewCost(int blocks) const override { return blocks * 1000LL; }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startPrepare(const AssetChange& change) override { lastChange = change; return start("prepare"); }
    bool startSend() override { return start("send"); }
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

    void statusIs(const AssetFeatureStatus& status) { currentStatus = status; Q_EMIT statusChanged(); }
    void finishPrepare(qint64 fee, const QString& error = QString()) { fWorking = false; Q_EMIT prepared(lastChange, fee, error); }
    void finishSend(const QString& error = QString()) { fWorking = false; Q_EMIT sent(lastChange, "txid", error); }
};

AssetRecord Record(const QString& name, bool fV2, bool fReissuable, bool fMetadata, bool fRemint)
{
    AssetRecord record;
    record.name = name;
    record.fKnown = true;
    record.fIssuedV2 = fV2;
    record.fRecordV2 = fV2;
    record.fReissuable = fReissuable;
    record.fMetadataMutable = fMetadata;
    record.fRemintable = fRemint;
    record.fBurnable = true;
    record.total = 1000 * UNIT;
    record.units = 2;
    record.ownerToken = name + "!";
    record.fOwner = true;
    record.balance = 400 * UNIT;
    record.hash = HASH;
    return record;
}

struct TestPage : public Widgets
{
    FakeUpdate backend;
    AssetUpdatePage page;

    TestPage() : Widgets(&page), page(style())
    {
        page.confirmDelay = 0;
        backend.records["ALPHA"] = Record("ALPHA", true, true, true, true);
        backend.records["ALPHA"].burnedTotal = 150 * UNIT;
        backend.records["ALPHA"].currentlyBurned = 100 * UNIT;
        backend.records["OLD"] = Record("OLD", false, false, false, false);
        backend.records["OLDBARE"] = Record("OLDBARE", false, false, false, false);
        backend.records["OLDBARE"].hash.clear();
        backend.records["FINAL"] = Record("FINAL", true, false, false, false);
        backend.records["FINAL"].permanentHash = HASH2;
        backend.records["THEIRS"] = Record("THEIRS", true, true, true, true);
        backend.records["THEIRS"].fOwner = false;
        backend.records["ALPHA#ONE"] = Record("ALPHA#ONE", true, false, true, false);
        backend.records["ALPHA#ONE"].fUnique = true;
        backend.records["ALPHA#ONE"].fBurnable = false;
        backend.records["ALPHA#ONE"].units = 0;
        backend.records["ALPHA#ONE"].total = UNIT;
        backend.records["ALPHA#ONE"].ownerToken = "ALPHA!";
        backend.records["TOLLED"] = Record("TOLLED", true, true, true, true);
        backend.records["TOLLED"].fTollData = true;
        backend.records["TOLLED"].tollAmount = UNIT / 10;
        backend.records["TOLLED"].tollAddress = "Rholder";
        backend.records["TOLLED"].fTollAmountMutable = true;
        backend.records["TOLLED"].fTollAddressMutable = true;
        backend.records["TOLLED"].ownerToken = "TOLLED!";
        backend.records["TICKET"] = Record("TICKET", true, true, true, true);
        backend.records["TICKET"].fConsumable = true;
        backend.records["TICKET"].consumedTotal = 30 * UNIT;
        backend.records["TICKET"].locked = 100 * UNIT;
        backend.records["TICKET"].fOwner = false;
        backend.records["ALPHA#TIX"] = backend.records["ALPHA#ONE"];
        backend.records["ALPHA#TIX"].name = "ALPHA#TIX";
        backend.records["ALPHA#TIX"].expiryHeight = 150;
        backend.records["ALPHA#TIX"].graceEndHeight = 250;
        backend.records["ALPHA#TIX"].fRenewable = true;
        backend.records["ALPHA#TIX"].fOwner = false;
        backend.records["ALPHA#TIX"].balance = UNIT;
        backend.records["PCT"] = backend.records["TOLLED"];
        backend.records["PCT"].name = "PCT";
        backend.records["PCT"].ownerToken = "PCT!";
        backend.records["PCT"].tollBps = 250;
        backend.records["PCT"].fTollBpsMutable = true;
        page.setBackend(&backend);
        page.show();
        page.showAsset("ALPHA");
    }
};

class FakeUpgrade : public AssetUpgradeBackend
{
public:
    AssetUpgradeState current;
    AssetUpgradeState state() const override { return current; }
    void changed() { Q_EMIT stateChanged(); }
};

} // namespace

void AssetUpdateTests::initTestCase()
{
    qRegisterMetaType<AssetChange>("AssetChange");
}

void AssetUpdateTests::statesTest()
{
    TestPage test;
    QCOMPARE(test.combo("updateName")->count(), 10);
    QString text = test.label("recordText")->text().remove(QChar(0x2009));
    QVERIFY(text.contains("Issued: 1000.00. Burned now: 100.00. In circulation: 900.00."));
    QVERIFY(text.contains("In this wallet: 400.00"));
    test.backend.statusIs(AssetFeatureStatus(AssetFeatureStatus::NotActive, "not active"));
    QCOMPARE(test.page.banner()->text(), QString("not active"));
    for (const char* name : {"metadataButton", "burnButton", "remintButton"})
        QVERIFY(!test.button(name)->isEnabled());
    test.backend.statusIs(AssetFeatureStatus());
    test.page.showAsset("NOSUCH");
    QVERIFY(test.label("recordText")->text().contains("no such asset"));
    test.page.showAsset("");
    QVERIFY(test.label("recordText")->text().contains("Choose"));
    // Another asset starts with empty fields
    test.page.showAsset("ALPHA");
    test.line("burnAmount")->setText("5");
    test.box("fixMetadata")->setChecked(true);
    test.page.showAsset("THEIRS");
    QVERIFY(test.line("burnAmount")->text().isEmpty());
    QVERIFY(!test.box("fixMetadata")->isChecked());
    // It is read again when something has changed, and the fields stay
    test.page.showAsset("ALPHA");
    test.line("burnAmount")->setText("5");
    test.backend.records["ALPHA"].balance = 3 * UNIT;
    Q_EMIT test.backend.changed();
    QCOMPARE(test.line("burnAmount")->text(), QString("5"));
    QVERIFY(test.label("burnText")->text().contains("3.00"));
}

void AssetUpdateTests::metadataTest()
{
    TestPage test;
    QVERIFY(test.label("metadataState")->text().contains(HASH));
    QVERIFY(test.label("metadataState")->text().contains("The owner can change it"));
    QVERIFY(test.label("metadataState")->text().contains("1.00000000 COIN"));
    QVERIFY(test.label("metadataText")->text().contains("what is to change"));
    test.line("metadataHash")->setText("junk");
    QVERIFY(test.label("metadataText")->text().contains("junk"));
    QVERIFY(!test.button("metadataButton")->isEnabled());
    test.line("metadataHash")->setText(HASH2);
    QVERIFY(test.button("metadataButton")->isEnabled());
    QVERIFY(!test.label("metadataWarning")->isVisible());
    test.line("permanentHash")->setText(HASH);
    QVERIFY(test.label("metadataWarning")->text().contains("never be changed or removed"));
    test.box("fixMetadata")->setChecked(true);
    test.box("fixRemint")->setChecked(true);
    QVERIFY(test.label("metadataWarning")->text().contains("can't be had back"));

    test.backend.fUnlock = false;
    test.button("metadataButton")->click();
    QVERIFY(test.backend.calls.isEmpty());
    test.backend.fUnlock = true;
    test.button("metadataButton")->click();
    QCOMPARE(test.backend.lastChange.hash, HASH2);
    QCOMPARE(test.backend.lastChange.permanentHash, HASH);
    QVERIFY(test.backend.lastChange.fFixMetadata && test.backend.lastChange.fFixRemint);
    QString text;
    answerBox(QMessageBox::Cancel, &text);
    test.backend.finishPrepare(12345);
    for (const QString& part : {QString("ALPHA"), HASH, HASH2, QString("1.00000000 COIN"), QString("0.00012345 COIN"), QString("It is final"), QString("what is burned stays burned"), QString("metadata can never be changed again"), QString("can never be minted again"), QString("for good")})
        QVERIFY2(text.contains(part), qPrintable(part));
    QCOMPARE(test.backend.calls, QStringList("prepare"));
    QVERIFY(test.backend.unlockHandle.expired());

    test.button("metadataButton")->click();
    answerBox(QMessageBox::Yes);
    test.backend.finishPrepare(12345);
    QCOMPARE(test.backend.calls.last(), QString("send"));
    test.backend.finishSend();
    QVERIFY(test.label("metadataText")->text().contains("Sent: txid"));
    QVERIFY(test.line("metadataHash")->text().isEmpty());
    QVERIFY(!test.box("fixMetadata")->isChecked());

    // The form changes meanwhile, the rules refuse, errors
    test.line("metadataHash")->setText(HASH2);
    test.button("metadataButton")->click();
    test.line("metadataHash")->setText(HASH);
    test.backend.finishPrepare(1);
    QCOMPARE(test.backend.calls.last(), QString("prepare"));
    test.backend.checkError = "refused by the rules";
    test.line("metadataHash")->setText(HASH2);
    QCOMPARE(test.label("metadataText")->text(), QString("refused by the rules"));
    QVERIFY(!test.button("metadataButton")->isEnabled());
    test.backend.checkError.clear();
    test.line("metadataHash")->setText(HASH);
    test.button("metadataButton")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishPrepare(0, "no coins");
    QVERIFY(text.contains("no coins"));
    test.button("metadataButton")->click();
    answerBox(QMessageBox::Yes);
    test.backend.finishPrepare(1);
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishSend("rejected");
    QVERIFY(text.contains("rejected"));
    QCOMPARE(test.line("metadataHash")->text(), HASH);

    // A unique asset: no reminting, no burning
    test.page.showAsset("ALPHA#ONE");
    QVERIFY(test.line("metadataHash")->isEnabled());
    QVERIFY(!test.box("fixRemint")->isVisible());
    test.page.showTab(AssetUpdatePage::TAB_BURN);
    QVERIFY(!test.line("burnAmount")->isEnabled());
    QVERIFY(test.label("burnState")->text().contains("Only main assets"));
}

void AssetUpdateTests::oldFixedTest()
{
    // An asset that was issued as fixed: nothing is offered, and nothing is claimed about it
    TestPage test;
    test.page.showAsset("OLD");
    QVERIFY(!test.line("metadataHash")->isEnabled());
    QVERIFY(test.line("permanentHash")->isEnabled());
    QVERIFY(test.line("permanentHash")->placeholderText().contains(HASH));
    QVERIFY(!test.box("fixMetadata")->isVisible());
    QVERIFY(!test.box("fixRemint")->isVisible());
    QVERIFY(test.label("metadataState")->text().contains("stays that way"));
    QVERIFY(test.label("metadataState")->text().contains("changes nothing"));
    test.page.showTab(AssetUpdatePage::TAB_REMINT);
    QVERIFY(!test.line("remintAmount")->isEnabled());
    QVERIFY(test.label("remintText")->text().contains("can't be reminted"));
    test.page.showAsset("OLDBARE");
    QVERIFY(!test.line("permanentHash")->isEnabled());
    QVERIFY(test.label("metadataState")->text().contains("nothing can be added"));
    test.page.showAsset("FINAL");
    QVERIFY(!test.line("metadataHash")->isEnabled());
    QVERIFY(!test.line("permanentHash")->isEnabled());
    QVERIFY(test.label("metadataState")->text().contains(HASH2));
    QVERIFY(test.label("metadataState")->text().contains("It is final"));
    QVERIFY(!test.label("metadataState")->text().contains("issued as fixed"));
}

void AssetUpdateTests::ownerTest()
{
    TestPage test;
    test.page.showAsset("THEIRS");
    test.line("metadataHash")->setText(HASH2);
    QVERIFY(test.label("metadataText")->text().contains("THEIRS!"));
    QVERIFY(!test.button("metadataButton")->isEnabled());
    QVERIFY(!test.line("metadataHash")->isEnabled());
    test.backend.records["THEIRS"].ownerVault = "Jvault";
    Q_EMIT test.backend.changed();
    QVERIFY(test.label("metadataText")->text().contains("in the token-controlled address Jvault"));
    // A holder can burn all the same
    test.page.showTab(AssetUpdatePage::TAB_BURN);
    test.line("burnAmount")->setText("5");
    QVERIFY(test.button("burnButton")->isEnabled());
}

void AssetUpdateTests::burnTest()
{
    TestPage test;
    test.page.showTab(AssetUpdatePage::TAB_BURN);
    QString state = test.label("burnState")->text().remove(QChar(0x2009));
    QVERIFY(state.contains("Burned in all: 150.00. Minted again: 50.00. Burned now: 100.00."));
    QVERIFY(state.contains("RXBurnMint"));
    QVERIFY(state.contains("what was sent there before isn't counted"));
    test.line("burnAmount")->setText("400.01");
    QVERIFY(test.label("burnText")->text().contains("400.00"));
    test.line("burnAmount")->setText("0");
    QVERIFY(!test.button("burnButton")->isEnabled());
    test.line("burnAmount")->setText("25");
    QVERIFY(test.label("burnWarning")->text().contains("Only the owner of the asset can mint"));
    test.button("burnButton")->click();
    QCOMPARE((int)test.backend.lastChange.operation, (int)AssetChange::Burn);
    QCOMPARE(test.backend.lastChange.amount, 25 * UNIT);
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.backend.finishPrepare(777);
    QVERIFY(text.contains("25.00"));
    QVERIFY(text.contains("875.00")); // in circulation afterwards
    QVERIFY(text.contains("375.00"));
    QCOMPARE(test.backend.calls.last(), QString("send"));
    test.backend.finishSend();
    QVERIFY(test.label("burnText")->text().contains("Sent: txid"));
    // Where nobody can mint again
    test.page.showAsset("FINAL");
    test.line("burnAmount")->setText("1");
    QVERIFY(test.label("burnWarning")->text().contains("gone for good"));
}

void AssetUpdateTests::remintTest()
{
    TestPage test;
    test.page.showTab(AssetUpdatePage::TAB_REMINT);
    QVERIFY(test.label("remintState")->text().remove(QChar(0x2009)).contains("At most 100.00 can be reminted now"));
    QVERIFY(test.label("remintState")->text().contains("0.10000000 COIN"));
    test.line("remintAmount")->setText("100.01");
    QVERIFY(test.label("remintText")->text().contains("100.00"));
    QVERIFY(!test.button("remintButton")->isEnabled());
    test.line("remintAmount")->setText("60");
    test.line("remintTo")->setText("X");
    QVERIFY(test.label("remintText")->text().contains("not an address"));
    test.line("remintTo")->setText("Rtarget");
    test.box("remintLast")->setChecked(true);
    QVERIFY(test.label("remintWarning")->text().contains("can't be had back"));
    test.button("remintButton")->click();
    QCOMPARE((int)test.backend.lastChange.operation, (int)AssetChange::Remint);
    QCOMPARE(test.backend.lastChange.amount, 60 * UNIT);
    QCOMPARE(test.backend.lastChange.to, QString("Rtarget"));
    QVERIFY(test.backend.lastChange.fFixRemint);
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.backend.finishPrepare(777);
    for (const QString& part : {"60.00", "Rtarget", "40.00", "0.10000000 COIN", "what is burned stays burned"})
        QVERIFY2(text.contains(part), qPrintable(part));
    test.backend.finishSend();
    // Nothing is burned
    test.backend.records["ALPHA"].currentlyBurned = 0;
    Q_EMIT test.backend.changed();
    QVERIFY(test.label("remintState")->text().contains("At most 0"));
    QVERIFY(!test.line("remintAmount")->isEnabled());
    QCOMPARE(test.label("remintText")->text(), QString("Sent: txid. It counts when it is in a block."));
    test.page.showAsset("FINAL");
    QVERIFY(test.label("remintText")->text().contains("can't be reminted"));
}

void AssetUpdateTests::tollTest()
{
    TestPage test;
    test.page.showTab(AssetUpdatePage::TAB_TOLL);
    // An asset without a toll: nothing to change, and none can be added
    QVERIFY(test.label("tollState")->text().contains("no toll can be added"));
    QVERIFY(!test.line("tollAmount")->isEnabled());
    QVERIFY(!test.button("tollButton")->isEnabled());

    test.page.showAsset("TOLLED");
    QVERIFY(test.label("tollState")->text().contains("Every transfer pays 0.10000000 COIN per unit to Rholder"));
    QVERIFY(test.label("tollState")->text().contains("can still be lowered, never raised"));
    QVERIFY(test.label("tollText")->text().contains("Enter what is to change"));
    test.line("tollAmount")->setText("0.2");
    QVERIFY(test.label("tollText")->text().contains("can only be lowered"));
    QVERIFY(!test.button("tollButton")->isEnabled());
    test.line("tollAmount")->setText("0");
    QVERIFY(test.label("tollWarning")->text().contains("no toll, for good"));
    test.line("tollAmount")->setText("0.05");
    test.line("tollAddress")->setText("X");
    QVERIFY(test.label("tollText")->text().contains("not an address"));
    test.line("tollAddress")->setText("Rnew");
    test.box("fixTollAddress")->setChecked(true);
    QVERIFY(test.label("tollWarning")->text().contains("can't be had back"));
    QVERIFY(test.button("tollButton")->isEnabled());
    test.button("tollButton")->click();
    QCOMPARE((int)test.backend.lastChange.operation, (int)AssetChange::Toll);
    QCOMPARE(test.backend.lastChange.tollAmount, UNIT / 20);
    QCOMPARE(test.backend.lastChange.tollAddress, QString("Rnew"));
    QVERIFY(test.backend.lastChange.fFixTollAddress && !test.backend.lastChange.fFixTollAmount);
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.backend.finishPrepare(555);
    for (const QString& part : {"0.10000000 COIN per unit to Rholder", "0.05000000 COIN per unit to Rnew", "The address is fixed", "1.00000000 COIN"})
        QVERIFY2(text.contains(part), qPrintable(part));
    test.backend.finishSend();
    QCOMPARE(test.backend.calls, QStringList() << "prepare" << "send");

    // Not the owner; tolls not active
    test.backend.records["TOLLED"].fOwner = false;
    test.page.showAsset("ALPHA");
    test.page.showAsset("TOLLED");
    QVERIFY(test.label("tollText")->text().contains("TOLLED!"));
    test.backend.fTolls = false;
    test.backend.records["TOLLED"].fOwner = true;
    Q_EMIT test.backend.changed();
    QVERIFY(!test.page.findChild<QTabWidget*>("updateTabs")->isTabEnabled(AssetUpdatePage::TAB_TOLL));
    // Words for a toll that was lowered to 0
    AssetRecord zero = test.backend.records["TOLLED"];
    zero.tollAmount = 0;
    QVERIFY(AssetUpdatePage::tollText(zero, "0").contains("lowered to 0, for good"));
}

void AssetUpdateTests::tollFieldsTest()
{
    AssetTollFields fields;
    fields.show();
    auto valid = [](const QString& address) { return address.startsWith("R"); };
    QVERIFY(fields.problem(valid).isEmpty()); // off
    QVERIFY(fields.confirmLines("x").isEmpty());
    fields.setChecked(true);
    QVERIFY(fields.problem(valid).contains("toll per unit"));
    fields.findChild<QLineEdit*>("tollAmountNew")->setText("0.1");
    QVERIFY(fields.problem(valid).contains("toll address"));
    fields.findChild<QLineEdit*>("tollAddressNew")->setText("Xbad");
    QVERIFY(fields.problem(valid).contains("normal, script or token-controlled"));
    fields.findChild<QLineEdit*>("tollAddressNew")->setText("Rholder");
    QVERIFY(fields.problem(valid).isEmpty());
    QCOMPARE(fields.amount(), UNIT / 10);
    QVERIFY(fields.isAmountMutable() && fields.isAddressMutable());
    fields.findChild<QCheckBox*>("tollAmountMutable")->setChecked(false);
    const QString lines = fields.confirmLines("0.1 RVN").join(" ");
    QVERIFY(lines.contains("0.1 RVN per unit to Rholder") && lines.contains("amount can never change") && lines.contains("address can be changed"));
    fields.findChild<QLineEdit*>("tollAmountNew")->setText("0");
    QVERIFY(fields.problem(valid).contains("more than 0"));
    fields.clear();
    QVERIFY(!fields.isChecked() && fields.isAmountMutable());
}

void AssetUpdateTests::tollChangeFieldsTest()
{
    // The toll box of Reissue: changes the toll of an asset that has one
    AssetTollFields fields;
    fields.show();
    auto valid = [](const QString& address) { return address.startsWith("R"); };
    fields.setRecord(UNIT / 10, "Rholder", true, false, "0.1 RVN");
    QVERIFY(fields.isChangeMode() && !fields.isChecked() && !fields.isChanged());
    QVERIFY(fields.title().contains("Change"));
    QVERIFY(fields.findChild<QLabel*>("tollHelp")->text().contains("0.1 RVN per unit to Rholder"));
    QVERIFY(fields.findChild<QLabel*>("tollHelp")->text().contains("address is fixed"));
    QVERIFY(fields.isAmountMutable() && !fields.isAddressMutable());
    fields.setChecked(true);
    // A right already given up stays disabled when the box is switched on
    QVERIFY(fields.findChild<QLineEdit*>("tollAmountNew")->isEnabled());
    QVERIFY(!fields.findChild<QLineEdit*>("tollAddressNew")->isEnabled());
    QVERIFY(!fields.findChild<QCheckBox*>("tollAddressMutable")->isEnabled());
    QVERIFY(fields.problem(valid).contains("Enter a new toll"));
    QCOMPARE(fields.amount(), (qint64)-1);
    fields.findChild<QLineEdit*>("tollAmountNew")->setText("0.2");
    QVERIFY(fields.problem(valid).contains("only be lowered"));
    fields.findChild<QLineEdit*>("tollAmountNew")->setText("0.05");
    QVERIFY(fields.problem(valid).isEmpty() && fields.isChanged());
    QString lines = fields.confirmLines("0.05 RVN").join(" ");
    QVERIFY(lines.contains("lowered from 0.1 RVN to 0.05 RVN") && lines.contains("Rholder"));
    fields.findChild<QLineEdit*>("tollAmountNew")->setText("0");
    QVERIFY(fields.confirmLines("0 RVN").join(" ").contains("ends for good"));
    fields.findChild<QLineEdit*>("tollAmountNew")->clear();
    fields.findChild<QCheckBox*>("tollAmountMutable")->setChecked(false);
    QVERIFY(fields.isChanged());
    lines = fields.confirmLines("x").join(" ");
    QVERIFY(lines.contains("stays 0.1 RVN") && lines.contains("amount becomes fixed"));
    // Back to a new asset's toll
    fields.setNew();
    fields.setChecked(true);
    QVERIFY(!fields.isChangeMode());
    QCOMPARE(fields.title(), QString("Transfer toll"));
    QVERIFY(fields.findChild<QLineEdit*>("tollAddressNew")->isEnabled());
}

void AssetUpdateTests::consumeTest()
{
    TestPage test;
    test.page.showTab(AssetUpdatePage::TAB_CONSUME);
    // Not consumable
    QVERIFY(test.label("consumeState")->text().contains("can't be consumed"));
    QVERIFY(!test.line("consumeAmount")->isEnabled());
    QVERIFY(!test.button("consumeButton")->isEnabled());

    // Any holder consumes, the owner token isn't needed; locked units can't be consumed
    test.page.showAsset("TICKET");
    QString state = test.label("consumeState")->text().remove(QChar(0x2009));
    QVERIFY(state.contains("Consumed so far: 30.00"));
    QVERIFY(state.contains("RXConsume"));
    QVERIFY(test.label("recordText")->text().remove(QChar(0x2009)).contains("100.00 of it locked"));
    QVERIFY(test.label("recordText")->text().remove(QChar(0x2009)).contains("In circulation: 970.00"));
    QVERIFY(test.line("consumeAmount")->isEnabled());
    test.line("consumeAmount")->setText("300.01");
    QVERIFY(test.label("consumeText")->text().remove(QChar(0x2009)).contains("300.00 that can be spent now"));
    QVERIFY(!test.button("consumeButton")->isEnabled());
    test.line("consumeAmount")->setText("5");
    test.line("consumeMemo")->setText("nothing");
    QVERIFY(test.label("consumeText")->text().contains("memo must be"));
    test.line("consumeMemo")->setText(HASH);
    QVERIFY(test.label("consumeWarning")->text().contains("gone for good"));
    QVERIFY(test.button("consumeButton")->isEnabled());
    test.button("consumeButton")->click();
    QCOMPARE((int)test.backend.lastChange.operation, (int)AssetChange::Consume);
    QCOMPARE(test.backend.lastChange.amount, 5 * UNIT);
    QCOMPARE(test.backend.lastChange.memo, HASH);
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.backend.finishPrepare(777);
    text.remove(QChar(0x2009));
    for (const QString& part : QStringList{"5.00", HASH, "35.00", "965.00", "395.00"})
        QVERIFY2(text.contains(part), qPrintable(part));
    QCOMPARE(test.backend.calls.last(), QString("send"));
    test.backend.finishSend();
    QVERIFY(test.label("consumeText")->text().contains("Sent: txid"));

    // Before the rules are active the tab is off
    test.backend.fV3 = false;
    Q_EMIT test.backend.changed();
    QVERIFY(!test.page.findChild<QTabWidget*>("updateTabs")->isTabEnabled(AssetUpdatePage::TAB_CONSUME));

    // Words
    AssetRecord record = test.backend.records["TICKET"];
    QVERIFY(AssetUpdatePage::consumeText(record, "30").contains("Consumed so far: 30"));
    record.fConsumable = false;
    QVERIFY(AssetUpdatePage::consumeText(record, "30").contains("Not consumable any more"));
    record.consumedTotal = 0;
    QVERIFY(AssetUpdatePage::consumeText(record, "0").isEmpty());
    QVERIFY(AssetUpdatePage::expiryText(record).isEmpty());
    record.expiryHeight = 500;
    QVERIFY(AssetUpdatePage::expiryText(record).contains("Expires at block 500"));
    record.fExpired = true;
    QVERIFY(AssetUpdatePage::expiryText(record).contains("only be burned or consumed"));
}

void AssetUpdateTests::renewTest()
{
    // F-079: the holder of an expiring unique asset renews it (renewunique), before the grace period after the expiry ends
    TestPage test;
    QVERIFY(test.page.findChild<QLineEdit*>("renewBlocks"));
    QVERIFY(test.page.findChild<QPushButton*>("renewButton"));
    test.page.showTab(AssetUpdatePage::TAB_RENEW);
    QVERIFY(test.page.findChild<QTabWidget*>("updateTabs")->isTabEnabled(AssetUpdatePage::TAB_RENEW));
    // Not a unique that expires
    QVERIFY(test.label("renewState")->text().contains("Only unique assets that expire"));
    QVERIFY(!test.line("renewBlocks")->isEnabled());
    test.page.showAsset("ALPHA#ONE");
    QVERIFY(!test.line("renewBlocks")->isEnabled());

    // The holder renews; the owner token isn't needed
    test.page.showAsset("ALPHA#TIX");
    QVERIFY(test.label("renewState")->text().contains("Expires at block 150"));
    QVERIFY(test.label("renewState")->text().contains("until block 250"));
    QVERIFY(test.line("renewBlocks")->isEnabled());
    QVERIFY(!test.button("renewButton")->isEnabled());
    QVERIFY(test.label("renewText")->text().contains("Enter the number of blocks"));
    test.line("renewBlocks")->setText("x");
    QVERIFY(test.label("renewText")->text().contains("Enter the number of blocks"));
    test.line("renewBlocks")->setText("1000");
    test.line("renewTo")->setText("nothing");
    QVERIFY(test.label("renewText")->text().contains("not an address"));
    test.line("renewTo")->setText("Rnew");
    QVERIFY(test.label("renewWarning")->text().contains("0.01000000 COIN"));
    QVERIFY(test.button("renewButton")->isEnabled());
    test.button("renewButton")->click();
    QCOMPARE((int)test.backend.lastChange.operation, (int)AssetChange::Renew);
    QCOMPARE(test.backend.lastChange.renewBlocks, 1000);
    QCOMPARE(test.backend.lastChange.to, QString("Rnew"));
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.backend.finishPrepare(777);
    for (const QString& part : QStringList{"1150", "Rnew", "0.01000000 COIN"})
        QVERIFY2(text.contains(part), qPrintable(part + " in " + text));
    QCOMPARE(test.backend.calls.last(), QString("send"));
    test.backend.finishSend();
    QVERIFY(test.label("renewText")->text().contains("Sent: txid"));

    // Past the grace period it can't be renewed
    test.backend.records["ALPHA#TIX"].fRenewable = false;
    test.backend.records["ALPHA#TIX"].fExpired = true;
    test.page.showAsset("ALPHA");
    test.page.showAsset("ALPHA#TIX");
    QVERIFY(test.label("renewState")->text().contains("grace period"));
    QVERIFY(!test.line("renewBlocks")->isEnabled());

    // Before the rules are active the tab is off
    test.backend.fV3 = false;
    Q_EMIT test.backend.changed();
    QVERIFY(!test.page.findChild<QTabWidget*>("updateTabs")->isTabEnabled(AssetUpdatePage::TAB_RENEW));
}

void AssetUpdateTests::locksHistoryTest()
{
    // F-080: each lock of the wallet with the height it opens at (listlockedassets), and the consumptions of the asset
    // (listassetconsumptions)
    TestPage test;
    QVERIFY(test.page.findChild<QLabel*>("locksText"));
    QVERIFY(test.page.findChild<QLabel*>("consumeHistory"));
    AssetLock lock;
    lock.txid = "TICKETaa";
    lock.amount = 60 * UNIT;
    lock.address = "Rlocked1";
    lock.notBefore = 520;
    lock.blocksLeft = 20;
    test.backend.lockList << lock;
    lock.txid = "TICKETbb";
    lock.amount = 40 * UNIT;
    lock.address = "Rlocked2";
    lock.notBefore = 900;
    lock.blocksLeft = 400;
    test.backend.lockList << lock;
    AssetConsumption c;
    c.txid = "c1";
    c.height = 300;
    c.amount = 10 * UNIT;
    test.backend.consumed["TICKET"] << c;
    c.txid = "c2";
    c.height = 310;
    c.amount = 20 * UNIT;
    c.memo = HASH;
    test.backend.consumed["TICKET"] << c;
    test.page.showTab(AssetUpdatePage::TAB_CONSUME);

    // An asset without locks or consumptions says nothing about them
    test.page.showAsset("ALPHA");
    QVERIFY(test.label("locksText")->text().isEmpty());

    test.page.showAsset("TICKET");
    const QString locks = test.label("locksText")->text().remove(QChar(0x2009));
    QVERIFY2(locks.contains("60.00") && locks.contains("block 520") && locks.contains("20 blocks"), qPrintable(locks));
    QVERIFY(locks.contains("40.00") && locks.contains("block 900") && locks.contains("Rlocked2"));
    QVERIFY(locks.indexOf("block 520") < locks.indexOf("block 900")); // the first to open first
    const QString history = test.label("consumeHistory")->text().remove(QChar(0x2009));
    QVERIFY2(history.contains("2 consumptions"), qPrintable(history));
    QVERIFY(history.contains("block 310") && history.contains("20.00") && history.contains(HASH));
    QVERIFY(history.indexOf("block 310") < history.indexOf("block 300")); // the newest first

    // Without the address index the history can't be told, and the page says why
    test.backend.fAddressIndex = false;
    test.page.showAsset("ALPHA");
    test.page.showAsset("TICKET");
    QVERIFY(test.label("consumeHistory")->text().contains("-addressindex"));
}

void AssetUpdateTests::percentageTollTest()
{
    TestPage test;
    test.page.showTab(AssetUpdatePage::TAB_TOLL);
    test.page.showAsset("TOLLED");
    QVERIFY(!test.line("tollBps")->isVisible()); // a fixed toll has no percentage to lower
    test.page.showAsset("PCT");
    QVERIFY(test.label("tollState")->text().contains("Or 2.50% of what the seller receives"));
    QVERIFY(test.label("tollState")->text().contains("percentage can still be lowered"));
    QVERIFY(test.line("tollBps")->isEnabled());
    test.line("tollBps")->setText("300");
    QVERIFY(test.label("tollText")->text().contains("can only be lowered"));
    test.line("tollBps")->setText("x");
    QVERIFY(test.label("tollText")->text().contains("basis points"));
    test.line("tollBps")->setText("0");
    QVERIFY(test.label("tollWarning")->text().contains("fixed for good"));
    test.line("tollBps")->setText("100");
    test.box("fixTollBps")->setChecked(true);
    QVERIFY(test.label("tollWarning")->text().contains("percentage can never be changed"));
    test.button("tollButton")->click();
    QCOMPARE(test.backend.lastChange.tollBps, 100);
    QVERIFY(test.backend.lastChange.fFixTollBps);
    QString text;
    answerBox(QMessageBox::Yes, &text);
    test.backend.finishPrepare(1);
    QVERIFY(text.contains("Or 2.50%") && text.contains("Or 1.00%") && text.contains("percentage is fixed"));
    test.backend.finishSend();

    // The toll box of Create Assets: a percentage once assets_v3 is active
    AssetTollFields fields;
    fields.show();
    auto valid = [](const QString& address) { return address.startsWith("R"); };
    fields.setChecked(true);
    QVERIFY(!fields.findChild<QLineEdit*>("tollBpsNew")->isVisible());
    fields.setPercentageAvailable(true);
    QVERIFY(fields.findChild<QLineEdit*>("tollBpsNew")->isVisible());
    fields.findChild<QLineEdit*>("tollAmountNew")->setText("0.1");
    fields.findChild<QLineEdit*>("tollAddressNew")->setText("Rholder");
    QCOMPARE(fields.bps(), 0);
    QVERIFY(fields.problem(valid).isEmpty());
    fields.findChild<QLineEdit*>("tollBpsNew")->setText("1001");
    QCOMPARE(fields.bps(), -1);
    QVERIFY(fields.problem(valid).contains("1 to 1000"));
    fields.findChild<QLineEdit*>("tollBpsNew")->setText("250");
    QCOMPARE(fields.bps(), 250);
    QVERIFY(fields.isBpsMutable() && fields.problem(valid).isEmpty());
    fields.findChild<QCheckBox*>("tollBpsMutable")->setChecked(false);
    QVERIFY(!fields.isBpsMutable());
    const QString lines = fields.confirmLines("0.1 RVN").join(" ");
    QVERIFY(lines.contains("Or 2.50%") && lines.contains("percentage can never change"));
    // Change mode has no percentage field (Manage Assets lowers it)
    fields.setRecord(UNIT / 10, "Rholder", true, true, "0.1 RVN");
    QVERIFY(!fields.findChild<QLineEdit*>("tollBpsNew")->isVisible());
    QCOMPARE(fields.bps(), 0);
    fields.setPercentageAvailable(false);
    fields.setNew();
    QVERIFY(!fields.findChild<QLineEdit*>("tollBpsNew")->isVisible());
}

void AssetUpdateTests::coreV3Test()
{
    SelectParams(CBaseChainParams::REGTEST);
    // A consumable asset with a percentage toll
    CNewAsset asset("TICKET", 1000 * COIN, 2, 1, 0, "");
    asset.nIssueVersion = 2;
    asset.nRecordVersion = 2;
    asset.nMetadataMutable = 1;
    asset.nRemintable = 1;
    asset.nConsumable = 1;
    asset.nConsumedTotal = 40 * COIN;
    asset.nTollAmount = COIN / 10;
    asset.strTollHolder = TollHolderFromString("n1ConsumeAssetXXXXXXXXXXXXXXZKnv8u");
    asset.nTollAmountMutable = 1;
    asset.nTollHolderMutable = 1;
    asset.nTollBps = 250;
    asset.nTollBpsMutable = 1;
    asset.nExpiryHeight = 0;
    AssetRecord record;
    CoreAssetUpdateBackend::fillRecord(asset, record);
    QVERIFY(record.fConsumable && record.tollBps == 250 && record.fTollBpsMutable);
    QCOMPARE(record.consumedTotal, 40 * UNIT);
    QCOMPARE(record.circulating(), 960 * UNIT);

    // A metadata change keeps consumable (CS-2: an update without the flag would end it)
    AssetChange change;
    change.name = "TICKET";
    change.hash = HASH;
    CReissueAsset update = CoreAssetUpdateBackend::updateFromChange(asset, change);
    QCOMPARE((int)update.nConsumable, 1);
    CNewAsset after;
    std::string reject;
    QVERIFY2(ApplyAssetUpdate(asset, update, after, reject), reject.c_str());
    QCOMPARE((int)after.nConsumable, 1);

    // A toll change keeps the percentage unless it is lowered (PT-3)
    change = AssetChange();
    change.operation = AssetChange::Toll;
    change.name = "TICKET";
    change.tollAmount = COIN / 20;
    update = CoreAssetUpdateBackend::updateFromChange(asset, change);
    QVERIFY(update.fToll && update.nTollBps == 250 && update.nTollBpsMutable == 1);
    QVERIFY2(ApplyAssetUpdate(asset, update, after, reject), reject.c_str());
    QCOMPARE((int)after.nTollBps, 250);
    change.tollBps = 100;
    change.fFixTollBps = true;
    update = CoreAssetUpdateBackend::updateFromChange(asset, change);
    QVERIFY(update.nTollBps == 100 && update.nTollBpsMutable == 0);
    QVERIFY2(ApplyAssetUpdate(asset, update, after, reject), reject.c_str());
    CoreAssetUpdateBackend::fillRecord(after, record);
    QVERIFY(record.tollBps == 100 && !record.fTollBpsMutable);
    // A toll that ends has no percentage
    change.tollAmount = 0;
    update = CoreAssetUpdateBackend::updateFromChange(asset, change);
    QVERIFY(update.nTollBps == 0 && update.nTollBpsMutable == 0);

    for (const char* code : {"bad-asset-v3-not-consumable", "bad-txns-asset-expired", "bad-txns-asset-expired-key", "bad-txns-asset-locked", "bad-asset-toll-bps", "bad-asset-toll-bps-immutable", "assets-v3-not-active"})
        QVERIFY2(CoreAssetUpdateBackend::reasonText(code) != code, code);
}

void AssetUpdateTests::rightsFieldsTest()
{
    QWidget window;
    AssetRightsFields* fields = new AssetRightsFields(&window);
    QVBoxLayout layout(&window);
    layout.addWidget(fields);
    window.show();
    Widgets widgets(&window);
    QSignalSpy spy(fields, SIGNAL(changed()));

    // New: off, then every right is off until it is given
    fields->setNew(true);
    QVERIFY(!fields->isOn());
    QVERIFY(fields->confirmLines().isEmpty());
    fields->setChecked(true);
    QVERIFY(spy.count() > 0);
    QVERIFY(fields->isOn());
    QVERIFY(!fields->isMetadataMutable());
    QVERIFY(!fields->isRemintable());
    QString lines = fields->confirmLines().join("\n");
    QVERIFY(lines.contains("The metadata can never be changed."));
    QVERIFY(lines.contains("can never be minted again"));
    widgets.box("rightsMetadata")->setChecked(true);
    widgets.line("rightsPermanent")->setText(HASH);
    QCOMPARE(fields->permanentHash(), HASH);
    QVERIFY(widgets.label("rightsWarning")->text().contains("never be changed or removed"));
    lines = fields->confirmLines().join("\n");
    QVERIFY(lines.contains(HASH));
    QVERIFY(lines.contains("until that right is given up"));
    // A hidden group counts as off
    fields->hide();
    QVERIFY(!fields->isOn());
    QVERIFY(fields->permanentHash().isEmpty());
    fields->show();
    // Unique assets have nothing to mint again
    fields->setNew(false);
    QVERIFY(!widgets.box("rightsRemint")->isVisible());
    QVERIFY(!fields->confirmLines().join("\n").contains("minted"));
    fields->clear();
    QVERIFY(!fields->isOn());

    // An asset of the old form that its owner can change: optional, and only downwards
    AssetRecord record = Record("ALPHA", false, true, true, true);
    record.fRecordV2 = false;
    fields->setRecord(record);
    QVERIFY(!fields->isOn());
    QVERIFY(!fields->isChanged());
    fields->setChecked(true);
    QVERIFY(fields->isMetadataMutable());
    QVERIFY(!fields->isChanged());
    widgets.box("rightsMetadata")->setChecked(false);
    QVERIFY(fields->isChanged());
    QVERIFY(widgets.label("rightsWarning")->text().contains("never be changed again"));
    QVERIFY(fields->confirmLines().join("\n").contains("can't be had back"));
    fields->setChecked(false);
    QVERIFY(!fields->isChanged());

    // One in the new form: there is no way back, and a right that is gone can't be ticked
    record = Record("BETA", true, true, false, true);
    record.permanentHash = HASH;
    fields->setRecord(record);
    QVERIFY(fields->isOn());
    fields->setChecked(false);
    QVERIFY(fields->isOn());
    QVERIFY(!widgets.box("rightsMetadata")->isEnabled());
    QVERIFY(widgets.box("rightsRemint")->isEnabled());
    QVERIFY(!widgets.line("rightsPermanent")->isEnabled());
    QVERIFY(fields->permanentHash().isEmpty()); // it is there already
    QVERIFY(!fields->isChanged());
}

void AssetUpdateTests::upgradeTest()
{
    FakeUpgrade backend;
    AssetUpgradeDialog dialog(&backend);
    Widgets widgets(&dialog);
    auto text = [&](AssetUpgradeState::Stage stage) {
        backend.current.stage = stage;
        backend.changed();
        return widgets.label("upgradeState")->text();
    };
    QVERIFY(text(AssetUpgradeState::Unknown).contains("being loaded"));
    QVERIFY(text(AssetUpgradeState::Unplanned).contains("no date"));
    backend.current.startTime = 1800000000;
    QVERIFY(text(AssetUpgradeState::Waiting).contains("27"));
    backend.current.count = 7;
    backend.current.elapsed = 9;
    backend.current.period = 144;
    backend.current.threshold = 108;
    QVERIFY(text(AssetUpgradeState::Signalling).contains("7 of the 9 blocks so far in this window of 144; 108 are needed"));
    backend.current.height = 990;
    backend.current.activeHeight = 1001;
    QVERIFY(text(AssetUpgradeState::LockedIn).contains("block 1001 on, in 10 blocks"));
    QVERIFY(text(AssetUpgradeState::Active).contains("since block 1001"));
    QVERIFY(text(AssetUpgradeState::Failed).contains("did not agree"));
    backend.current.fSyncing = true;
    QVERIFY(text(AssetUpgradeState::Failed).contains("out of date"));
    QVERIFY(!text(AssetUpgradeState::Active).contains("out of date"));
    // It explains every entry that is hidden, and promises nothing about old assets
    const QString explained = widgets.label("upgradeText")->text();
    for (const QString& part : {"Token-controlled addresses", "Mineable assets", "permanent files", "Burning and reminting", "stay fixed", "hidden until"})
        QVERIFY2(explained.contains(part), qPrintable(part));
}

void AssetUpdateTests::warningsTest()
{
    QVERIFY(TokenWarningTexts(QList<TokenControl>()).isEmpty());
    TokenControl control;
    control.token = "ALPHA!";
    TokenControl::Vault vault;
    vault.name = "Safe";
    vault.contents = QStringList({"5 COIN", "1 A", "2 B", "3 C", "4 D", "6 E"});
    control.vaults << vault;
    vault.name = "Council";
    vault.required = 2;
    vault.tokens = 3;
    control.vaults << vault;
    control.mineable = "&ALPHA";
    control.mineableShare = "5";
    control.mineableBacklog = 12;
    const QStringList texts = TokenWarningTexts(QList<TokenControl>() << control);
    QCOMPARE(texts.size(), 3);
    QVERIFY(texts[0].contains("ALPHA! opens the token-controlled address Safe"));
    QVERIFY(texts[0].contains("5 COIN, 1 A, 2 B, 3 C, 4 D, ..."));
    QVERIFY(texts[0].contains("take all of it"));
    QVERIFY(texts[1].contains("one of 3 tokens for the token-controlled address Council"));
    QVERIFY(texts[1].contains("2 of them open it"));
    QVERIFY(texts[2].contains("&ALPHA (5 of every payout)"));
    QVERIFY(texts[2].contains("backlog of 12 payouts"));
    SelectParams(CBaseChainParams::REGTEST);
    QVERIFY(VaultTagWarning("JV31iLCdENoxt4WaEX8NYhiwYQGUSmsDE9").contains("is token-controlled"));
    QVERIFY(VaultTagWarning("mfWxJ45yp2SFn7UciZyNpvDKrzbhyfKrY8").isEmpty());
    QVERIFY(VaultTagWarning("").isEmpty());
    QVERIFY(FindTokenControls(nullptr, QStringList("ALPHA!")).isEmpty());
}

void AssetUpdateTests::managePageTest()
{
    QWidget* reissue = new QWidget();
    ManageAssetsPage page(style(), reissue);
    page.show();
    QTabWidget* tabs = page.findChild<QTabWidget*>("manageTabs");
    // Before activation it is what it always was
    QVERIFY(!page.isActive());
    QCOMPARE(tabs->count(), 1);
    QVERIFY(!tabs->tabBar()->isVisible());
    QVERIFY(reissue->isVisible());
    QVERIFY(!page.mineablePage()->isVisible());
    QVERIFY(!page.updatePage()->isVisible());
    page.showUpdate("ALPHA", 1);
    page.showMineable();
    QCOMPARE(tabs->currentIndex(), 0);

    page.setActive(true);
    QCOMPARE(tabs->count(), 3);
    QVERIFY(tabs->tabBar()->isVisible());
    page.showMineable();
    QVERIFY(page.mineablePage()->isVisible());
    page.showUpdate("ALPHA", AssetUpdatePage::TAB_BURN);
    QVERIFY(page.updatePage()->isVisible());
    QCOMPARE(page.updatePage()->tabs()->currentIndex(), (int)AssetUpdatePage::TAB_BURN);
    page.setActive(true); // again

    // A reorganisation to before the activation
    page.setActive(false);
    QCOMPARE(tabs->count(), 1);
    QVERIFY(reissue->isVisible());
    QVERIFY(!page.updatePage()->isVisible());
    page.setActive(true);
    QCOMPARE(tabs->count(), 3);
    page.showReissue();
    QVERIFY(reissue->isVisible());
}

void AssetUpdateTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1000, 700);
    for (int tab = AssetUpdatePage::TAB_METADATA; tab <= AssetUpdatePage::TAB_REMINT; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
}

void AssetUpdateTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 720);
        test.box("fixMetadata")->setChecked(true);
        QVERIFY(test.label("metadataWarning")->isVisible());
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(AssetUpdatePage::TAB_BURN);
        test.line("burnAmount")->setText("5");
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(AssetUpdatePage::TAB_REMINT);
        test.line("remintAmount")->setText("5");
        test.box("remintLast")->setChecked(true);
        QCOMPARE(contrastProblem(&test.page), QString());
        FakeUpgrade upgrade;
        AssetUpgradeDialog dialog(&upgrade);
        dialog.show();
        QCOMPARE(contrastProblem(&dialog), QString());
        QWidget window;
        AssetRightsFields* fields = new AssetRightsFields(&window);
        QVBoxLayout layout(&window);
        layout.addWidget(fields);
        fields->setChecked(true);
        fields->findChild<QLineEdit*>("rightsPermanent")->setText(HASH);
        window.show();
        QCOMPARE(contrastProblem(&window), QString());
    });
}

void AssetUpdateTests::coreTest()
{
    SelectParams(CBaseChainParams::REGTEST);
    // The old form: what is in effect comes from the one flag there was
    CNewAsset asset("ALPHA", 1000 * COIN, 2, 1, 0, "");
    AssetRecord record;
    CoreAssetUpdateBackend::fillRecord(asset, record);
    QVERIFY(record.fKnown && !record.fIssuedV2 && !record.fRecordV2);
    QVERIFY(record.fReissuable && record.fMetadataMutable && record.fRemintable && record.fBurnable);
    QCOMPARE(record.ownerToken, QString("ALPHA!"));
    QVERIFY(!record.isOldFixed());
    asset.nReissuable = 0;
    CoreAssetUpdateBackend::fillRecord(asset, record);
    QVERIFY(record.isOldFixed());
    QVERIFY(!record.fMetadataMutable && !record.fRemintable);

    // The change that the page makes is one that the rules take
    asset.nReissuable = 1;
    AssetChange change;
    change.name = "ALPHA";
    change.hash = HASH;
    change.permanentHash = "bafkreigh2akiscaildcqabsyg3dfr6chu3fgpregiymsck7e7aqa4s52zy"; // CIDv1
    change.fFixRemint = true;
    CReissueAsset update = CoreAssetUpdateBackend::updateFromChange(asset, change);
    CReissueAsset decoded;
    CNewAsset after;
    std::string reject;
    QVERIFY(DecodeUpdateV2(EncodeUpdateV2(update), decoded, reject));
    QVERIFY2(ApplyAssetUpdate(asset, update, after, reject), reject.c_str());
    CoreAssetUpdateBackend::fillRecord(after, record);
    QVERIFY(record.fRecordV2 && !record.fIssuedV2);
    QCOMPARE(record.hash, HASH);
    QCOMPARE(record.permanentHash, change.permanentHash);
    QVERIFY(record.fMetadataMutable && !record.fRemintable && record.fReissuable);
    // Again: the permanent hash is there for good
    update = CoreAssetUpdateBackend::updateFromChange(after, change);
    CNewAsset again;
    QVERIFY(!ApplyAssetUpdate(after, update, again, reject));
    QCOMPARE(QString::fromStdString(reject), QString("bad-asset-v2-permanent"));

    // Burn and remint
    asset = CNewAsset("ALPHA", 1000 * COIN, 2, 1, 0, "");
    ApplyAssetBurn(asset, 60 * COIN);
    CoreAssetUpdateBackend::fillRecord(asset, record);
    QCOMPARE(record.currentlyBurned, 60 * UNIT);
    QCOMPARE(record.circulating(), 940 * UNIT);
    change = AssetChange();
    change.operation = AssetChange::Remint;
    change.name = "ALPHA";
    change.amount = 50 * UNIT;
    update = CoreAssetUpdateBackend::updateFromChange(asset, change);
    QVERIFY2(ApplyAssetUpdate(asset, update, after, reject), reject.c_str());
    CoreAssetUpdateBackend::fillRecord(after, record);
    QCOMPARE(record.currentlyBurned, 10 * UNIT);
    QCOMPARE(record.remintedTotal(), 50 * UNIT);
    change.amount = 61 * UNIT;
    QVERIFY(!ApplyAssetUpdate(asset, CoreAssetUpdateBackend::updateFromChange(asset, change), after, reject));
    QVERIFY(CoreAssetUpdateBackend::reasonText(QString::fromStdString(reject)).contains("Not more"));

    // Kinds
    CoreAssetUpdateBackend::fillRecord(CNewAsset("ALPHA#ONE", COIN, 0, 0, 0, ""), record);
    QVERIFY(record.fUnique && !record.fBurnable);
    QCOMPARE(record.ownerToken, QString("ALPHA!"));
    CoreAssetUpdateBackend::fillRecord(CNewAsset("#KYC", COIN, 0, 0, 0, ""), record);
    QVERIFY(!record.fUnique && !record.fBurnable && record.ownerToken.isEmpty());

    QVERIFY(!CoreAssetUpdateBackend::hashFromText(HASH).empty());
    QVERIFY(CoreAssetUpdateBackend::hashFromText("nothing").empty());
    for (const char* code : {"bad-asset-v2-metadata-immutable", "bad-asset-v2-permanent", "bad-asset-v2-no-change", "bad-asset-v2-not-reissuable", "bad-asset-v2-not-remintable", "bad-asset-v2-remint-amount", "bad-asset-v2-flag", "bad-asset-v2-amount", "bad-asset-v2-not-found", "bad-asset-v2-unique", "bad-asset-v2-operation", "asset-update-already-in-mempool", "bad-reissue-v1-on-v2-asset"})
        QVERIFY2(CoreAssetUpdateBackend::reasonText(code) != code, code);
}

void AssetUpdateTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("update", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1100, 720);
        test.line("metadataHash")->setText(HASH2);
        test.line("permanentHash")->setText(HASH);
        test.box("fixMetadata")->setChecked(true);
        shot(&test.page, prefix + "1-metadata");
        test.button("metadataButton")->click();
        shotBox("confirmMetadata", prefix + "2-metadata-confirm");
        test.backend.finishPrepare(1234567);
        test.page.showTab(AssetUpdatePage::TAB_BURN);
        test.line("burnAmount")->setText("25");
        shot(&test.page, prefix + "3-burn");
        test.button("burnButton")->click();
        shotBox("confirmBurn", prefix + "4-burn-confirm");
        test.backend.finishPrepare(1234567);
        test.page.showTab(AssetUpdatePage::TAB_REMINT);
        test.line("remintAmount")->setText("60");
        test.box("remintLast")->setChecked(true);
        shot(&test.page, prefix + "5-remint");
        test.page.showTab(AssetUpdatePage::TAB_METADATA);
        test.page.showAsset("OLD");
        shot(&test.page, prefix + "6-old-fixed");

        FakeUpgrade upgrade;
        upgrade.current.stage = AssetUpgradeState::Signalling;
        upgrade.current.count = 1203;
        upgrade.current.elapsed = 1500;
        upgrade.current.period = 2016;
        upgrade.current.threshold = 1815;
        AssetUpgradeDialog dialog(&upgrade);
        dialog.show();
        shot(&dialog, prefix + "7-help");
    });
}
