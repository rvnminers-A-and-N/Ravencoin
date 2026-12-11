// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include "config/raven-config.h"
#endif

#include "tradetests.h"

#include "assettesthelpers.h"

#include "qt/coretradebackend.h"
#include "qt/tradepage.h"

#include <QClipboard>
#include <QComboBox>
#include <QSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <univalue.h>

using namespace AssetTest;

namespace {

const QString OFFER = "cHNidP8BAFMCAAAAAWZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmAAAAAAD/////AQBlzR0AAAAAGXapFAAAAAAAAAAAAAAAAAAAAAAAAAAAiKwAAAAAAAA=";

class FakeTrade : public TradeBackend
{
public:
    AssetFeatureStatus currentStatus;
    QList<OfferView> offerList;
    QList<HTLCView> htlcList;
    QList<TradeAmount> assetList;
    bool fWorking = false;
    bool fUnlock = true;
    bool fP2SH = true;
    QStringList calls;
    OfferRequest lastCreate;
    HTLCRequest lastHTLC;
    QString lastText;
    QString lastAddress;
    bool lastAllowOwner = false;
    QString lastSecret;
    std::weak_ptr<void> unlockHandle;

    AssetFeatureStatus status() const override { return currentStatus; }
    int height() const override { return 1000; }
    bool assetsOnScriptHash() const override { return fP2SH; }
    QList<OfferView> myOffers() const override { return offerList; }
    QList<HTLCView> myHTLCs() const override { return htlcList; }
    QList<TradeAmount> myAssets() const override { return assetList; }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startDecode(const QString& text) override { lastText = text; return start("decode"); }
    bool startCreate(const OfferRequest& request, bool fDryRun) override { lastCreate = request; return start(fDryRun ? "create-dry" : "create"); }
    bool startTake(const QString& text, const QString& address, bool fAllowOwnerToken, bool fDryRun) override
    {
        lastText = text;
        lastAddress = address;
        lastAllowOwner = fAllowOwnerToken;
        return start(fDryRun ? "take-dry" : "take");
    }
    bool startCancel(const QString& what, bool fDryRun) override { lastText = what; return start(fDryRun ? "cancel-dry" : "cancel"); }
    bool startCreateHTLC(const HTLCRequest& request, bool fDryRun) override { lastHTLC = request; return start(fDryRun ? "htlc-dry" : "htlc"); }
    bool startDecodeHTLC(const QString& text) override { lastText = text; return start("htlc-decode"); }
    bool startSpendHTLC(const QString& script, const QString& secret, const QString& fundTxid, bool fRefund, bool fDryRun) override
    {
        lastText = script + " " + fundTxid;
        lastSecret = secret;
        return start(QString(fRefund ? "refund" : "claim") + (fDryRun ? "-dry" : ""));
    }
    bool isWorking() const override { return fWorking; }
    QList<OfferToll> tolls;
    QList<OfferToll> estimateTolls(const OfferRequest&) const override { return tolls; }
    QStringList tokenWarnings(const QString& token) const override { return QStringList(token + " opens the token-controlled address rVault"); }
    QString newPubkey() override { return "02" + QString(64, 'a'); }
    bool isWalletLocked() const override { return false; }
    std::shared_ptr<void> unlockWallet() override
    {
        if (!fUnlock)
            return nullptr;
        std::shared_ptr<void> handle = std::make_shared<int>(1);
        unlockHandle = handle;
        return handle;
    }
    QString formatCoins(qint64 amount) const override { return QString::number(amount / 100000000.0, 'f', 8) + " COIN"; }
    QString coinName() const override { return "COIN"; }

    void changed() { Q_EMIT statusChanged(); Q_EMIT listsChanged(); }
    void done() { fWorking = false; }
};

TradeAmount Amount(const QString& asset, const QString& quantity)
{
    TradeAmount amount;
    amount.asset = asset;
    amount.quantity = quantity;
    amount.kind = asset.isEmpty() ? QString() : asset.endsWith('!') ? "owner token" : "root";
    return amount;
}

OfferView Offer(const QString& outpoint, const QString& state, const TradeAmount& give, const TradeAmount& want)
{
    OfferView offer;
    offer.text = OFFER;
    offer.valid = true;
    offer.state = state;
    offer.kind = give.isCoins() ? "buy" : want.isCoins() ? "sell" : "swap";
    offer.give = give;
    offer.want = want;
    offer.price = give.isCoins() || want.isCoins() ? "2.5" : QString();
    offer.outpoint = outpoint;
    offer.expiryHeight = 2440;
    offer.blocksLeft = 1439;
    offer.mine = true;
    offer.label = "first";
    return offer;
}

HTLCView Contract(const QString& address, bool fRecipient, qint64 opensIn, bool fTime = false)
{
    HTLCView h;
    h.script = "82012088a820" + QString(64, '1') + "87";
    h.address = address;
    h.tmpl = "evrlight";
    h.hash = QString(64, '1');
    h.recipientAddress = "mRecipient";
    h.refundAddress = "mRefund";
    h.locktime = fTime ? 1800000000 : 1100;
    h.timeLock = fTime;
    h.refundOpensIn = opensIn;
    h.mineRecipient = fRecipient;
    h.mineRefund = !fRecipient;
    h.state = "funded";
    h.outputs << Amount("GOLD", "5") << Amount("", "0.5");
    h.fundTxid = QString(64, 'f');
    return h;
}

/** A sell offer of 10 GOLD for 25 coins, with a toll of 0.01 coin per GOLD to mHolder, as decodeoffer shows it */
OfferView TolledOffer()
{
    OfferView offer = Offer("ee:0", "open", Amount("GOLD", "10"), Amount("", "25"));
    offer.mine = false;
    OfferToll toll;
    toll.side = "give";
    toll.asset = "GOLD";
    toll.quantity = "10";
    toll.tollFee = "0.01";
    toll.address = "mHolder";
    toll.toll = 10000000;
    toll.paidBy = "taker";
    offer.tolls << toll;
    offer.totalToll = toll.toll;
    return offer;
}

OfferTake TolledTake()
{
    OfferTake take;
    take.offer = TolledOffer();
    take.youGive = Amount("", "25");
    take.youReceive = Amount("GOLD", "10");
    take.fee = 45200;
    take.tolls = 10000000;
    take.address = "mMyAddress";
    return take;
}

struct TestPage : public Widgets
{
    FakeTrade backend;
    TradePage page;

    TestPage() : Widgets(&page), page(style())
    {
        page.confirmDelay = 0;
        backend.assetList << Amount("GOLD", "990") << Amount("SILVER", "7") << Amount("TOKEN!", "1") << Amount("$CORP", "50");
        backend.offerList << Offer("aa:0", "open", Amount("GOLD", "10"), Amount("", "25"))
                          << Offer("bb:1", "expired", Amount("", "30"), Amount("GOLD", "2.5"))
                          << Offer("cc:0", "taken", Amount("SILVER", "7"), Amount("GOLD", "3"));
        backend.htlcList << Contract("rContractA", false, 12) << Contract("rContractB", true, 0);
        page.setBackend(&backend);
        backend.changed();
    }
    void fillCreate()
    {
        page.showTab(TradePage::TAB_CREATE);
        choose("giveAsset", "GOLD");
        line("giveQuantity")->setText("10");
        line("wantAsset")->setText("");
        line("wantQuantity")->setText("25");
    }
    QPlainTextEdit* edit(const char* name) const { return find<QPlainTextEdit>(name); }
};

/** Close the dialog with this name when it opens, after keeping its texts */
void closeDialog(const QString& name, QString* text = nullptr, bool fTick = false, const QString& fill = QString())
{
    QTimer::singleShot(0, qApp, [name, text, fTick, fill]() {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            QDialog* dialog = qobject_cast<QDialog*>(widget);
            if (!dialog || dialog->objectName() != name || !dialog->isVisible())
                continue;
            if (text) {
                for (QLabel* label : dialog->findChildren<QLabel*>())
                    *text += label->text() + "\n";
                for (QLineEdit* line : dialog->findChildren<QLineEdit*>())
                    *text += line->text() + "\n";
                QDialogButtonBox* box = dialog->findChild<QDialogButtonBox*>();
                if (box && box->button(QDialogButtonBox::Ok))
                    *text += box->button(QDialogButtonBox::Ok)->isEnabled() ? "ok-enabled\n" : "ok-disabled\n";
            }
            if (!fill.isEmpty()) {
                for (QLineEdit* line : dialog->findChildren<QLineEdit*>())
                    if (!line->isReadOnly())
                        line->setText(fill);
            }
            if (fTick) {
                for (QCheckBox* box : dialog->findChildren<QCheckBox*>())
                    box->setChecked(true);
            }
            dialog->accept();
            return;
        }
        qWarning("no dialog %s", qPrintable(name));
    });
}

} // namespace

void TradeTests::initTestCase()
{
    qRegisterMetaType<OfferView>("OfferView");
}

void TradeTests::createTest()
{
    TestPage test;
    // Coins, then the assets of the wallet
    QCOMPARE(test.combo("giveAsset")->count(), 5);
    QVERIFY(!test.button("buttonPreviewCreate")->isEnabled());
    test.fillCreate();
    QVERIFY(test.button("buttonPreviewCreate")->isEnabled());
    QVERIFY(!test.button("buttonCreate")->isEnabled());
    QVERIFY(!test.box("allowOwnerGive")->isVisibleTo(&test.page));

    // Coins for coins and the same asset on both sides are refused before the core is asked
    test.choose("giveAsset", "");
    QVERIFY(test.label("createPreview")->text().contains("Coins for coins"));
    QVERIFY(!test.button("buttonPreviewCreate")->isEnabled());
    test.choose("giveAsset", "GOLD");
    test.line("wantAsset")->setText("gold");
    QVERIFY(test.label("createPreview")->text().contains("same asset"));
    test.line("wantAsset")->setText("");

    // Preview: the core's dry run
    test.find<QSpinBox>("parts")->setValue(2);
    test.button("buttonPreviewCreate")->click();
    QCOMPARE(test.backend.calls, QStringList("create-dry"));
    QCOMPARE(test.backend.lastCreate.give, Amount("GOLD", "10"));
    QCOMPARE(test.backend.lastCreate.want, Amount("", "25"));
    QCOMPARE(test.backend.lastCreate.parts, 2);
    QCOMPARE(test.backend.lastCreate.expiryBlocks, 1440);
    OfferCreated dry;
    dry.needsSetup = true;
    dry.setupFee = 22600;
    dry.warnings << "the asked output is a P2SH address";
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, dry, true, QString());
    const QString preview = test.label("createPreview")->text();
    for (const char* part : {"leaves your wallet: 10 GOLD", "arrives: 25 COIN", "taker pays", "2 equal parts", "0.00022600 COIN", "1440 blocks", "locked", "P2SH"})
        QVERIFY2(preview.contains(part), part);
    QVERIFY(test.button("buttonCreate")->isEnabled());

    // A change of the form needs a new preview
    test.line("giveQuantity")->setText("11");
    QVERIFY(!test.button("buttonCreate")->isEnabled());
    test.line("giveQuantity")->setText("10");
    test.button("buttonPreviewCreate")->click();
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, dry, true, QString());

    // No unlock: nothing happens
    test.backend.fUnlock = false;
    answerBox(QMessageBox::Yes);
    test.button("buttonCreate")->click();
    QCOMPARE(test.backend.calls.last(), QString("create-dry"));
    // Confirmed: signed, the wallet stays unlocked until the result
    test.backend.fUnlock = true;
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("buttonCreate")->click();
    QVERIFY(question.contains("10 GOLD"));
    QCOMPARE(test.backend.calls.last(), QString("create"));
    QVERIFY(!test.backend.unlockHandle.expired());
    OfferCreated made;
    made.offers << OFFER << OFFER;
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, made, false, QString());
    QVERIFY(test.backend.unlockHandle.expired());
    QCOMPARE(test.edit("createdText")->toPlainText(), OFFER + "\n" + OFFER);
    QVERIFY(test.button("buttonCopyCreated")->isEnabled());
    test.button("buttonCopyCreated")->click();
    QCOMPARE(QApplication::clipboard()->text(), OFFER + "\n" + OFFER);

    // An owner token: the box appears and is passed on
    test.choose("giveAsset", "TOKEN!");
    QVERIFY(test.box("allowOwnerGive")->isVisibleTo(&test.page));
    test.box("allowOwnerGive")->setChecked(true);
    test.line("giveQuantity")->setText("1");
    test.button("buttonPreviewCreate")->click();
    QVERIFY(test.backend.lastCreate.allowOwnerToken);
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, OfferCreated(), true, QString());
    QVERIFY(test.label("createPreview")->text().contains("TOKEN! opens the token-controlled address rVault"));
    test.button("buttonPreviewCreate")->click();
    // An error of the core is shown in the preview
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, OfferCreated(), true, "refused for a reason");
    QVERIFY(test.label("createPreview")->text().contains("refused for a reason"));
    QVERIFY(!test.button("buttonCreate")->isEnabled());
}

void TradeTests::takeTest()
{
    TestPage test;
    test.page.showTab(TradePage::TAB_TAKE);
    QVERIFY(!test.button("buttonCheckOffer")->isEnabled());
    test.edit("takeText")->setPlainText("  " + OFFER + "\n");
    QVERIFY(test.button("buttonCheckOffer")->isEnabled());
    test.button("buttonCheckOffer")->click();
    QCOMPARE(test.backend.lastText, OFFER);
    OfferView offer = Offer("aa:0", "open", Amount("GOLD", "10"), Amount("", "25"));
    offer.mine = false;
    offer.warnings << "the maker's input is unconfirmed";
    test.backend.done();
    Q_EMIT test.backend.decoded(offer, QString());
    const QString details = test.label("takeDetails")->text();
    for (const char* part : {"You give: 25 COIN", "You receive: 10 GOLD", "Price: 2.5 COIN for one GOLD", "block 2440", "unconfirmed"})
        QVERIFY2(details.contains(part), part);
    QVERIFY(test.button("buttonPreviewTake")->isEnabled());
    QVERIFY(!test.button("buttonTake")->isEnabled());

    test.line("takeAddress")->setText("mMyAddress");
    test.button("buttonPreviewTake")->click();
    QCOMPARE(test.backend.calls.last(), QString("take-dry"));
    QCOMPARE(test.backend.lastAddress, QString("mMyAddress"));
    OfferTake take;
    take.offer = offer;
    take.youGive = Amount("", "25");
    take.youReceive = Amount("GOLD", "10");
    take.fee = 45200;
    take.address = "mMyAddress";
    test.backend.done();
    Q_EMIT test.backend.taken(take, true, QString());
    QVERIFY(test.label("takeDetails")->text().contains("Leaves this wallet: 25 COIN, and a fee of 0.00045200 COIN"));
    QVERIFY(test.label("takeDetails")->text().contains("Arrives in this wallet: 10 GOLD, at mMyAddress"));
    QVERIFY(test.button("buttonTake")->isEnabled());

    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("buttonTake")->click();
    QVERIFY(question.contains("25 COIN"));
    QVERIFY(question.contains("10 GOLD"));
    QCOMPARE(test.backend.calls.last(), QString("take"));
    take.txid = "t1";
    test.backend.done();
    Q_EMIT test.backend.taken(take, false, QString());
    QVERIFY(test.label("takeDetails")->text().contains("Sent: t1"));
    QVERIFY(test.backend.unlockHandle.expired());
    QVERIFY(!test.button("buttonTake")->isEnabled());

    // Not open, an own offer, not valid: no take
    for (int n = 0; n < 3; n++) {
        test.edit("takeText")->setPlainText(OFFER);
        OfferView bad = offer;
        if (n == 0) bad.state = "expired";
        if (n == 1) bad.mine = true;
        if (n == 2) { bad.valid = false; bad.errors << "the offer signature doesn't verify"; }
        Q_EMIT test.backend.decoded(bad, QString());
        QVERIFY(!test.button("buttonPreviewTake")->isEnabled());
    }
    QVERIFY(test.label("takeDetails")->text().contains("doesn't verify"));
    Q_EMIT test.backend.decoded(OfferView(), "base64: garbage");
    QVERIFY(test.label("takeDetails")->text().contains("garbage"));

    // Asking for an owner token: the taker's box appears
    OfferView owner = Offer("dd:0", "open", Amount("", "50"), Amount("TOKEN!", "1"));
    owner.mine = false;
    test.edit("takeText")->setPlainText(OFFER);
    Q_EMIT test.backend.decoded(owner, QString());
    QVERIFY(test.box("allowOwnerTake")->isVisibleTo(&test.page));
    test.box("allowOwnerTake")->setChecked(true);
    test.button("buttonPreviewTake")->click();
    QVERIFY(test.backend.lastAllowOwner);
}

void TradeTests::fileTest()
{
    TestPage test;
    QTemporaryDir dir;
    test.page.fileForTests = dir.path() + "/x.offer";
    test.fillCreate();
    OfferCreated made;
    made.offers << OFFER;
    Q_EMIT test.backend.created(test.backend.lastCreate, made, false, QString());
    test.button("buttonSaveCreated")->click();
    QFile file(test.page.fileForTests);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(file.readAll()).trimmed(), OFFER);
    file.close();
    test.page.showTab(TradePage::TAB_TAKE);
    test.button("buttonLoadOffer")->click();
    QCOMPARE(test.edit("takeText")->toPlainText(), OFFER);
    QCOMPARE(test.backend.calls.last(), QString("decode"));
    // QR code: the offer fits
    const QImage image = TradePage::qrImage(OFFER);
#ifdef USE_QRCODE
    QVERIFY(!image.isNull());
    QString text;
    closeDialog("offerQrDialog", &text);
    test.page.showTab(TradePage::TAB_CREATE);
    test.button("buttonQrCreated")->click();
#else
    QVERIFY(image.isNull());
#endif
}

void TradeTests::myOffersTest()
{
    TestPage test;
    test.page.showTab(TradePage::TAB_MINE);
    // Closed ones are hidden until asked for
    QCOMPARE(test.view("offerView")->model()->rowCount(), 2);
    test.box("showClosed")->setChecked(true);
    QCOMPARE(test.view("offerView")->model()->rowCount(), 3);
    QVERIFY(test.texts("offerView").contains("open | 10 GOLD | 25 COIN | 2.5 | 2440 | first"));
    QVERIFY(test.button("buttonCancelExpired")->isEnabled());
    QVERIFY(!test.button("buttonCancelOffer")->isEnabled());

    QVERIFY(test.select("offerView", "cc:0"));
    QVERIFY(!test.button("buttonCancelOffer")->isEnabled()); // taken
    QVERIFY(test.select("offerView", "aa:0"));
    QVERIFY(test.button("buttonCancelOffer")->isEnabled());
    QVERIFY(test.label("offerDetails")->text().contains("Offered: 10 GOLD"));
    test.button("buttonCopyOffer")->click();
    QCOMPARE(QApplication::clipboard()->text(), OFFER);

    test.button("buttonCancelOffer")->click();
    QCOMPARE(test.backend.calls.last(), QString("cancel-dry"));
    QCOMPARE(test.backend.lastText, QString("aa:0"));
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.backend.done();
    Q_EMIT test.backend.cancelled("aa:0", QStringList("aa:0"), QString(), 22600, true, QString());
    QVERIFY(question.contains("0.00022600 COIN"));
    QVERIFY(question.contains("a take that is seen first still wins"));
    QCOMPARE(test.backend.calls.last(), QString("cancel"));
    test.backend.done();
    Q_EMIT test.backend.cancelled("aa:0", QStringList("aa:0"), "c1", 22600, false, QString());
    QVERIFY(test.label("offerDetails")->text().contains("c1"));
    QVERIFY(test.backend.unlockHandle.expired());

    // All expired; asked first, nothing if not confirmed
    test.button("buttonCancelExpired")->click();
    QCOMPARE(test.backend.lastText, QString("expired"));
    answerBox(QMessageBox::Cancel);
    test.backend.done();
    Q_EMIT test.backend.cancelled("expired", QStringList("bb:1"), QString(), 22600, true, QString());
    QCOMPARE(test.backend.calls.last(), QString("cancel-dry"));

    test.backend.offerList.clear();
    test.backend.changed();
    QVERIFY(!test.view("offerView")->shownEmptyText().isEmpty());
    QVERIFY(!test.button("buttonCancelExpired")->isEnabled());
}

void TradeTests::swapTest()
{
    TestPage test;
    test.page.showTab(TradePage::TAB_SWAP);
    test.button("buttonNewKey")->click();
    QCOMPARE(test.line("myPubkey")->text(), "02" + QString(64, 'a'));
    // Restricted assets can't be locked; coins and the others can
    QCOMPARE(test.combo("htlcAsset")->findData("$CORP"), -1);
    QVERIFY(test.combo("htlcAsset")->findData("GOLD") > 0);

    test.button("buttonPreviewHTLC")->click();
    QVERIFY(test.label("htlcPreview")->text().contains("66 hex"));
    QVERIFY(test.backend.calls.isEmpty());
    test.line("htlcRecipient")->setText("03" + QString(64, 'b'));
    test.choose("htlcAsset", "GOLD");
    test.line("htlcQuantity")->setText("5");
    test.line("htlcCoins")->setText("0.5");
    test.backend.fP2SH = false;
    test.button("buttonPreviewHTLC")->click();
    QVERIFY(test.label("htlcPreview")->text().contains("can't be locked"));
    test.backend.fP2SH = true;
    test.button("buttonPreviewHTLC")->click();
    QCOMPARE(test.backend.calls.last(), QString("htlc-dry"));
    QCOMPARE(test.backend.lastHTLC.fund, Amount("GOLD", "5"));
    QCOMPARE(test.backend.lastHTLC.fundCoins, QString("0.5"));
    QCOMPARE(test.backend.lastHTLC.tmpl, QString("evrlight"));
    QVERIFY(test.backend.lastHTLC.hash.isEmpty());
    HTLCCreated dry;
    dry.contract = Contract("rNew", false, 2880);
    dry.contract.locktime = 3880;
    dry.fee = 30000;
    test.backend.done();
    Q_EMIT test.backend.htlcCreated(test.backend.lastHTLC, dry, true, QString());
    for (const char* part : {"5 GOLD + 0.5 COIN", "0.00030000 COIN", "block 3880", "Back it up"})
        QVERIFY2(test.label("htlcPreview")->text().contains(part), part);

    // Sent: the secret is shown, and the box can only be closed after the backup is confirmed
    answerBox(QMessageBox::Yes);
    test.button("buttonCreateHTLC")->click();
    QCOMPARE(test.backend.calls.last(), QString("htlc"));
    HTLCCreated made = dry;
    made.secret = QString(64, '5');
    made.txid = "f1";
    QString secretBox;
    closeDialog("htlcSecretDialog", &secretBox, true);
    test.backend.done();
    Q_EMIT test.backend.htlcCreated(test.backend.lastHTLC, made, false, QString());
    QVERIFY(secretBox.contains(QString(64, '5')));
    QVERIFY(secretBox.contains("ok-disabled")); // before the box was ticked
    QVERIFY(secretBox.contains("Never give it"));
    QVERIFY(test.label("htlcPreview")->text().contains("rNew"));
    QVERIFY(test.backend.unlockHandle.expired());

    // The contracts: claim with the stored secret, refund only when open
    QVERIFY(test.texts("htlcView").contains("sender | funded | 5 GOLD, 0.5 COIN | in 12 blocks | evrlight | rContractA"));
    QVERIFY(test.texts("htlcView").contains("recipient | funded | 5 GOLD, 0.5 COIN | open now"));
    QVERIFY(test.select("htlcView", "rContractA"));
    QVERIFY(!test.button("buttonClaim")->isEnabled());
    QVERIFY(!test.button("buttonRefund")->isEnabled());
    test.button("buttonCopyContract")->click();
    QCOMPARE(QApplication::clipboard()->text(), test.backend.htlcList[0].script + " " + QString(64, 'f'));
    QVERIFY(test.select("htlcView", "rContractB"));
    QVERIFY(test.button("buttonClaim")->isEnabled());
    test.backend.htlcList[1].secret.clear();
    test.backend.changed();
    QVERIFY(test.select("htlcView", "rContractB"));
    QString secret;
    closeDialog("htlcClaimDialog", &secret, false, QString(64, '7'));
    test.button("buttonClaim")->click();
    QVERIFY(secret.contains("Look it up"));
    QCOMPARE(test.backend.calls.last(), QString("claim-dry"));
    QCOMPARE(test.backend.lastSecret, QString(64, '7'));
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.backend.done();
    Q_EMIT test.backend.htlcSpent(test.backend.htlcList[1].script, false, QString(), 1000, true, QString());
    QVERIFY(question.contains("shows the secret to everybody"));
    QCOMPARE(test.backend.calls.last(), QString("claim"));
    QCOMPARE(test.backend.lastSecret, QString(64, '7')); // the typed secret, not only for the preview
    test.backend.done();
    Q_EMIT test.backend.htlcSpent(test.backend.htlcList[1].script, false, "cl1", 1000, false, QString());
    QVERIFY(test.label("htlcDetails")->text().contains("cl1"));

    // Look up the other side's contract: it is listed too
    test.line("htlcLookUp")->setText("8201 " + QString(64, 'e'));
    test.button("buttonLookUp")->click();
    QCOMPARE(test.backend.lastText, "8201 " + QString(64, 'e'));
    HTLCView other = Contract("rOther", false, 5);
    other.mineRefund = false;
    test.backend.done();
    Q_EMIT test.backend.htlcDecoded(other, QString());
    QVERIFY(test.texts("htlcView").contains("looked up | funded"));
}

void TradeTests::refundTimerTest()
{
    TestPage test;
    test.backend.htlcList.clear();
    test.backend.htlcList << Contract("rTime", false, 3725, true);
    test.backend.changed();
    QVERIFY(test.texts("htlcView").contains("in 1:02:0"));
    QCOMPARE(test.page.refundText(Contract("x", false, 0)), QString("open now"));
    QCOMPARE(test.page.refundText(Contract("x", false, 1)), QString("in 1 block"));
    HTLCView spent = Contract("x", false, 5);
    spent.state = "spent";
    QCOMPARE(test.page.refundText(spent), QString());
    test.page.showTab(TradePage::TAB_SWAP);
    QVERIFY(test.select("htlcView", "rTime"));
    QVERIFY(!test.button("buttonRefund")->isEnabled());
    test.backend.htlcList[0].refundOpensIn = 0;
    test.backend.changed();
    QVERIFY(test.select("htlcView", "rTime"));
    QVERIFY(test.button("buttonRefund")->isEnabled());
    test.button("buttonRefund")->click();
    QCOMPARE(test.backend.calls.last(), QString("refund-dry"));
}

void TradeTests::accessibilityTest()
{
    TestPage test;
    test.page.resize(1100, 720);
    test.page.show();
    for (int tab = TradePage::TAB_CREATE; tab <= TradePage::TAB_SWAP; tab++) {
        test.page.showTab(tab);
        QApplication::processEvents();
        QCOMPARE(accessibilityProblem(&test.page), QString());
        QCOMPARE(shortcutProblem(&test.page), QString());
    }
}

void TradeTests::contrastTest()
{
    inBothModes([]() {
        TestPage test;
        test.page.resize(1100, 900);
        test.page.show();
        for (int tab = TradePage::TAB_CREATE; tab <= TradePage::TAB_SWAP; tab++) {
            test.page.showTab(tab);
            QCOMPARE(contrastProblem(&test.page), QString());
        }
    });
}

void TradeTests::coreTest()
{
    // The readers of the RPC results
    UniValue o(UniValue::VOBJ);
    o.read("{\"valid\":true,\"state\":\"open\",\"kind\":\"sell\",\"legacy\":false,\"outpoint\":\"ab:0\","
           "\"give\":{\"asset\":\"GOLD\",\"kind\":\"root\",\"quantity\":10.00000000},\"want\":{\"coins\":25.50000000},"
           "\"price\":2.55000000,\"this_chain\":true,\"expiry_height\":2440,\"blocks_left\":10,\"rung\":{\"index\":1,\"count\":4},"
           "\"confirmations\":3,\"mine\":false,\"errors\":[],\"warnings\":[\"w\"]}");
    const OfferView offer = CoreTradeBackend::offerFromJson(o);
    QVERIFY(offer.valid);
    QCOMPARE(offer.give, Amount("GOLD", "10"));
    QCOMPARE(offer.give.kind, QString("root"));
    QCOMPARE(offer.want, Amount("", "25.5"));
    QCOMPARE(offer.price, QString("2.55"));
    QCOMPARE(offer.expiryHeight, 2440);
    QCOMPARE(offer.rungIndex, 1);
    QCOMPARE(offer.rungCount, 4);
    QCOMPARE(offer.warnings, QStringList("w"));
    o.read("{\"state\":\"taken\",\"expiry_height\":null,\"give\":{\"coins\":1},\"want\":{\"asset\":\"A\",\"quantity\":2},\"spent_by\":\"tx\"}");
    const OfferView mine = CoreTradeBackend::offerFromJson(o);
    QCOMPARE(mine.expiryHeight, -1);
    QCOMPARE(mine.spentBy, QString("tx"));
    QVERIFY(mine.price.isEmpty());

    o.read("{\"template\":\"sisyphus\",\"script\":\"63\",\"address\":\"r1\",\"hash\":\"h\",\"locktime\":1800000000,\"locktime_type\":\"time\","
           "\"refund_opens_in\":60,\"mine\":{\"recipient\":false,\"refund\":true},\"state\":\"funded\","
           "\"outputs\":[{\"txid\":\"t\",\"vout\":0,\"coins\":0,\"asset\":\"GOLD\",\"quantity\":5},{\"txid\":\"t\",\"vout\":1,\"coins\":0.5}]}");
    const HTLCView h = CoreTradeBackend::htlcFromJson(o);
    QCOMPARE(h.tmpl, QString("sisyphus"));
    QVERIFY(h.timeLock);
    QCOMPARE(h.refundOpensIn, (qint64)60);
    QVERIFY(h.mineRefund && !h.mineRecipient);
    QCOMPARE(h.outputs.size(), 2);
    QCOMPARE(h.outputs[0], Amount("GOLD", "5"));
    QCOMPARE(h.outputs[1], Amount("", "0.5"));
    QCOMPARE(CoreTradeBackend::satoshisFromJson(UniValue(UniValue::VNUM, "0.00022600")), (qint64)22600);

    // decodeoffer's tolls (feat/asset-offers-tolls)
    o.read("{\"state\":\"open\",\"give\":{\"asset\":\"GOLD\",\"quantity\":10},\"want\":{\"coins\":25},"
           "\"tolls\":[{\"side\":\"give\",\"asset\":\"GOLD\",\"quantity\":10.00000000,\"toll_fee\":0.01000000,"
           "\"toll_address\":\"mHolder\",\"toll\":0.10000000,\"paid_by\":\"taker\"}],\"total_toll\":0.10000000,\"tolls_deployed\":true}");
    const OfferView tolled = CoreTradeBackend::offerFromJson(o);
    QCOMPARE(tolled.tolls.size(), 1);
    QCOMPARE(tolled.tolls[0].asset, QString("GOLD"));
    QCOMPARE(tolled.tolls[0].quantity, QString("10"));
    QCOMPARE(tolled.tolls[0].tollFee, QString("0.01"));
    QCOMPARE(tolled.tolls[0].address, QString("mHolder"));
    QCOMPARE(tolled.tolls[0].toll, (qint64)10000000);
    QCOMPARE(tolled.tolls[0].paidBy, QString("taker"));
    QCOMPARE(tolled.totalToll, (qint64)10000000);
    QVERIFY(mine.tolls.isEmpty());
    QCOMPARE(mine.totalToll, (qint64)0);
}

void TradeTests::tollLinesTest()
{
    // The toll per line and in the total: on the Take tab, the preview of a take and the My offers tab
    TestPage test;
    test.page.showTab(TradePage::TAB_TAKE);
    test.edit("takeText")->setPlainText(OFFER);
    test.button("buttonCheckOffer")->click();
    test.backend.done();
    OfferView offer = TolledOffer();
    OfferToll second = offer.tolls[0];
    second.side = "want";
    second.asset = "SILVER";
    second.quantity = "2";
    second.tollFee = "0.5";
    second.address = "mOther";
    second.toll = 100000000;
    offer.tolls << second;
    offer.totalToll += second.toll;
    Q_EMIT test.backend.decoded(offer, QString());
    const QString details = test.label("takeDetails")->text();
    for (const char* part : {"Toll on 10 GOLD: 0.10000000 COIN to mHolder (0.01 COIN per unit), paid by you",
                             "Toll on 2 SILVER: 1.00000000 COIN to mOther (0.5 COIN per unit), paid by you",
                             "Tolls in all: 1.10000000 COIN"})
        QVERIFY2(details.contains(part), part);

    test.button("buttonPreviewTake")->click();
    test.backend.done();
    Q_EMIT test.backend.taken(TolledTake(), true, QString());
    const QString preview = test.label("takeDetails")->text();
    for (const char* part : {"Leaves this wallet: 25 COIN, a fee of 0.00045200 COIN and tolls of 0.10000000 COIN",
                             "In all, 25.10045200 COIN leave this wallet: price, fee and tolls"})
        QVERIFY2(preview.contains(part), part);

    // No toll: none of these lines
    Q_EMIT test.backend.decoded(Offer("aa:0", "open", Amount("GOLD", "10"), Amount("", "25")), QString());
    QVERIFY(!test.label("takeDetails")->text().contains("Toll"));

    // My offers: the maker sees who pays
    test.backend.offerList.clear();
    OfferView mine = TolledOffer();
    mine.mine = true;
    test.backend.offerList << mine;
    test.backend.changed();
    test.page.showTab(TradePage::TAB_MINE);
    QVERIFY(test.select("offerView", "ee:0"));
    const QString mineText = test.label("offerDetails")->text();
    QVERIFY2(mineText.contains("Toll on 10 GOLD: 0.10000000 COIN to mHolder (0.01 COIN per unit), paid by the taker"), qPrintable(mineText));
    QVERIFY(mineText.contains("Tolls in all: 0.10000000 COIN"));

    // Create: a setup transaction that moves a tolled asset says what it pays
    test.fillCreate();
    test.button("buttonPreviewCreate")->click();
    OfferCreated made;
    made.needsSetup = true;
    made.setupFee = 22600;
    made.setupTolls = 10000000;
    made.warnings << "GOLD has a toll of 0.01 COIN per unit to mHolder; whoever takes the offer pays it (0.1 COIN for 10)";
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, made, true, QString());
    const QString created = test.label("createPreview")->text();
    QVERIFY2(created.contains("That transaction pays tolls of 0.10000000 COIN"), qPrintable(created));
    QVERIFY(created.contains("whoever takes the offer pays it"));
}

void TradeTests::tollRefusalTest()
{
    // A take the network refuses for a toll gets a plain reason, in the preview and after sending
    TestPage test;
    test.page.showTab(TradePage::TAB_TAKE);
    test.edit("takeText")->setPlainText(OFFER);
    test.button("buttonCheckOffer")->click();
    test.backend.done();
    Q_EMIT test.backend.decoded(TolledOffer(), QString());
    test.button("buttonPreviewTake")->click();
    test.backend.done();
    Q_EMIT test.backend.taken(TolledTake(), true, "bad-txns-toll-insufficient");
    QString details = test.label("takeDetails")->text();
    QVERIFY2(details.contains("doesn't pay the toll the asset's terms ask for now"), qPrintable(details));
    QVERIFY(details.contains("bad-txns-toll-insufficient"));
    QVERIFY(!test.button("buttonTake")->isEnabled());

    QString text;
    answerBox(QMessageBox::Ok, &text);
    Q_EMIT test.backend.taken(TolledTake(), false, "toll output missing for GOLD");
    QVERIFY2(text.contains("Refused because of a toll: toll output missing for GOLD"), qPrintable(text));

    // Other errors stay as they are
    Q_EMIT test.backend.taken(TolledTake(), true, "Insufficient funds");
    details = test.label("takeDetails")->text();
    QVERIFY(details.contains("Insufficient funds"));
    QVERIFY(!details.contains("Refused because of a toll: Insufficient"));
}

void TradeTests::percentTollTest()
{
    // assets_v3: a percentage toll, read from decodeoffer and reckoned from getassetdata for the entered price
    UniValue o(UniValue::VOBJ);
    o.read("{\"state\":\"open\",\"give\":{\"asset\":\"GOLD\",\"quantity\":10},\"want\":{\"coins\":25},"
           "\"tolls\":[{\"side\":\"give\",\"asset\":\"GOLD\",\"quantity\":10,\"toll_fee\":0.01,\"toll_address\":\"mHolder\","
           "\"toll_mode\":\"percentage\",\"toll_bps\":150,\"toll_fixed\":0.1,\"toll_percent\":0.375,\"toll_min\":0.2,"
           "\"toll\":0.375,\"paid_by\":\"taker\"}],\"total_toll\":0.375,\"never_fills\":[],\"can_fill\":true,\"fill_warnings\":[]}");
    const OfferView decoded = CoreTradeBackend::offerFromJson(o);
    QCOMPARE(decoded.tolls.size(), 1);
    QVERIFY(decoded.tolls[0].isPercentage());
    QCOMPARE(decoded.tolls[0].bps, 150);
    QCOMPARE(decoded.tolls[0].fixed, (qint64)10000000);
    QCOMPARE(decoded.tolls[0].percent, (qint64)37500000);
    QCOMPARE(decoded.tolls[0].minimum, (qint64)20000000);
    QCOMPARE(decoded.tolls[0].toll, (qint64)37500000);

    UniValue asset(UniValue::VOBJ);
    asset.read("{\"name\":\"GOLD\",\"toll_amount\":0.01,\"toll_address\":\"mHolder\",\"toll_mode\":\"percentage\",\"toll_bps\":150,\"toll_min\":0.2}");
    OfferToll est = CoreTradeBackend::tollFromAssetJson(asset, "give", 10 * 100000000LL, 25 * 100000000LL);
    QCOMPARE(est.quantity, QString("10"));
    QCOMPARE(est.tollFee, QString("0.01"));
    QCOMPARE(est.fixed, (qint64)10000000);
    QCOMPARE(est.percent, (qint64)37500000);
    QCOMPARE(est.toll, (qint64)37500000);           // the percentage is the largest
    est = CoreTradeBackend::tollFromAssetJson(asset, "give", 10 * 100000000LL, 5 * 100000000LL);
    QCOMPARE(est.toll, (qint64)20000000);           // 1.5% of 5 is 0.075: the minimum applies
    est = CoreTradeBackend::tollFromAssetJson(asset, "give", 10 * 100000000LL, 0);
    QCOMPARE(est.toll, (qint64)20000000);           // a swap: no coins, the floors

    // Take tab: the terms on the toll's line
    TestPage test;
    test.page.showTab(TradePage::TAB_TAKE);
    test.edit("takeText")->setPlainText(OFFER);
    test.button("buttonCheckOffer")->click();
    test.backend.done();
    OfferView offer = decoded;
    offer.text = OFFER;
    offer.valid = true;
    Q_EMIT test.backend.decoded(offer, QString());
    const QString details = test.label("takeDetails")->text();
    QVERIFY2(details.contains("Toll on 10 GOLD: 0.37500000 COIN to mHolder (1.50% of the price: 0.37500000 COIN; per unit: 0.10000000 COIN; "
                              "at least 0.20000000 COIN; the largest applies), paid by you"), qPrintable(details));

    // Create tab: the toll for the entered price is shown in the preview
    test.backend.tolls << CoreTradeBackend::tollFromAssetJson(asset, "give", 10 * 100000000LL, 25 * 100000000LL);
    test.fillCreate();
    test.button("buttonPreviewCreate")->click();
    test.backend.done();
    Q_EMIT test.backend.created(test.backend.lastCreate, OfferCreated(), true, QString());
    const QString preview = test.label("createPreview")->text();
    QVERIFY2(preview.contains("Tolls for these amounts, added to the take:"), qPrintable(preview));
    QVERIFY(preview.contains("Toll on 10 GOLD: 0.37500000 COIN to mHolder (1.50% of the price"));
    QVERIFY(preview.contains("paid by the taker"));
}

void TradeTests::expiringUniqueTest()
{
    // assets_v3: an expired unique is never offered; one that expires is marked and can't outlive the offer
    TestPage test;
    TradeAmount old = Amount("ART#OLD", "1");
    old.expiryHeight = 900;
    old.expired = true;
    TradeAmount soon = Amount("ART#SOON", "1");
    soon.expiryHeight = 1500;
    test.backend.assetList << old << soon;
    test.backend.changed();
    test.page.showTab(TradePage::TAB_CREATE);
    QComboBox* give = test.find<QComboBox>("giveAsset");
    QCOMPARE(give->findData("ART#OLD"), -1);
    const int n = give->findData("ART#SOON");
    QVERIFY(n >= 0);
    QVERIFY2(give->itemText(n).contains("expires at block 1500"), qPrintable(give->itemText(n)));
    give->setCurrentIndex(n);
    test.line("giveQuantity")->setText("1");
    test.line("wantAsset")->setText("");
    test.line("wantQuantity")->setText("5");
    test.find<QSpinBox>("expiryBlocks")->setValue(1440); // 1000 + 1440 is past 1500
    QVERIFY2(test.label("createPreview")->text().contains("ART#SOON expires at block 1500, before the offer would"), qPrintable(test.label("createPreview")->text()));
    QVERIFY(!test.button("buttonPreviewCreate")->isEnabled());
    test.find<QSpinBox>("expiryBlocks")->setValue(0);
    QVERIFY(test.label("createPreview")->text().contains("needs an expiry before that"));
    test.find<QSpinBox>("expiryBlocks")->setValue(100);
    QVERIFY(test.button("buttonPreviewCreate")->isEnabled());
}

void TradeTests::lockedOutputTest()
{
    // assets_v3: units in outputs locked by not_before can't be offered until their height
    TestPage test;
    test.backend.assetList.clear();
    TradeAmount gold = Amount("GOLD", "990");
    gold.locked = "900";
    gold.lockedUntil = 1200;
    test.backend.assetList << gold;
    test.backend.changed();
    test.page.showTab(TradePage::TAB_CREATE);
    QComboBox* give = test.find<QComboBox>("giveAsset");
    const int n = give->findData("GOLD");
    QVERIFY(n >= 0);
    QVERIFY2(give->itemText(n).contains("990 held, 900 locked until block 1200"), qPrintable(give->itemText(n)));
    test.fillCreate();
    test.line("giveQuantity")->setText("100");
    QVERIFY2(test.label("createPreview")->text().contains("Only 90 GOLD can be offered now: 900 are locked until block 1200."), qPrintable(test.label("createPreview")->text()));
    QVERIFY(!test.button("buttonPreviewCreate")->isEnabled());
    test.line("giveQuantity")->setText("90");
    QVERIFY(test.button("buttonPreviewCreate")->isEnabled());
}

void TradeTests::neverFillsTest()
{
    // assets_v3: an offer that can never fill can't be taken; what delays a take is shown
    TestPage test;
    test.page.showTab(TradePage::TAB_TAKE);
    test.edit("takeText")->setPlainText(OFFER);
    test.button("buttonCheckOffer")->click();
    test.backend.done();
    OfferView offer = Offer("ff:0", "open", Amount("ART#OLD", "1"), Amount("", "5"));
    offer.mine = false;
    offer.neverFills << "the offered unique expired at block 900: it can only be burned, consumed or renewed by its holder";
    offer.canFill = false;
    Q_EMIT test.backend.decoded(offer, QString());
    QVERIFY2(test.label("takeDetails")->text().contains("This offer can never be filled: the offered unique expired at block 900"), qPrintable(test.label("takeDetails")->text()));
    QVERIFY(!test.button("buttonPreviewTake")->isEnabled());

    OfferView later = Offer("ff:1", "open", Amount("GOLD", "10"), Amount("", "25"));
    later.mine = false;
    later.fillWarnings << "the offered output is locked until block 1100: no take before it";
    test.edit("takeText")->setPlainText(OFFER);
    Q_EMIT test.backend.decoded(later, QString());
    QVERIFY(test.label("takeDetails")->text().contains("locked until block 1100: no take before it"));
    QVERIFY(!test.label("takeDetails")->text().contains("never be filled"));
    QVERIFY(test.button("buttonPreviewTake")->isEnabled());

    UniValue o(UniValue::VOBJ);
    o.read("{\"state\":\"open\",\"give\":{\"asset\":\"A#B\",\"quantity\":1},\"want\":{\"coins\":1},\"never_fills\":[\"x\"],"
           "\"can_fill\":false,\"fill_warnings\":[\"y\"]}");
    const OfferView parsed = CoreTradeBackend::offerFromJson(o);
    QCOMPARE(parsed.neverFills, QStringList("x"));
    QCOMPARE(parsed.fillWarnings, QStringList("y"));
    QVERIFY(!parsed.canFill);
}

void TradeTests::percentSourceWarningTest()
{
    // assets_v3 PT-7 (C-102): createoffer and takeoffer warn when the seller of a percentage-toll asset can't be paid on
    // the asset's source script; the page shows it before signing and in the review
    const QString makerWarning = "GOLD has a percentage toll: the payment goes to another address than the one the asset comes from, "
                                 "so only the fixed toll and the minimum apply (assets_v3 PT-7)";
    TestPage test;
    test.fillCreate();
    test.line("createAddress")->setText("mNamed"); // the maker names an address
    test.button("buttonPreviewCreate")->click();
    test.backend.done();
    OfferCreated dry;
    dry.warnings << makerWarning;
    Q_EMIT test.backend.created(test.backend.lastCreate, dry, true, QString());
    QVERIFY2(test.label("createPreview")->text().contains("only the fixed toll and the minimum apply"), qPrintable(test.label("createPreview")->text()));

    const QString takerWarning = makerWarning + "; no one address of the wallet holds enough of it alone";
    test.page.showTab(TradePage::TAB_TAKE);
    test.edit("takeText")->setPlainText(OFFER);
    test.button("buttonCheckOffer")->click();
    test.backend.done();
    Q_EMIT test.backend.decoded(TolledOffer(), QString());
    test.button("buttonPreviewTake")->click();
    test.backend.done();
    OfferTake take = TolledTake();
    take.warnings << takerWarning;
    Q_EMIT test.backend.taken(take, true, QString());
    QVERIFY2(test.label("takeDetails")->text().contains("no one address of the wallet holds enough of it alone"), qPrintable(test.label("takeDetails")->text()));
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("buttonTake")->click();
    QVERIFY2(question.contains("no one address of the wallet holds enough of it alone"), qPrintable(question));
}

void TradeTests::tollReviewTest()
{
    // The review dialog before signing names each toll output and the total
    TestPage test;
    test.page.showTab(TradePage::TAB_TAKE);
    test.edit("takeText")->setPlainText(OFFER);
    test.button("buttonCheckOffer")->click();
    test.backend.done();
    Q_EMIT test.backend.decoded(TolledOffer(), QString());
    test.button("buttonPreviewTake")->click();
    test.backend.done();
    Q_EMIT test.backend.taken(TolledTake(), true, QString());
    QVERIFY(test.button("buttonTake")->isEnabled());
    QString question;
    answerBox(QMessageBox::Yes, &question);
    test.button("buttonTake")->click();
    for (const char* part : {"Toll output: 0.10000000 COIN to mHolder, for 10 GOLD", "tolls of 0.10000000 COIN",
                             "In all, 25.10045200 COIN leave this wallet"})
        QVERIFY2(question.contains(part), part);
    QCOMPARE(test.backend.calls.last(), QString("take"));
}

void TradeTests::screenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    AssetTest::screenshots("trade", [](const QString& prefix) {
        TestPage test;
        test.page.resize(1100, 900);
        test.page.show();
        test.fillCreate();
        test.find<QSpinBox>("parts")->setValue(2);
        test.button("buttonPreviewCreate")->click();
        OfferCreated dry;
        dry.needsSetup = true;
        dry.setupFee = 22600;
        test.backend.done();
        Q_EMIT test.backend.created(test.backend.lastCreate, dry, true, QString());
        shot(&test.page, prefix + "1-create-preview");
        OfferCreated made;
        made.offers << OFFER;
        Q_EMIT test.backend.created(test.backend.lastCreate, made, false, QString());
        shot(&test.page, prefix + "2-created");

        test.page.showTab(TradePage::TAB_TAKE);
        test.edit("takeText")->setPlainText(OFFER);
        OfferView offer = Offer("aa:0", "open", Amount("GOLD", "10"), Amount("", "25"));
        offer.mine = false;
        Q_EMIT test.backend.decoded(offer, QString());
        OfferTake take;
        take.offer = offer;
        take.youGive = Amount("", "25");
        take.youReceive = Amount("GOLD", "10");
        take.fee = 45200;
        take.address = "mMyAddress";
        Q_EMIT test.backend.taken(take, true, QString());
        shot(&test.page, prefix + "3-take-preview");
        shotBox("confirmTakeOffer", prefix + "4-take-confirm"); // the box is modal: the shot is set up before it opens
        test.button("buttonTake")->click();

        test.page.showTab(TradePage::TAB_MINE);
        test.box("showClosed")->setChecked(true);
        test.select("offerView", "aa:0");
        shot(&test.page, prefix + "5-my-offers");

        test.page.showTab(TradePage::TAB_SWAP);
        test.button("buttonNewKey")->click();
        test.select("htlcView", "rContractA");
        shot(&test.page, prefix + "6-swap");
    });
}
