// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "vaultstests.h"

#include "assettesthelpers.h"

#include "qt/corevaultsbackend.h"
#include "qt/guiutil.h"
#include "qt/vaultspage.h"

#include "assets/assets.h"
#include "base58.h"
#include "key.h"
#include "script/standard.h"
#include "test/test_raven.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QClipboard>

using namespace AssetTest;

namespace {

/** A backend without a node. Addresses are valid if they start with "R" or "J"; "J" are vaults. */
class FakeVaults : public VaultsBackend
{
public:
    AssetFeatureStatus currentStatus;
    QList<VaultEntry> vaultList;
    QList<VaultKey> keyList;
    QList<VaultSource> sourceList;
    bool fHolders = true;
    bool fWorking = false;
    bool fLocked = false;
    bool fUnlock = true;
    bool fPsbt = false;
    QStringList calls;
    std::weak_ptr<void> unlockHandle;
    int lastRequired = 0;
    QStringList lastNames;
    VaultDeposit lastDeposit;
    VaultSpend lastSpend;
    VaultTransaction lastTransaction;
    QString lastText;

    AssetFeatureStatus status() const override { return currentStatus; }
    int maxTokens() const override { return 15; }
    bool knowsHolders() const override { return fHolders; }
    QList<VaultEntry> vaults() const override { return vaultList; }
    QList<VaultKey> keys() const override { return keyList; }
    QList<VaultSource> sources() const override { return sourceList; }
    bool isTokenName(const QString& name) const override { return name.endsWith("!") || name.contains("#"); }
    bool isValidAddress(const QString& address) const override { return address.startsWith("R") || address.startsWith("J"); }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startPreview(int required, const QStringList& names) override { lastRequired = required; lastNames = names; return start("preview"); }
    bool startAdd(int required, const QStringList& names, const QString& label) override { lastRequired = required; lastNames = names; lastText = label; return start("add"); }
    bool startDeposit(const VaultDeposit& deposit) override { lastDeposit = deposit; return start("deposit"); }
    bool startSendDeposit() override { return start("send deposit"); }
    bool startSpend(const VaultSpend& spend) override { lastSpend = spend; return start("spend"); }
    bool startProposal(const VaultSpend& spend) override { lastSpend = spend; return start("proposal"); }
    bool startFindTokens(const QStringList& names) override { lastNames = names; return start("find"); }
    bool startReview(const QString& text) override { lastText = text; return start("review"); }
    bool startSign(const VaultTransaction& transaction) override { lastTransaction = transaction; return start("sign"); }
    bool startCombine(const VaultTransaction& transaction, const QString& text) override { lastTransaction = transaction; lastText = text; return start("combine"); }
    bool startSend(const VaultTransaction& transaction) override { lastTransaction = transaction; return start("send"); }
    bool startRescan(int height) override { return start(QString("rescan %1").arg(height)); }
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
    bool hasPsbt() const override { return fPsbt; }

    void changed() { Q_EMIT statusChanged(); }
    void finishPreview(const QString& address, const QStringList& warnings = QStringList(), const QString& error = QString()) { fWorking = false; Q_EMIT previewReady(lastRequired, lastNames, address, warnings, error); }
    void finishAdd(const QString& address, const QString& error = QString()) { fWorking = false; Q_EMIT added(address, error); }
    void finishDeposit(qint64 fee, const QString& error = QString()) { fWorking = false; Q_EMIT depositReady(lastDeposit, fee, error); }
    void finishSendDeposit(const QString& error = QString()) { fWorking = false; Q_EMIT depositSent(lastDeposit, "txid", error); }
    void finishSpend(const VaultTransaction& transaction, const QString& error = QString()) { fWorking = false; Q_EMIT spendReady(lastSpend, transaction, error); }
    void finishProposal(const VaultTransaction& transaction, const QString& error = QString()) { fWorking = false; Q_EMIT proposalReady(lastSpend, transaction, error); }
    void finishFind(const QMap<QString, QString>& places, const QString& error = QString()) { fWorking = false; Q_EMIT tokensFound(places, error); }
    void finishReview(const VaultTransaction& transaction, const QString& error = QString()) { fWorking = false; Q_EMIT reviewReady(transaction, error); }
    void finishSign(const VaultTransaction& transaction, const QString& error = QString()) { fWorking = false; Q_EMIT signedReady(transaction, error); }
    void finishSend(const QString& error = QString()) { fWorking = false; Q_EMIT sent("sent-txid", error); }
    void finishRescan(const QString& error = QString()) { fWorking = false; Q_EMIT rescanned(error); }
};

VaultToken Token(const QString& name, VaultToken::Place place, const QString& address = QString())
{
    VaultToken token;
    token.name = name;
    token.place = place;
    token.address = address;
    return token;
}

VaultContent Content(const QString& asset, qint64 amount, int units = 8)
{
    VaultContent content;
    content.asset = asset;
    content.amount = amount;
    content.units = units;
    content.outputs = 2;
    return content;
}

VaultEntry Vault(const QString& address, const QString& label, int required, const QList<VaultToken>& tokens, const QList<VaultContent>& contents, bool fOpens)
{
    VaultEntry vault;
    vault.address = address;
    vault.label = label;
    vault.preimage = "01" + address;
    vault.required = required;
    vault.tokens = tokens;
    vault.contents = contents;
    vault.fOpens = fOpens;
    return vault;
}

VaultSource Source(const QString& asset, int units, qint64 available)
{
    VaultSource source;
    source.asset = asset;
    source.units = units;
    source.available = available;
    return source;
}

VaultTransaction::Input Input(const QString& outpoint, const QString& address, const QString& asset, qint64 amount, bool fVault, bool fMine, bool fKey)
{
    VaultTransaction::Input input;
    input.outpoint = outpoint;
    input.address = address;
    input.asset = asset;
    input.amount = amount;
    input.fVault = fVault;
    input.fMine = fMine;
    input.fKey = fKey;
    if (fVault) {
        input.required = 2;
        input.names = QStringList({"ALPHA!", "BETA!", "GAMMA!"});
        input.moved = QStringList({"ALPHA!", "BETA!"});
        input.fAuthorised = true;
    }
    return input;
}

VaultTransaction::Output Output(const QString& address, const QString& asset, qint64 amount, bool fMine)
{
    VaultTransaction::Output output;
    output.address = address;
    output.asset = asset;
    output.amount = amount;
    output.fMine = fMine;
    output.fVault = address.startsWith("J");
    return output;
}

/** Two vault inputs, one key of this wallet and one of somebody else */
VaultTransaction Transaction(bool fComplete)
{
    VaultTransaction transaction;
    transaction.hex = "abcd";
    transaction.text = "proposal";
    transaction.txid = "txid";
    transaction.inputs << Input("a:0", "Rmine", "ALPHA!", UNIT, false, true, true) << Input("b:1", "Rtheirs", "BETA!", UNIT, false, false, true)
                       << Input("c:0", "Jcouncil", "", 40 * UNIT, true, false, false) << Input("d:0", "Jcouncil", "GOLD", 5 * UNIT, true, false, false);
    transaction.outputs << Output("Rpaid", "", 30 * UNIT, false) << Output("Rnew", "ALPHA!", UNIT, true) << Output("Rtheirs", "BETA!", UNIT, false)
                        << Output("Jcouncil", "", 9 * UNIT, false) << Output("Jcouncil", "GOLD", 5 * UNIT, false);
    transaction.fee = UNIT;
    transaction.fComplete = fComplete;
    return transaction;
}

struct TestPage : public Widgets
{
    FakeVaults backend;
    VaultsPage page;

    TestPage() : Widgets(&page), page(style())
    {
        page.confirmDelay = 0;
        backend.vaultList << Vault("Jsingle", "", 1, {Token("ALPHA!", VaultToken::Here, "Rmine")}, {Content("", 25 * UNIT), Content("GOLD", 700 * UNIT, 2)}, true)
                          << Vault("Jempty", "", 1, {Token("BRAVO#KEY", VaultToken::Here, "Rmine")}, {}, true)
                          << Vault("Jcouncil", "Council", 2, {Token("ALPHA!", VaultToken::Here, "Rmine"), Token("BETA!", VaultToken::Elsewhere, "Rtheirs"), Token("GAMMA!", VaultToken::Elsewhere)}, {Content("", 40 * UNIT), Content("GOLD", 5 * UNIT, 2)}, false)
                          << Vault("Jinner", "Chained", 1, {Token("DELTA!", VaultToken::InVault, "Jsingle")}, {Content("", UNIT)}, true);
        VaultKey key;
        key.name = "ALPHA!";
        key.outpoint = "a:0";
        backend.keyList << key;
        key.name = "BRAVO#KEY";
        key.fUnique = true;
        key.outpoint = "e:1";
        backend.keyList << key;
        backend.sourceList << Source("", 8, 100 * UNIT) << Source("ALPHA!", 0, UNIT) << Source("BRAVO#KEY", 0, UNIT) << Source("GOLD", 2, 50 * UNIT);
        page.setBackend(&backend);
    }
    void fillSpend(const QString& vault, const QString& asset, const QString& amount, const QString& to = "Rpaid")
    {
        page.showTab(VaultsPage::TAB_SPEND);
        QVERIFY(choose("spendVault", vault));
        QVERIFY(choose("spendAsset", asset.isEmpty() ? " " : asset));
        line("spendAmount")->setText(amount);
        line("spendTo")->setText(to);
    }
};

} // namespace

void VaultsTests::initTestCase()
{
    qRegisterMetaType<VaultTransaction>("VaultTransaction");
    qRegisterMetaType<VaultSpend>("VaultSpend");
    qRegisterMetaType<VaultDeposit>("VaultDeposit");
}

void VaultsTests::statesTest()
{
    TestPage test;
    QVERIFY(test.page.banner()->text().isEmpty());
    QCOMPARE(test.view("vaultView")->model()->rowCount(), 3);

    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, "not active");
    test.backend.changed();
    QCOMPARE(test.page.banner()->text(), QString("not active"));
    QVERIFY(!test.page.tabs()->isEnabled());
    QCOMPARE(test.view("vaultView")->model()->rowCount(), 0);
    for (const char* name : {"buttonCreate", "buttonDeposit", "buttonReviewSpend", "buttonProposal", "buttonSendSpend", "buttonReview", "buttonSign", "buttonSendCosign", "buttonRescan"})
        QVERIFY2(!test.button(name)->isEnabled(), name);
    QCOMPARE(test.label("depositText")->text(), QString("not active"));

    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.vaultList.clear();
    test.backend.changed();
    QVERIFY(!test.view("vaultView")->shownEmptyText().isEmpty());
    QVERIFY(test.label("depositText")->text().contains("no token-controlled address"));
    QVERIFY(!test.label("spendText")->text().isEmpty());
}

void VaultsTests::listTest()
{
    TestPage test;
    const QString texts = test.texts("vaultView");
    QVERIFY(texts.contains("Council | 40.00000000 COIN, 5.00 GOLD | 2 of ALPHA!, BETA!, GAMMA! | Holds 1 of the 2 needed"));
    QVERIFY(texts.contains("ALPHA! | 25.00000000 COIN, 700.00 GOLD | ALPHA! | Can open it"));
    // Vaults of single tokens are there without anybody having made them
    QVERIFY(!texts.contains("BRAVO#KEY"));
    test.box("showEmpty")->setChecked(true);
    QVERIFY(test.texts("vaultView").contains("BRAVO#KEY | Empty"));
    test.box("showEmpty")->setChecked(false);

    // Who holds what
    QVERIFY(test.select("vaultView", "Jcouncil"));
    QString details = test.label("vaultDetails")->text();
    QVERIFY(details.contains("2 of these 3 tokens"));
    QVERIFY(details.contains("ALPHA!: in this wallet, at Rmine"));
    QVERIFY(details.contains("BETA!: held by Rtheirs"));
    QVERIFY(details.contains("GAMMA!: not in this wallet"));
    QVERIFY(!details.contains("asset index"));
    QVERIFY(details.contains("Holds 40.00000000 COIN (outputs: 2)"));
    QVERIFY(details.contains("Keep a backup"));
    test.backend.fHolders = false;
    Q_EMIT test.backend.vaultsChanged();
    QVERIFY(test.label("vaultDetails")->text().contains("asset index"));
    QVERIFY(test.select("vaultView", "Jinner"));
    QVERIFY(test.label("vaultDetails")->text().contains("DELTA!: in the token-controlled address Jsingle"));
    QVERIFY(!test.label("vaultDetails")->text().contains("Keep a backup"));

    // The selection stays with its vault
    test.backend.vaultList.removeFirst();
    Q_EMIT test.backend.vaultsChanged();
    QVERIFY(test.label("vaultDetails")->text().contains("Address: Jinner"));

    // Search, also by what is in it
    test.line("vaultText")->setText("gold");
    QCOMPARE(test.view("vaultView")->model()->rowCount(), 1);
    test.line("vaultText")->setText("nothing like this");
    QVERIFY(test.view("vaultView")->shownEmptyText().contains("search"));
}

void VaultsTests::backupTest()
{
    TestPage test;
    QVERIFY(!test.button("buttonCopyBackup")->isEnabled());
    QVERIFY(test.select("vaultView", "Jcouncil"));
    test.button("buttonCopyBackup")->click();
    const QString text = QApplication::clipboard()->text();
    for (const QString& part : {"Council", "Jcouncil", "Tokens needed: 2", "ALPHA! BETA! GAMMA!", "01Jcouncil"})
        QVERIFY2(text.contains(part), qPrintable(part));
    test.button("buttonCopyAddress")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("Jcouncil"));

    // The buttons lead to the forms, with the vault filled in
    test.button("buttonDepositVault")->click();
    QCOMPARE(test.page.tabs()->currentIndex(), (int)VaultsPage::TAB_DEPOSIT);
    QCOMPARE(test.combo("depositVault")->currentData().toString(), QString("Jcouncil"));
    test.button("buttonSpendVault")->click();
    QCOMPARE(test.combo("spendVault")->currentData().toString(), QString("Jcouncil"));
}

void VaultsTests::createTest()
{
    TestPage test;
    test.page.showTab(VaultsPage::TAB_CREATE);
    test.combo("createTemplate")->setCurrentIndex(VaultsPage::COUNCIL);
    QVERIFY(!test.button("buttonCreate")->isEnabled());
    QPlainTextEdit* tokens = test.find<QPlainTextEdit>("createTokens");
    tokens->setPlainText("GAMMA!");
    QVERIFY(test.label("createText")->text().contains("at least two"));
    tokens->setPlainText("GAMMA!\nGAMMA!");
    QVERIFY(test.label("createText")->text().contains("twice"));
    tokens->setPlainText("GAMMA!\nGOLD");
    QVERIFY(test.label("createText")->text().contains("GOLD"));
    test.find<QSpinBox>("createRequired")->setValue(3);
    tokens->setPlainText("GAMMA!\nALPHA!");
    QVERIFY(test.label("createText")->text().contains("only 2"));
    QVERIFY(test.backend.calls.isEmpty());

    // The address is worked out, for what the form says at last
    test.find<QSpinBox>("createRequired")->setValue(2);
    QCOMPARE(test.backend.lastNames, QStringList({"ALPHA!", "GAMMA!"}));
    QCOMPARE(test.backend.lastRequired, 2);
    tokens->appendPlainText("ZETA!"); // while it works
    test.backend.finishPreview("Jold");
    QVERIFY(test.label("createAddress")->text().isEmpty());
    QCOMPARE(test.backend.lastNames, QStringList({"ALPHA!", "GAMMA!", "ZETA!"}));
    test.backend.finishPreview("Jnew");
    QCOMPARE(test.label("createAddress")->text(), QString("Jnew"));
    QVERIFY(test.button("buttonCreate")->isEnabled());

    // Asked first, and nothing is done without a yes
    QString text;
    answerBox(QMessageBox::Cancel, &text);
    test.button("buttonCreate")->click();
    QVERIFY(text.contains("Jnew"));
    QVERIFY(text.contains("2 of ALPHA!, GAMMA!, ZETA!"));
    QVERIFY(text.contains("backup"));
    QVERIFY(!test.backend.calls.contains("add"));
    test.line("createLabel")->setText("Board");
    answerBox(QMessageBox::Yes);
    test.button("buttonCreate")->click();
    QCOMPARE(test.backend.calls.last(), QString("add"));
    QCOMPARE(test.backend.lastText, QString("Board"));
    test.backend.vaultList << Vault("Jnew", "Board", 2, {Token("ALPHA!", VaultToken::Here), Token("GAMMA!", VaultToken::Elsewhere), Token("ZETA!", VaultToken::Elsewhere)}, {}, false);
    test.backend.finishAdd("Jnew");
    QVERIFY(test.label("createText")->text().startsWith("Added"));
    QVERIFY(!test.button("buttonCreate")->isEnabled()); // it is known now
    QVERIFY(test.texts("vaultView").contains("Board | Empty")); // made on purpose, so shown although empty
    QVERIFY(test.label("vaultDetails")->text().contains("Jnew"));

    // A core that refuses
    tokens->setPlainText("ALPHA!\nBETA!");
    test.backend.finishPreview("", QStringList(), "not valid");
    QVERIFY(test.label("createText")->text().contains("not valid"));
    QVERIFY(!test.button("buttonCreate")->isEnabled());
}

void VaultsTests::treasurerTest()
{
    TestPage test;
    test.page.showTab(VaultsPage::TAB_CREATE);
    test.combo("createTemplate")->setCurrentIndex(VaultsPage::TREASURER);
    QCOMPARE(test.combo("createToken")->count(), 1); // only unique assets
    test.combo("createToken")->setEditText("BRAVO!");
    QVERIFY(test.label("createText")->text().contains("unique asset"));
    test.combo("createToken")->setEditText("BRAVO/SUB#KEY");
    QCOMPARE(test.backend.lastNames, QStringList({"BRAVO/SUB!", "BRAVO/SUB#KEY"}));
    QCOMPARE(test.backend.lastRequired, 1);
    test.backend.finishPreview("J1");
    test.box("createWithOwner")->setChecked(false);
    QCOMPARE(test.backend.lastNames, QStringList("BRAVO/SUB#KEY"));
    test.backend.finishPreview("J2");
    QVERIFY(test.label("createHelp")->text().contains("lost"));

    // One token alone has a vault already; it can be given a name
    test.combo("createTemplate")->setCurrentIndex(VaultsPage::SINGLE_OWNER);
    test.combo("createToken")->setEditText("BRAVO#KEY");
    test.backend.finishPreview("Jempty");
    QVERIFY(test.button("buttonCreate")->isEnabled());
    test.combo("createToken")->setEditText("ALPHA!");
    test.backend.finishPreview("Jsingle");
    QVERIFY(!test.button("buttonCreate")->isEnabled());
    QVERIFY(test.label("createText")->text().contains("knows this token-controlled address"));
}

void VaultsTests::unissuedTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(VaultsPage::TAB_CREATE);
    test.combo("createToken")->setEditText("FREE!");
    test.backend.finishPreview("Jfree", QStringList("FREE! is not issued on this chain"));
    QVERIFY(test.label("createWarning")->isVisible());
    QVERIFY(test.label("createWarning")->text().contains("Whoever issues"));
    // A deposit to it is refused
    test.backend.vaultList << Vault("Jfree", "Free", 1, {Token("FREE!", VaultToken::NotIssued)}, {}, false);
    Q_EMIT test.backend.vaultsChanged();
    QVERIFY(test.choose("depositVault", "Jfree"));
    test.line("depositAmount")->setText("1");
    QVERIFY(test.label("depositText")->text().contains("not issued"));
    QVERIFY(!test.button("buttonDeposit")->isEnabled());
}

void VaultsTests::depositTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(VaultsPage::TAB_DEPOSIT);
    QVERIFY(test.choose("depositVault", "Jsingle"));
    QVERIFY(test.choose("depositAsset", "GOLD"));
    QVERIFY(test.label("depositText")->text().contains("amount"));
    test.line("depositAmount")->setText("1.234");
    QVERIFY(test.label("depositText")->text().contains("2 decimals"));
    test.line("depositAmount")->setText("50.01");
    QVERIFY(test.label("depositText")->text().contains("50.00"));
    test.line("depositAmount")->setText("12.50");
    QVERIFY(test.button("buttonDeposit")->isEnabled());
    QVERIFY(!test.label("depositWarning")->isVisible());

    // The wallet isn't unlocked for somebody who doesn't want to
    test.backend.fUnlock = false;
    test.button("buttonDeposit")->click();
    QVERIFY(test.backend.calls.isEmpty());
    test.backend.fUnlock = true;
    test.button("buttonDeposit")->click();
    QCOMPARE(test.backend.lastDeposit.vault, QString("Jsingle"));
    QCOMPARE(test.backend.lastDeposit.asset, QString("GOLD"));
    QCOMPARE(test.backend.lastDeposit.amount, (qint64)1250000000);
    QVERIFY(!test.button("buttonDeposit")->isEnabled());

    QString text;
    answerBox(QMessageBox::Cancel, &text);
    test.backend.finishDeposit(1234567);
    QVERIFY(text.contains("12.50 GOLD"));
    QVERIFY(text.contains("Jsingle"));
    QVERIFY(text.contains("0.01234567 COIN"));
    QVERIFY(test.backend.unlockHandle.expired());
    QCOMPARE(test.backend.calls.last(), QString("deposit"));

    test.button("buttonDeposit")->click();
    answerBox(QMessageBox::Yes);
    test.backend.finishDeposit(1234567);
    QCOMPARE(test.backend.calls.last(), QString("send deposit"));
    QVERIFY(!test.backend.unlockHandle.expired());
    test.backend.finishSendDeposit();
    QVERIFY(test.backend.unlockHandle.expired());
    QVERIFY(test.label("depositText")->text().contains("Sent: txid"));
    QVERIFY(test.line("depositAmount")->text().isEmpty());

    // Coins, and a vault that this wallet can't open alone
    QVERIFY(test.choose("depositAsset", " "));
    QVERIFY(test.choose("depositVault", "Jcouncil"));
    test.line("depositAmount")->setText("1.5");
    QVERIFY(test.label("depositWarning")->text().contains("can't open"));
    test.button("buttonDeposit")->click();
    QCOMPARE(test.backend.lastDeposit.asset, QString());
    // The form changes meanwhile: nothing is asked or sent
    test.line("depositAmount")->setText("2.5");
    test.backend.finishDeposit(1);
    QCOMPARE(test.backend.calls.last(), QString("deposit"));
    QVERIFY(test.backend.unlockHandle.expired());
    // An error of the core
    test.button("buttonDeposit")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishDeposit(0, "no funds");
    QVERIFY(text.contains("no funds"));
}

void VaultsTests::selfLockTest()
{
    TestPage test;
    test.page.showTab(VaultsPage::TAB_DEPOSIT);
    // The only key into its own vault: never
    QVERIFY(test.choose("depositVault", "Jsingle"));
    QVERIFY(test.choose("depositAsset", "ALPHA!"));
    test.line("depositAmount")->setText("1");
    QVERIFY(test.label("depositText")->text().contains("never be opened"));
    QVERIFY(!test.button("buttonDeposit")->isEnabled());
    // One of three where two are enough: possible, with a warning
    QVERIFY(test.choose("depositVault", "Jcouncil"));
    QVERIFY(test.button("buttonDeposit")->isEnabled());
    QVERIFY(test.label("depositWarning")->text().contains("is a token"));
    QVERIFY(test.label("depositWarning")->text().contains("opens the token-controlled address ALPHA!"));
    // Not if another one is in there already
    test.backend.vaultList[2].tokens[1] = Token("BETA!", VaultToken::InVault, "Jcouncil");
    Q_EMIT test.backend.vaultsChanged();
    QVERIFY(!test.button("buttonDeposit")->isEnabled());
    // What only the wallet can see, a ring of vaults, it refuses itself
    QVERIFY(test.choose("depositVault", "Jinner"));
    QVERIFY(test.button("buttonDeposit")->isEnabled());
    test.button("buttonDeposit")->click();
    QString text;
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishDeposit(0, "would lock it for ever");
    QVERIFY(text.contains("for ever"));
}

void VaultsTests::spendTest()
{
    TestPage test;
    test.page.show();
    test.fillSpend("Jsingle", "GOLD", "");
    QVERIFY(test.label("spendText")->text().contains("amount"));
    test.line("spendAmount")->setText("700.01");
    QVERIFY(test.label("spendText")->text().contains("700.00 GOLD"));
    test.line("spendAmount")->setText("7");
    test.line("spendTo")->setText("nowhere");
    QVERIFY(test.label("spendText")->text().contains("not an address"));
    test.line("spendTo")->setText("Rpaid");
    QVERIFY(test.button("buttonReviewSpend")->isEnabled());
    QVERIFY(!test.button("buttonSendSpend")->isEnabled()); // nothing is sent that wasn't shown

    test.button("buttonReviewSpend")->click();
    QCOMPARE(test.backend.lastSpend.amount, 7 * UNIT);
    VaultTransaction transaction = Transaction(true);
    test.backend.finishSpend(transaction);
    QVERIFY(test.backend.unlockHandle.expired());
    // The exact list: every vault input, with the tokens that authorise it
    const QString list = test.texts("spendView");
    QCOMPARE(test.view("spendView")->model()->rowCount(), 9);
    QVERIFY(list.startsWith("Out of a token-controlled address | 40.00000000 COIN | Jcouncil | Needs 2 of ALPHA!, BETA!, GAMMA!. Moved here: ALPHA!, BETA!\nOut of a token-controlled address | 5.00000000 GOLD | Jcouncil"));
    QVERIFY(list.contains("Token of this wallet | 1.00000000 ALPHA!"));
    QVERIFY(list.contains("Token of another holder | 1.00000000 BETA!"));
    QVERIFY(list.contains("To somebody else | 30.00000000 COIN | Rpaid"));
    QVERIFY(list.contains("Into a token-controlled address | 9.00000000 COIN | Jcouncil"));
    QVERIFY(test.label("spendViewSummary")->text().contains("Token-controlled inputs: 2. Fee: 1.00000000 COIN"));
    // It takes a token out of a vault that isn't the one of the form
    QVERIFY(test.label("spendWarning")->text().contains("Jcouncil"));

    QString text;
    answerBox(QMessageBox::Cancel, &text);
    test.button("buttonSendSpend")->click();
    QVERIFY(text.contains("From Jcouncil:"));
    QVERIFY(text.contains("40.00000000 COIN"));
    QVERIFY(text.contains("To Rpaid:"));
    QVERIFY(text.contains("ALPHA!, BETA! move"));
    QVERIFY(text.contains("every token-controlled input"));
    QCOMPARE(test.backend.calls.last(), QString("spend"));
    answerBox(QMessageBox::Yes);
    test.button("buttonSendSpend")->click();
    QCOMPARE(test.backend.calls.last(), QString("send"));
    QCOMPARE(test.backend.lastTransaction.hex, transaction.hex); // exactly what was shown
    test.backend.finishSend();
    QVERIFY(test.label("spendText")->text().contains("sent-txid"));
    QCOMPARE(test.view("spendView")->model()->rowCount(), 0);

    // Sending a token out of a vault that opens another vault
    test.backend.vaultList[0].contents << Content("DELTA!", UNIT, 0);
    Q_EMIT test.backend.vaultsChanged();
    test.fillSpend("Jsingle", "DELTA!", "1");
    QVERIFY(test.label("spendWarning")->text().contains("DELTA! opens the token-controlled address Chained"));

    // A very long list is cut in the question, not on the page
    test.fillSpend("Jsingle", "", "1");
    test.button("buttonReviewSpend")->click();
    for (int i = 0; i < 100; i++)
        transaction.inputs << Input(QString("x:%1").arg(i), "Jsingle", "", UNIT, true, false, false);
    test.backend.finishSpend(transaction);
    QCOMPARE(test.view("spendView")->model()->rowCount(), 109);
    answerBox(QMessageBox::Cancel, &text);
    test.button("buttonSendSpend")->click();
    QVERIFY(text.contains("Further inputs:"));
    QVERIFY(text.contains("140.00000000 COIN"));
    QVERIFY(text.size() < 6000);

    // All of the coins: the fee has to come from elsewhere
    test.fillSpend("Jsingle", "", "1");
    test.button("buttonSpendAll")->click();
    QCOMPARE(test.line("spendAmount")->text(), QString("25.00000000"));
    QVERIFY(test.box("spendFeeFromWallet")->isChecked());
}

void VaultsTests::preparedTest()
{
    // What was shown only counts while the form is the same
    TestPage test;
    test.fillSpend("Jsingle", "GOLD", "7");
    test.button("buttonReviewSpend")->click();
    test.line("spendAmount")->setText("8"); // meanwhile
    test.backend.finishSpend(Transaction(true));
    QCOMPARE(test.view("spendView")->model()->rowCount(), 0);
    QVERIFY(!test.button("buttonSendSpend")->isEnabled());

    test.button("buttonReviewSpend")->click();
    test.backend.finishSpend(Transaction(true));
    QVERIFY(test.button("buttonSendSpend")->isEnabled());
    test.box("spendFeeFromWallet")->setChecked(true);
    QVERIFY(!test.button("buttonSendSpend")->isEnabled());
    QCOMPARE(test.view("spendView")->model()->rowCount(), 0);

    // Not completely signed: not sent
    test.button("buttonReviewSpend")->click();
    test.backend.finishSpend(Transaction(false));
    QVERIFY(!test.button("buttonSendSpend")->isEnabled());

    // Errors
    QString text;
    test.button("buttonReviewSpend")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishSpend(VaultTransaction(), "no token");
    QVERIFY(text.contains("no token"));
    test.button("buttonReviewSpend")->click();
    test.backend.finishSpend(Transaction(true));
    answerBox(QMessageBox::Yes);
    test.button("buttonSendSpend")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishSend("bad-txns-assetauth-insufficient-owner-movement");
    QVERIFY(text.contains("insufficient-owner-movement"));
    QVERIFY(test.button("buttonSendSpend")->isEnabled()); // can be tried again
}

void VaultsTests::proposalTest()
{
    TestPage test;
    test.page.show();
    test.fillSpend("Jcouncil", "", "30");
    QVERIFY(!test.button("buttonReviewSpend")->isVisible());
    QVERIFY(!test.button("buttonProposal")->isEnabled());
    QVERIFY(test.label("spendText")->text().contains("at least 1"));
    QPlainTextEdit* roots = test.find<QPlainTextEdit>("spendRoots");
    roots->setPlainText("OTHER! x:1");
    QVERIFY(test.label("spendText")->text().contains("OTHER!"));
    roots->setPlainText("");

    test.button("buttonFindTokens")->click();
    QCOMPARE(test.backend.lastNames, QStringList({"BETA!", "GAMMA!"}));
    QMap<QString, QString> places;
    places["BETA!"] = "b:1";
    places["GAMMA!"] = "g:0";
    test.backend.finishFind(places);
    QCOMPARE(roots->toPlainText(), QString("BETA! b:1")); // no more than are needed
    QVERIFY(test.button("buttonProposal")->isEnabled());
    test.button("buttonProposal")->click();
    QCOMPARE(test.backend.lastSpend.roots.size(), 1);
    QCOMPARE(test.backend.lastSpend.roots["BETA!"], QString("b:1"));
    test.backend.finishProposal(Transaction(false));
    QCOMPARE(test.page.tabs()->currentIndex(), (int)VaultsPage::TAB_COSIGN);
    QCOMPARE(test.view("cosignView")->model()->rowCount(), 9);
    QVERIFY(test.label("cosignText")->text().contains("Prepared"));
    test.button("buttonCopyCosign")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("proposal"));

    // Nothing found, and errors
    QString text;
    test.page.showTab(VaultsPage::TAB_SPEND);
    test.button("buttonFindTokens")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishFind(QMap<QString, QString>());
    QVERIFY(text.contains("None of the tokens"));
    test.button("buttonProposal")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishProposal(VaultTransaction(), "not enough");
    QVERIFY(text.contains("not enough"));
}

void VaultsTests::cosignTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(VaultsPage::TAB_COSIGN);
    QVERIFY(test.label("cosignKeys")->text().contains("ALPHA!  a:0"));
    test.button("buttonCopyKeys")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("ALPHA! a:0\nBRAVO#KEY e:1"));
    QVERIFY(!test.button("buttonReview")->isEnabled());
    QPlainTextEdit* input = test.find<QPlainTextEdit>("cosignInput");
    input->setPlainText("junk");
    test.button("buttonReview")->click();
    QString text;
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishReview(VaultTransaction(), "can't be read");
    QVERIFY(text.contains("can't be read"));
    QVERIFY(!test.button("buttonSign")->isEnabled());

    // Nothing is signed before the list was shown and agreed to
    input->setPlainText("from bob");
    test.button("buttonReview")->click();
    QCOMPARE(test.backend.lastText, QString("from bob"));
    test.backend.finishReview(Transaction(false));
    QCOMPARE(test.view("cosignView")->model()->rowCount(), 9);
    QVERIFY(test.label("cosignWarning")->text().contains("Signing moves ALPHA!"));
    QVERIFY(test.label("cosignWarning")->text().contains("(2)"));
    QVERIFY(test.box("cosignConsent")->isVisible());
    QVERIFY(!test.button("buttonSign")->isEnabled());
    test.box("cosignConsent")->setChecked(true);
    QVERIFY(test.button("buttonSign")->isEnabled());
    test.button("buttonSign")->click();
    QCOMPARE(test.backend.calls.last(), QString("sign"));
    QVERIFY(!test.backend.unlockHandle.expired());
    test.backend.finishSign(Transaction(false));
    QVERIFY(test.backend.unlockHandle.expired());
    QVERIFY(test.label("cosignText")->text().contains("next holder"));
    QVERIFY(!test.box("cosignConsent")->isChecked()); // for every transaction anew
    QVERIFY(!test.button("buttonSendCosign")->isEnabled());

    // Completely signed: sent after a question
    test.box("cosignConsent")->setChecked(true);
    test.button("buttonSign")->click();
    test.backend.finishSign(Transaction(true));
    QVERIFY(test.button("buttonSendCosign")->isEnabled());
    answerBox(QMessageBox::Yes, &text);
    test.button("buttonSendCosign")->click();
    QVERIFY(text.contains("From Jcouncil:"));
    QCOMPARE(test.backend.calls.last(), QString("send"));
    test.backend.finishSend();
    QVERIFY(test.label("cosignText")->text().contains("sent-txid"));
    QCOMPARE(test.view("cosignView")->model()->rowCount(), 0);

    // An unlock that was cancelled, an error
    input->setPlainText("again");
    test.button("buttonReview")->click();
    test.backend.finishReview(Transaction(false));
    test.box("cosignConsent")->setChecked(true);
    test.backend.fUnlock = false;
    const int calls = test.backend.calls.size();
    test.button("buttonSign")->click();
    QCOMPARE(test.backend.calls.size(), calls);
    test.backend.fUnlock = true;
    test.button("buttonSign")->click();
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishSign(VaultTransaction(), "no key");
    QVERIFY(text.contains("no key"));
    QCOMPARE(test.view("cosignView")->model()->rowCount(), 9); // it is still there
}

void VaultsTests::unknownInputTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(VaultsPage::TAB_COSIGN);
    test.find<QPlainTextEdit>("cosignInput")->setPlainText("x");
    // An input that this node doesn't know: nothing can be said about it, so nothing is signed
    VaultTransaction transaction = Transaction(false);
    transaction.inputs[2].fKnown = false;
    transaction.fee = -1;
    test.button("buttonReview")->click();
    test.backend.finishReview(transaction);
    QVERIFY(test.label("cosignWarning")->text().contains("doesn't know every input"));
    QVERIFY(test.texts("cosignView").contains("Unknown input"));
    QVERIFY(test.label("cosignViewSummary")->text().contains("not known"));
    QVERIFY(!test.button("buttonSign")->isEnabled());
    QVERIFY(!test.box("cosignConsent")->isVisible());
    // Not valid: the rules wouldn't allow it
    transaction = Transaction(false);
    transaction.problem = "bad-txns-assetauth-insufficient-owner-movement";
    test.button("buttonReview")->click();
    test.backend.finishReview(transaction);
    QVERIFY(test.label("cosignWarning")->text().contains("not valid"));
    QVERIFY(!test.button("buttonSign")->isEnabled());
    // Nothing of this wallet in it
    transaction = Transaction(false);
    transaction.inputs[0].fMine = false;
    test.button("buttonReview")->click();
    test.backend.finishReview(transaction);
    QVERIFY(test.label("cosignText")->text().contains("can't add a signature"));
    QVERIFY(!test.button("buttonSign")->isEnabled());
}

void VaultsTests::combineTest()
{
    TestPage test;
    test.page.showTab(VaultsPage::TAB_COSIGN);
    QPlainTextEdit* input = test.find<QPlainTextEdit>("cosignInput");
    input->setPlainText("first");
    QVERIFY(!test.button("buttonCombine")->isEnabled()); // there is nothing to add to
    test.button("buttonReview")->click();
    test.backend.finishReview(Transaction(false));
    input->setPlainText("second");
    test.button("buttonCombine")->click();
    QCOMPARE(test.backend.lastText, QString("second"));
    test.backend.finishSign(Transaction(true));
    QVERIFY(test.button("buttonSendCosign")->isEnabled());
    input->setPlainText("another one");
    test.button("buttonCombine")->click();
    QString text;
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishSign(VaultTransaction(), "another transaction");
    QVERIFY(text.contains("another transaction"));
}

void VaultsTests::psbtTest()
{
    // Without it there are no buttons; with it there are
    TestPage test;
    test.page.show();
    test.page.showTab(VaultsPage::TAB_COSIGN);
    QVERIFY(!test.button("buttonSavePsbt")->isVisible());
    QVERIFY(!test.button("buttonOpenPsbt")->isVisible());
    test.backend.fPsbt = true;
    test.backend.changed();
    QVERIFY(test.button("buttonSavePsbt")->isVisible());
    QVERIFY(test.button("buttonOpenPsbt")->isVisible());
    QVERIFY(!test.button("buttonSavePsbt")->isEnabled());

    test.fillSpend("Jcouncil", "", "30");
    QVERIFY(test.find<QCheckBox>("spendPsbt")->isVisible());
    test.find<QPlainTextEdit>("spendRoots")->setPlainText("BETA! b:1");
    test.button("buttonProposal")->click();
    QVERIFY(test.backend.lastSpend.fPsbt); // the default where there are PSBTs
    VaultTransaction psbt = Transaction(false);
    psbt.fPsbt = true;
    psbt.text = "cHNidP8BAA==";
    test.backend.finishProposal(psbt);
    QVERIFY(test.button("buttonSavePsbt")->isEnabled());
    QVERIFY(test.label("cosignViewSummary")->text().contains("PSBT"));
    test.page.showTab(VaultsPage::TAB_SPEND);
    test.box("spendPsbt")->setChecked(false);
    test.button("buttonProposal")->click();
    QVERIFY(!test.backend.lastSpend.fPsbt);
    test.backend.finishProposal(Transaction(false));
    QVERIFY(!test.button("buttonSavePsbt")->isEnabled()); // text can't be saved as a PSBT

    // The core's conversions, which need no node
    CoreVaultsBackend core;
    QVERIFY(core.hasPsbt());
    QByteArray bytes;
    QString converted, failure;
    const QByteArray raw = QByteArray("psbt\xff\x01\x00", 7);
    QVERIFY(core.fromPsbt(raw, converted, failure));
    QCOMPARE(converted, QString::fromLatin1(raw.toBase64()));
    QVERIFY(core.fromPsbt(raw.toBase64() + "\n", converted, failure));
    QCOMPARE(converted, QString::fromLatin1(raw.toBase64()));
    QVERIFY(!core.fromPsbt("not a psbt", converted, failure));
    VaultTransaction given;
    given.fPsbt = true;
    given.text = QString::fromLatin1(raw.toBase64());
    QVERIFY(core.toPsbt(given, bytes, failure));
    QCOMPARE(bytes, raw);
    given.fPsbt = false;
    QVERIFY(!core.toPsbt(given, bytes, failure));
    QVERIFY(failure.contains("as text"));

    // What a wallet that doesn't have it answers
    QByteArray data;
    QString text, error;
    QVERIFY(!test.backend.toPsbt(Transaction(false), data, error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!test.backend.fromPsbt(data, text, error));
    QVERIFY(!error.isEmpty());
}

void VaultsTests::rescanTest()
{
    TestPage test;
    QString text;
    answerBox(QMessageBox::No, &text);
    test.button("buttonRescan")->click();
    QVERIFY(text.contains("hours"));
    QVERIFY(test.backend.calls.isEmpty());
    answerBox(QMessageBox::Yes);
    test.button("buttonRescan")->click();
    QCOMPARE(test.backend.calls, QStringList("rescan 0"));
    QVERIFY(!test.button("buttonRescan")->isEnabled());
    answerBox(QMessageBox::Ok, &text);
    test.backend.finishRescan("pruned");
    QVERIFY(text.contains("pruned"));
    QVERIFY(test.button("buttonRescan")->isEnabled());
}

void VaultsTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1100, 700);
    test.page.show();
    for (int tab = VaultsPage::TAB_VAULTS; tab <= VaultsPage::TAB_COSIGN; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
    test.page.showTab(VaultsPage::TAB_CREATE);
    for (int kind : {VaultsPage::COUNCIL, VaultsPage::TREASURER}) {
        test.combo("createTemplate")->setCurrentIndex(kind);
        QCOMPARE(shortcutProblem(&test.page), QString());
        QCOMPARE(accessibilityProblem(&test.page), QString());
    }
    test.fillSpend("Jcouncil", "", "30");
    QCOMPARE(shortcutProblem(&test.page), QString());
    QCOMPARE(accessibilityProblem(&test.page), QString());
}

void VaultsTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 720);
        test.page.show();
        test.select("vaultView", "Jcouncil");
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(VaultsPage::TAB_CREATE);
        test.combo("createToken")->setEditText("FREE!");
        test.backend.finishPreview("Jfree", QStringList("FREE! is not issued on this chain"));
        QVERIFY(test.label("createWarning")->isVisible());
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(VaultsPage::TAB_DEPOSIT);
        test.choose("depositVault", "Jcouncil");
        test.line("depositAmount")->setText("1");
        QVERIFY(test.label("depositWarning")->isVisible());
        QCOMPARE(contrastProblem(&test.page), QString());
        test.fillSpend("Jsingle", "GOLD", "7");
        test.button("buttonReviewSpend")->click();
        test.backend.finishSpend(Transaction(true));
        QCOMPARE(contrastProblem(&test.page), QString());
        test.page.showTab(VaultsPage::TAB_COSIGN);
        test.find<QPlainTextEdit>("cosignInput")->setPlainText("x");
        test.button("buttonReview")->click();
        test.backend.finishReview(Transaction(false));
        QVERIFY(test.label("cosignWarning")->isVisible());
        QCOMPARE(contrastProblem(&test.page), QString());
    });
}

void VaultsTests::walletBalanceTest()
{
    // What a wallet watches of its vaults is not a watch-only balance
    TestingSetup setup(CBaseChainParams::REGTEST);
    CWallet wallet;
    LOCK2(cs_main, wallet.cs_wallet);
    const CScript vault = GetScriptForDestination(CAssetAuthID(CAssetAuthPreimage(1, {"ALPHA!"}).GetHash()));
    QVERIFY(!wallet.HaveWatchOnlyBesidesAssetAuth());
    QVERIFY(wallet.CBasicKeyStore::AddWatchOnly(vault));
    QVERIFY(wallet.HaveWatchOnly());
    QVERIFY(!wallet.HaveWatchOnlyBesidesAssetAuth());

    CKey key;
    key.MakeNewKey(true);
    const CScript watched = GetScriptForDestination(key.GetPubKey().GetID());
    QVERIFY(wallet.CBasicKeyStore::AddWatchOnly(watched));
    QVERIFY(wallet.HaveWatchOnlyBesidesAssetAuth());

    CMutableTransaction tx;
    tx.vout.push_back(CTxOut(7 * COIN, vault));
    tx.vout.push_back(CTxOut(3 * COIN, watched));
    CWalletTx wtx(&wallet, MakeTransactionRef(tx));
    wallet.mapWallet.insert(std::make_pair(wtx.GetHash(), wtx));
    wallet.mapWallet.at(wtx.GetHash()).BindWallet(&wallet);
    wallet.mapWallet.at(wtx.GetHash()).hashBlock = chainActive.Tip()->GetBlockHash();
    wallet.mapWallet.at(wtx.GetHash()).nIndex = 0;
    CAmount nTrusted = 0, nUnconfirmed = 0, nImmature = 0;
    wallet.GetAssetAuthBalances(nTrusted, nUnconfirmed, nImmature);
    QCOMPARE((qint64)nTrusted, (qint64)7 * COIN);
    QCOMPARE((qint64)nUnconfirmed, (qint64)0);
    QCOMPARE((qint64)nImmature, (qint64)0);
    QCOMPARE((qint64)(wallet.GetWatchOnlyBalance() - nTrusted), (qint64)3 * COIN);
}

void VaultsTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("vaults", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1100, 720);
        test.page.show();
        shot(&test.page, prefix + "1-list");
        test.select("vaultView", "Jcouncil");
        shot(&test.page, prefix + "2-council");
        test.page.showTab(VaultsPage::TAB_CREATE);
        shot(&test.page, prefix + "3-create-single");
        test.combo("createTemplate")->setCurrentIndex(VaultsPage::COUNCIL);
        test.find<QPlainTextEdit>("createTokens")->setPlainText("ALPHA!\nBETA!\nFREE!");
        test.backend.finishPreview("JVaultAddressOfTheCouncilxxxxxxxxxx", QStringList("FREE! is not issued on this chain"));
        shot(&test.page, prefix + "4-create-council");
        shotBox("confirmVault", prefix + "5-create-confirm");
        test.button("buttonCreate")->click();
        test.combo("createTemplate")->setCurrentIndex(VaultsPage::TREASURER);
        test.combo("createToken")->setEditText("BRAVO#KEY");
        test.backend.finishPreview("JVaultAddressOfTheTreasurerxxxxxxxx");
        shot(&test.page, prefix + "6-create-treasurer");
        test.page.showTab(VaultsPage::TAB_DEPOSIT);
        test.choose("depositVault", "Jcouncil");
        test.line("depositAmount")->setText("12.5");
        shot(&test.page, prefix + "7-deposit");
        test.button("buttonDeposit")->click();
        shotBox("confirmDeposit", prefix + "8-deposit-confirm");
        test.backend.finishDeposit(1234567);
        test.choose("depositVault", "Jsingle");
        test.choose("depositAsset", "ALPHA!");
        test.line("depositAmount")->setText("1");
        shot(&test.page, prefix + "9-deposit-selflock");
        test.fillSpend("Jsingle", "GOLD", "7");
        test.button("buttonReviewSpend")->click();
        test.backend.finishSpend(Transaction(true));
        shot(&test.page, prefix + "10-spend");
        shotBox("confirmSpend", prefix + "11-spend-confirm");
        test.button("buttonSendSpend")->click();
        test.fillSpend("Jcouncil", "", "30");
        shot(&test.page, prefix + "12-spend-missing");
        test.page.showTab(VaultsPage::TAB_COSIGN);
        test.find<QPlainTextEdit>("cosignInput")->setPlainText("{\n \"type\": \"assetauth-spend\",\n \"version\": 1, ...");
        test.button("buttonReview")->click();
        test.backend.finishReview(Transaction(false));
        shot(&test.page, prefix + "13-cosign");
        VaultTransaction unknown = Transaction(false);
        unknown.inputs[2].fKnown = false;
        unknown.fee = -1;
        test.button("buttonReview")->click();
        test.backend.finishReview(unknown);
        shot(&test.page, prefix + "14-cosign-unknown");
        test.page.showTab(VaultsPage::TAB_VAULTS);
        test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, VaultsPage::tr("Token-controlled addresses are not active on this network yet. Don't send anything to one before they are: anybody could take it."));
        test.backend.changed();
        shot(&test.page, prefix + "15-not-active");
    });
}
