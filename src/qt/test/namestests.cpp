// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "namestests.h"

#include "assettesthelpers.h"

#include "qt/corenamesbackend.h"
#include "qt/namespage.h"
#include "qt/namewidgets.h"
#include "qt/qvalidatedlineedit.h"
#include "qt/sendcoinsdialog.h"
#include "qt/guiutil.h"
#include "qt/walletmodel.h"

#include "assets/names.h"
#include "chainparams.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>

using namespace AssetTest;

namespace {

// CURRENCY_UNIT is set when the program starts: no static copies of it
#define SUFFIX (QString::fromStdString(names::NameSuffix()))
#define ALICE ("ALICE" + SUFFIX)
#define BOB ("BOB" + SUFFIX)

NameInfo Info(const QString& name, const QString& address, bool fRecord, int confirmations)
{
    NameInfo info;
    info.name = name;
    info.ownerToken = name + "!";
    info.holder = "RholderAddressOf" + name.section(QChar(0x2e), 0, 0);
    info.address = fRecord ? address : info.holder;
    info.source = fRecord ? "record" : "owner";
    info.recordStatus = fRecord ? "valid" : "none";
    info.fRecord = fRecord;
    if (fRecord) {
        info.recordAddress = address;
        info.recordOther.insert("BTC", "bc1qexampleexampleexample");
    }
    info.confirmations = confirmations;
    info.fMine = true;
    return info;
}

class FakeNames : public NamesBackend
{
public:
    QList<NameInfo> mine;
    QStringList known;
    QMap<QString, NameInfo> lookups;     //!< by canonical name
    QMap<QString, QString> errors;       //!< by the text as typed
    QStringList calls;
    NameRecordDraft lastRecord;
    bool fWorking = false;
    bool fUnlock = true;

    QString suffix() const override { return SUFFIX; }
    QList<NameInfo> myNames() const override { return mine; }
    QStringList knownNames() const override { return known; }
    bool resolveNow(const QString& text, NameInfo& info, QString& error) const override
    {
        if (errors.contains(text)) {
            error = errors[text];
            return false;
        }
        const QString key = text.trimmed().toUpper();
        if (!lookups.contains(key)) {
            error = "Name not registered: " + key;
            return false;
        }
        info = lookups[key];
        return true;
    }
    void startResolve(const QString& text) override
    {
        NameInfo info;
        QString error;
        resolveNow(text, info, error);
        Q_EMIT resolved(text, info, error);
    }
    bool checkAvailable(const QString& name, QString& canonical, bool& fFree, QStringList& lookAlikes, QString& error) const override
    {
        std::string c, e;
        if (!names::ParseName(name.toStdString(), c, e)) {
            error = QString::fromStdString(e);
            return false;
        }
        canonical = QString::fromStdString(c);
        fFree = !lookups.contains(canonical);
        lookAlikes.clear();
        for (const QString& n : lookups.keys())
            if (names::AreConfusable(n.toStdString(), c))
                lookAlikes << n;
        return true;
    }
    qint64 registerCost(const QString& name) const override { return name.contains('/') ? 100 * UNIT : 500 * UNIT; }
    int recordSize(const NameRecordDraft& record, QString& error) const override
    {
        if (!record.address.isEmpty() && !record.address.startsWith("R")) {
            error = "Not an address of this network.";
            return -1;
        }
        int bytes = 4 + (record.address.isEmpty() ? 0 : 23) + (record.hash.isEmpty() ? 0 : 36);
        for (auto it = record.other.constBegin(); it != record.other.constEnd(); ++it)
            bytes += 2 + it.key().size() + 1 + it.value().size();
        if (bytes > 80) {
            error = QString("Record: %1 bytes, at most 80").arg(bytes);
            return -1;
        }
        return bytes;
    }
    bool isAddress(const QString& text) const override { return text.startsWith("R") && text.size() > 20; }
    QString newAddress() override { return "RnewAddressOfThisWallet000000000"; }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startRegister(const QString& name, const QString& to) override { return start("register " + name + " " + to); }
    bool startSetRecord(const QString& name, const NameRecordDraft& record) override { lastRecord = record; return start("record " + name); }
    bool startTransfer(const QString& name, const QString& to, bool withAsset) override { return start(QString("transfer %1 %2 %3").arg(name, to).arg(withAsset)); }
    bool isWorking() const override { return fWorking; }
    std::shared_ptr<void> unlockWallet() override { return fUnlock ? std::make_shared<int>(1) : nullptr; }
    QString formatCoins(qint64 amount) const override { return QString::number(amount / 100000000.0, 'f', 8) + " COIN"; }
    void refresh() override { Q_EMIT namesChanged(); }
    void finish(const QString& action, const QString& name, const QString& error = QString()) { fWorking = false; Q_EMIT done(action, name, "txid1", error); }
};

struct TestPage : public Widgets
{
    FakeNames backend;
    NamesPage page;

    TestPage() : Widgets(&page), page(style())
    {
        page.confirmDelay = 0;
        backend.mine << Info(ALICE, "RrecordTargetAddress0000000000000", true, 120) << Info(BOB, QString(), false, 3);
        backend.mine[1].warnings << "The owner token moved 3 block(s) ago: a recent sale or a reorganisation can change where this name points.";
        backend.lookups[ALICE] = backend.mine[0];
        backend.lookups[BOB] = backend.mine[1];
        NameInfo look = Info("AL1CE" + SUFFIX, QString(), false, 500);
        look.fMine = false;
        look.confusables << ALICE;
        look.warnings << "Registered names that look alike: " + ALICE + ". Check every character.";
        backend.lookups[look.name] = look;
        page.setBackend(&backend);
    }
};

} // namespace

void NamesTests::listTest()
{
    TestPage test;
    const QString texts = test.texts("namesTable");
    QVERIFY2(texts.contains(ALICE + " | RrecordTargetAddress0000000000000 | record | set | 120"), qPrintable(texts));
    QVERIFY2(texts.contains(BOB + " | RholderAddressOfBOB | owner token | none | 3"), qPrintable(texts));
    QVERIFY(!test.button("namesCopy")->isEnabled());
    QVERIFY(!test.find<QGroupBox>("namesRecordBox")->isEnabled());

    QVERIFY(test.select("namesTable", ALICE));
    QApplication::processEvents();
    QVERIFY(test.button("namesCopy")->isEnabled());
    const QString details = test.label("namesDetails")->text();
    QVERIFY2(details.contains("RrecordTargetAddress0000000000000") && details.contains("record of the holder") && details.contains("BTC: bc1qexample"), qPrintable(details));
    // The record form starts with what is set
    QCOMPARE(test.line("namesRecordAddress")->text(), QString("RrecordTargetAddress0000000000000"));
    QCOMPARE(test.line("namesRecordChain0")->text(), QString("BTC"));

    QVERIFY(test.select("namesTable", BOB));
    QApplication::processEvents();
    QVERIFY(test.label("namesDetailsWarning")->text().contains("moved 3 block"));
    QVERIFY(test.line("namesRecordAddress")->text().isEmpty());

    // Empty list
    test.backend.mine.clear();
    test.backend.refresh();
    QVERIFY(test.view("namesTable")->shownEmptyText().contains("Register one"));
}

void NamesTests::recordFormTest()
{
    TestPage test;
    QVERIFY(test.select("namesTable", BOB));
    QApplication::processEvents();
    QVERIFY(test.button("namesSaveRecord")->isEnabled()); // an empty record clears
    QCOMPARE(test.label("namesRecordSize")->text(), QString("4 of 80 bytes."));

    test.line("namesRecordChain0")->setText("btc");
    QVERIFY(!test.button("namesSaveRecord")->isEnabled());
    QVERIFY(test.label("namesRecordWarning")->text().contains("chain and an address"));
    test.line("namesRecordOther0")->setText("bc1qexample");
    QVERIFY(test.button("namesSaveRecord")->isEnabled());
    test.line("namesRecordAddress")->setText("RsomewhereElse0000000000000000000");
    QVERIFY(test.label("namesRecordWarning")->text().contains("not to the address that holds its owner token"));
    QVERIFY(test.label("namesRecordSize")->text().contains("of 80 bytes"));

    // Too long
    test.line("namesRecordChain1")->setText("SIS");
    test.line("namesRecordOther1")->setText(QString(50, 's'));
    QVERIFY(!test.button("namesSaveRecord")->isEnabled());
    QVERIFY(test.label("namesRecordWarning")->text().contains("at most 80"));
    test.line("namesRecordOther1")->setText("sis1x");

    // Not an address
    test.line("namesRecordAddress")->setText("xyz");
    QVERIFY(!test.button("namesSaveRecord")->isEnabled());
    test.button("namesRecordNewAddress")->click();
    QCOMPARE(test.line("namesRecordAddress")->text(), QString("RnewAddressOfThisWallet000000000"));

    // Cancel, then yes
    answerBox(QMessageBox::Cancel);
    test.button("namesSaveRecord")->click();
    QVERIFY(test.backend.calls.isEmpty());
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("namesSaveRecord")->click();
    QCOMPARE(test.backend.calls, QStringList("record " + BOB));
    QVERIFY2(question.contains("public") && question.contains("RholderAddressOfBOB"), qPrintable(question));
    QCOMPARE(test.backend.lastRecord.address, QString("RnewAddressOfThisWallet000000000"));
    QCOMPARE(test.backend.lastRecord.other.value("BTC"), QString("bc1qexample"));
    QCOMPARE(test.backend.lastRecord.other.value("SIS"), QString("sis1x"));
    QVERIFY(!test.button("namesSaveRecord")->isEnabled()); // while it works
    test.backend.finish("record", BOB);
    QVERIFY(test.label("namesRecordSize")->text().contains("Sent the record") || test.button("namesSaveRecord")->isEnabled());
}

void NamesTests::transferTest()
{
    TestPage test;
    QVERIFY(test.select("namesTable", ALICE));
    QApplication::processEvents();
    QVERIFY(!test.button("namesTransfer")->isEnabled());
    test.line("namesTransferAddress")->setText("nonsense");
    QVERIFY(!test.button("namesTransfer")->isEnabled());
    QVERIFY(test.label("namesTransferWarning")->text().contains("Not an address"));
    test.line("namesTransferAddress")->setText("RbuyerAddress000000000000000000000");
    QVERIFY(test.button("namesTransfer")->isEnabled());
    QVERIFY(test.label("namesTransferWarning")->text().contains("record stops counting"));
    test.box("namesTransferAsset")->setChecked(false);
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("namesTransfer")->click();
    QCOMPARE(test.backend.calls, QStringList("transfer " + ALICE + " RbuyerAddress000000000000000000000 0"));
    QVERIFY2(question.contains(ALICE + "!") && question.contains("can't be undone"), qPrintable(question));
    QString failure;
    answerBox(QMessageBox::Ok, &failure);
    test.backend.finish("transfer", ALICE, "insufficient funds");
    QVERIFY2(failure.contains("insufficient funds"), qPrintable(failure));
    QVERIFY(test.button("namesTransfer")->isEnabled());
}

void NamesTests::registerTest()
{
    TestPage test;
    test.page.showTab(NamesPage::TAB_REGISTER);
    QVERIFY(!test.button("namesRegister")->isEnabled());

    test.line("namesRegisterName")->setText("pay.alice" + SUFFIX.toLower());
    QVERIFY(!test.button("namesRegister")->isEnabled());
    QVERIFY(test.label("namesRegisterWarning")->text().contains("Not a name"));

    test.line("namesRegisterName")->setText("alice" + SUFFIX.toLower());
    QVERIFY(!test.button("namesRegister")->isEnabled());
    QVERIFY(test.label("namesRegisterWarning")->text().contains("registered already"));

    test.line("namesRegisterName")->setText("al1ce_x" + SUFFIX.toLower());
    QVERIFY(test.button("namesRegister")->isEnabled());
    QVERIFY(test.label("namesRegisterInfo")->text().contains("500.00000000 COIN"));

    // A look-alike of a registered name: allowed, with a warning
    test.line("namesRegisterName")->setText("8OB" + SUFFIX);
    QVERIFY(test.button("namesRegister")->isEnabled());
    QVERIFY2(test.label("namesRegisterWarning")->text().contains("look alike"), qPrintable(test.label("namesRegisterWarning")->text()));

    test.line("namesRegisterAddress")->setText("bad");
    QVERIFY(!test.button("namesRegister")->isEnabled());
    test.line("namesRegisterAddress")->clear();

    test.line("namesRegisterName")->setText(ALICE + "/pay");
    QVERIFY(test.label("namesRegisterInfo")->text().contains("100.00000000 COIN"));
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("namesRegister")->click();
    QCOMPARE(test.backend.calls, QStringList("register " + ALICE + "/PAY RnewAddressOfThisWallet000000000"));
    QVERIFY2(question.contains("burned coins can't be had back"), qPrintable(question));
    QVERIFY2(question.contains("the record of " + ALICE + " is cleared"), qPrintable(question));
    test.backend.finish("register", ALICE + "/PAY");
    QVERIFY(test.label("namesRegisterInfo")->text().contains("Sent the registration"));
}

void NamesTests::lookupTest()
{
    TestPage test;
    test.page.showTab(NamesPage::TAB_LOOKUP);
    test.line("namesLookupName")->setText("al1ce" + SUFFIX.toLower());
    test.button("namesLookup")->click();
    QVERIFY(test.label("namesLookupResult")->text().contains("RholderAddressOfAL1CE"));
    QVERIFY(test.label("namesLookupResult")->text().contains("look alike"));
    QVERIFY(test.label("namesLookupWarning")->text().contains("Check every character"));

    test.line("namesLookupName")->setText("nobody" + SUFFIX);
    test.button("namesLookup")->click();
    QVERIFY(test.label("namesLookupResult")->text().isEmpty());
    QVERIFY(test.label("namesLookupWarning")->text().contains("not registered"));
}

void NamesTests::payToFieldTest()
{
    FakeNames backend;
    backend.lookups[ALICE] = Info(ALICE, "RrecordTargetAddress0000000000000", true, 120);
    backend.lookups[ALICE].fMine = false;
    backend.known << "AL1CE" + SUFFIX;
    const QString cyrillic = QString::fromUtf8("\xD0\x90LICE") + SUFFIX;
    backend.errors[cyrillic] = "Not a name: 1 character(s) are not A-Z, 0-9 or _ although they look like it; the text looks like " + ALICE;

    QWidget host;
    QVBoxLayout* layout = new QVBoxLayout(&host);
    QValidatedLineEdit* field = new QValidatedLineEdit(&host);
    layout->addWidget(field);
    NameLookup lookup(field, &host);
    layout->addWidget(lookup.label());
    lookup.delay = 0;
    lookup.setBackend(&backend);
    host.show();

    // An address stays an address
    field->setText("RAnAddressThatIsNoName00000000000");
    QVERIFY(!lookup.isName());
    QVERIFY(!lookup.label()->isVisible());
    QCOMPARE(lookup.address(), field->text());

    // Names are typed freely (dots, 0, I, l are not base58)
    QTest::keyClicks(field, "alice" + SUFFIX.toLower());
    field->setText("alice" + SUFFIX.toLower());
    QVERIFY(lookup.isName());
    QVERIFY(lookup.isResolved());
    QCOMPARE(lookup.address(), QString("RrecordTargetAddress0000000000000"));
    QCOMPARE(lookup.info().name, ALICE);
    const QString shown = lookup.label()->text();
    QVERIFY2(shown.contains("RrecordTargetAddress0000000000000") && shown.contains("record of the holder of " + ALICE + "!"), qPrintable(shown));
    QVERIFY2(shown.contains("You sent to AL1CE" + SUFFIX + " before"), qPrintable(shown));
    QVERIFY(field->isValid());

    // A changed text is not resolved until it was looked up
    lookup.delay = 1000;
    field->setText("alice" + SUFFIX.toLower() + "/x");
    QVERIFY(lookup.isName());
    QVERIFY(!lookup.isResolved());
    QCOMPARE(lookup.address(), QString());
    lookup.delay = 0;

    // Not registered
    field->setText("nobody" + SUFFIX);
    QVERIFY(!lookup.isResolved());
    QVERIFY(lookup.label()->text().contains("not registered"));
    QCOMPARE(field->styleSheet(), QString(STYLE_INVALID)); // isValid() asks the check validator, which takes any name-shaped text

    // Text from another script that looks like a name
    field->setText(cyrillic);
    QVERIFY(lookup.isName());
    QVERIFY(!lookup.isResolved());
    QVERIFY(lookup.label()->text().contains("looks like " + ALICE));

    // The check on leaving the field accepts names and addresses only
    NameOrAddressCheckValidator check(nullptr);
    QString text = "bob" + SUFFIX;
    int pos = 0;
    QCOMPARE(check.validate(text, pos), QValidator::Acceptable);
    text = "no name";
    QVERIFY(check.validate(text, pos) != QValidator::Acceptable);
}

void NamesTests::confirmationTest()
{
    NameInfo info = Info(ALICE, QString(), false, 2);
    info.warnings << "The owner token moved 2 block(s) ago: a recent sale or a reorganisation can change where this name points.";
    const QString html = NameTexts::confirmHtml(info, QStringList("AL1CE" + SUFFIX));
    QVERIFY(html.contains("<b>" + ALICE + "</b>"));
    QVERIFY(html.contains(info.holder));
    QVERIFY(html.contains("the holder of " + ALICE + "!"));
    QVERIFY(html.contains("moved 2 block"));
    QVERIFY(html.contains("You sent to AL1CE" + SUFFIX + " before"));
    QCOMPARE(NameTexts::markDifferences("AL1CE", "ALICE"), QString("AL<u><b>1</b></u>CE"));

    SendConfirmationDialog box("Confirm", html, 0);
    box.requireCheck(NameTexts::checkText());
    QAbstractButton* yes = box.button(QMessageBox::Yes);
    QVERIFY(!yes->isEnabled());
    box.findChild<QCheckBox*>("confirmRequiredCheck")->setChecked(true);
    QVERIFY(yes->isEnabled());
    box.findChild<QCheckBox*>("confirmRequiredCheck")->setChecked(false);
    QVERIFY(!yes->isEnabled());
}

void NamesTests::paymentRequestTest()
{
    // A link with a name: parsed as it is; the send page looks it up and asks for the tick like a typed name
    SendCoinsRecipient rcp;
    QVERIFY(GUIUtil::parseRavenURI("raven:alice" + SUFFIX.toLower() + "?amount=1.5&label=Alice", &rcp));
    QCOMPARE(rcp.address, "alice" + SUFFIX.toLower());
    QCOMPARE(rcp.amount, (qint64)150000000);
    QVERIFY(names::LooksLikeName(rcp.address.toStdString()));
    QVERIFY(GUIUtil::parseRavenURI("raven:" + ALICE + "/PAY", &rcp));
    QCOMPARE(rcp.address, ALICE + "/PAY");
    SendCoinsRecipient info;
    info.address = ALICE;
    QCOMPARE(GUIUtil::formatRavenURI(info), "raven:" + ALICE);

    // The page asks for a request of the chosen name
    TestPage test;
    QVERIFY(!test.button("namesPaymentRequest")->isEnabled());
    QStringList asked;
    QObject::connect(&test.page, &NamesPage::paymentRequestRequested, [&asked](const QString& name) { asked << name; });
    QVERIFY(test.select("namesTable", BOB));
    QApplication::processEvents();
    test.button("namesPaymentRequest")->click();
    QCOMPARE(asked, QStringList(BOB));
}

void NamesTests::rowLayoutTest()
{
    // The row label stays next to the field when the text under it grows
    QWidget host;
    QGridLayout* grid = new QGridLayout(&host);
    QLabel* rowLabel = new QLabel("Pay &To:", &host);
    QValidatedLineEdit* field = new QValidatedLineEdit(&host);
    QHBoxLayout* payToRow = new QHBoxLayout();
    payToRow->addWidget(field);
    grid->addWidget(rowLabel, 0, 0);
    grid->addLayout(payToRow, 0, 1);
    grid->addWidget(new QLineEdit(&host), 1, 1);
    FakeNames backend;
    NameInfo info = Info(ALICE, QString(), false, 1);
    info.warnings << "one" << "two" << "three";
    backend.lookups[ALICE] = info;
    NameLookup lookup(field, &host);
    lookup.delay = 0;
    lookup.placeUnder(grid, payToRow);
    lookup.setBackend(&backend);
    host.resize(700, 300);
    host.show();
    field->setText(ALICE);
    QApplication::processEvents();
    QVERIFY(lookup.label()->isVisible());
    QVERIFY(lookup.label()->geometry().top() >= field->geometry().bottom());
    QVERIFY2(qAbs(rowLabel->geometry().center().y() - field->geometry().center().y()) <= 3,
        qPrintable(QString("label %1, field %2").arg(rowLabel->geometry().center().y()).arg(field->geometry().center().y())));
    QVERIFY(lookup.label()->geometry().top() - field->geometry().bottom() <= 8);
}

void NamesTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1000, 800);
    test.page.show();
    test.select("namesTable", ALICE);
    for (int tab = NamesPage::TAB_MINE; tab <= NamesPage::TAB_REGISTER; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
}

void NamesTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 900);
        test.page.show();
        test.select("namesTable", BOB);
        QApplication::processEvents();
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(NamesPage::TAB_REGISTER);
        test.line("namesRegisterName")->setText("8OB" + SUFFIX);
        QCOMPARE(contrastProblem(&test.page), QString());
    });
}

void NamesTests::coreTest()
{
    SelectParams(CBaseChainParams::REGTEST);
    UniValue obj(UniValue::VOBJ);
    obj.pushKV("name", ALICE.toStdString());
    obj.pushKV("owner_token", (ALICE + "!").toStdString());
    obj.pushKV("address", "Rrecord");
    obj.pushKV("source", "record");
    obj.pushKV("holder", "Rholder");
    obj.pushKV("holder_is_mine", UniValue(true));
    obj.pushKV("confirmations", 7);
    obj.pushKV("pending_move", UniValue(false));
    obj.pushKV("record_status", "valid");
    UniValue record(UniValue::VOBJ);
    record.pushKV("address", "Rrecord");
    UniValue x(UniValue::VOBJ);
    x.pushKV("BTC", "bc1q");
    record.pushKV("xaddr", x);
    record.pushKV("ipfs_hash", "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E");
    obj.pushKV("record", record);
    UniValue conf(UniValue::VARR);
    conf.push_back(("AL1CE" + SUFFIX).toStdString());
    obj.pushKV("confusable_with", conf);
    UniValue warn(UniValue::VARR);
    warn.push_back("w1");
    obj.pushKV("warnings", warn);
    const NameInfo info = CoreNamesBackend::infoFromJSON(obj);
    QCOMPARE(info.name, ALICE);
    QVERIFY(info.fromRecord());
    QVERIFY(info.fMine);
    QCOMPARE(info.confirmations, 7);
    QCOMPARE(info.recordAddress, QString("Rrecord"));
    QCOMPARE(info.recordOther.value("BTC"), QString("bc1q"));
    QCOMPARE(info.recordHash, QString("QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"));
    QCOMPARE(info.confusables, QStringList("AL1CE" + SUFFIX));
    QCOMPARE(info.warnings, QStringList("w1"));

    NameRecordDraft draft;
    draft.other.insert("BTC", "bc1q");
    draft.hash = "bf50cb9a63be0019171456252989a459a7d0a5f494735278290079d22ab704a2";
    const UniValue json = CoreNamesBackend::recordToJSON(draft);
    QCOMPARE(QString::fromStdString(json.write()), QString("{\"xaddr\":{\"BTC\":\"bc1q\"},\"txid\":\"bf50cb9a63be0019171456252989a459a7d0a5f494735278290079d22ab704a2\"}"));

    CoreNamesBackend backend;
    QCOMPARE(backend.suffix(), SUFFIX);
    QCOMPARE(backend.registerCost(ALICE), (qint64)500 * UNIT);
    QCOMPARE(backend.registerCost(ALICE + "/PAY"), (qint64)100 * UNIT);
    QCOMPARE(backend.registerCost("nope"), (qint64)0);
    QString error;
    QCOMPARE(backend.recordSize(NameRecordDraft(), error), 4);
    NameRecordDraft bad;
    bad.address = "nonsense";
    QCOMPARE(backend.recordSize(bad, error), -1);
    QVERIFY(!error.isEmpty());
}

void NamesTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("names", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1100, 900);
        test.page.show();
        test.select("namesTable", ALICE);
        shot(&test.page, prefix + "1-my-names");
        test.select("namesTable", BOB);
        test.line("namesRecordChain0")->setText("BTC");
        test.line("namesRecordOther0")->setText("bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq");
        test.line("namesTransferAddress")->setText("RbuyerAddress000000000000000000000");
        shot(&test.page, prefix + "2-record-and-transfer");
        shotBox("confirmNameRecord", prefix + "3-confirm-record");
        test.button("namesSaveRecord")->click();
        test.backend.fWorking = false;
        test.page.showTab(NamesPage::TAB_LOOKUP);
        test.line("namesLookupName")->setText("al1ce" + SUFFIX.toLower());
        test.button("namesLookup")->click();
        shot(&test.page, prefix + "4-look-up");
        test.page.showTab(NamesPage::TAB_REGISTER);
        test.line("namesRegisterName")->setText("8OB" + SUFFIX);
        shot(&test.page, prefix + "5-register");

        // The send confirmation of a name
        NameInfo info = Info(ALICE, "RrecordTargetAddress0000000000000", true, 12);
        info.warnings << "The owner token moved 12 block(s) ago: a recent sale or a reorganisation can change where this name points.";
        SendConfirmationDialog box(QObject::tr("Confirm send coins"), QObject::tr("Are you sure you want to send?") + "<br /><br />" +
            QObject::tr("%1 to %2").arg("<b>10.00 COIN</b>", NameTexts::confirmHtml(info, QStringList("AL1CE" + SUFFIX))), 0);
        box.setObjectName("confirmNameSend");
        box.requireCheck(NameTexts::checkText());
        shotBox("confirmNameSend", prefix + "6-confirm-send");
        box.exec();
    });
}
