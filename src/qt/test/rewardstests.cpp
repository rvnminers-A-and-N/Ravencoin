// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "rewardstests.h"

#include "qt/assetlistmodel.h"
#include "qt/corerewardsbackend.h"
#include "qt/darkstyle.h"
#include "qt/platformstyle.h"
#include "qt/rewardspage.h"
#include "qt/sendcoinsdialog.h"

#include "assets/assets.h"
#include "assets/assetdb.h"
#include "assets/assetsnapshotdb.h"
#include "assets/rewards.h"
#include "assets/snapshotrequestdb.h"
#include "base58.h"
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
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>

static const qint64 UNIT = 100000000;

namespace {

/** A backend without a node. Addresses are valid if they start with "R". */
class FakeRewards : public RewardsBackend
{
public:
    AssetFeatureStatus currentStatus;
    int nHeight = 1000;
    QStringList assetList;
    QList<SnapshotEntry> snapshotList;
    QList<RewardSource> sourceList;
    QList<DistributionEntry> distributionList;
    QString requestError, cancelError;
    bool fLocked = false;
    bool fUnlock = true;
    bool fWorking = false;
    RewardRequest lastRequest;
    QStringList calls;
    std::weak_ptr<void> unlockHandle;

    AssetFeatureStatus status() const override { return currentStatus; }
    bool isSyncing() const override { return currentStatus.state == AssetFeatureStatus::Syncing; }
    int height() const override { return nHeight; }
    QStringList assets() const override { return assetList; }
    int unitsOf(const QString& asset) const override { return asset == "BETA" ? 0 : 2; }
    QList<SnapshotEntry> snapshots() const override { return snapshotList; }
    bool requestSnapshot(const QString& asset, int height, QString& error) override
    {
        if (!requestError.isEmpty()) {
            error = requestError;
            return false;
        }
        SnapshotEntry entry;
        entry.asset = asset;
        entry.height = height;
        snapshotList.append(entry);
        return true;
    }
    bool purgeSnapshot(const QString& asset, int height, QString& error) override
    {
        for (SnapshotEntry& entry : snapshotList) {
            if (entry.asset == asset && entry.height == height && entry.state == SnapshotEntry::Taken) {
                entry.state = SnapshotEntry::Missed;
                return true;
            }
        }
        error = "no snapshot";
        return false;
    }
    bool cancelSnapshot(const QString& asset, int height, QString& error) override
    {
        error = cancelError;
        for (int i = 0; i < snapshotList.size(); i++) {
            if (snapshotList[i].asset == asset && snapshotList[i].height == height) {
                snapshotList.removeAt(i);
                return true;
            }
        }
        return false;
    }
    int rewardHeight(int snapshotHeight) const override { return snapshotHeight + 60; }
    QList<RewardSource> rewardSources() const override { return sourceList; }
    QList<DistributionEntry> distributions() const override { return distributionList; }
    bool cancelDistribution(const QString& id, QString& error) override
    {
        error = cancelError;
        calls << "stop " + id;
        return cancelError.isEmpty();
    }
    bool start(const QString& what) { if (fWorking) return false; calls << what; return fWorking = true; }
    bool startHolders(const QString& asset, int height) override { return start(QString("holders %1 %2").arg(asset).arg(height)); }
    bool startPreview(const RewardRequest& request) override { lastRequest = request; return start("preview"); }
    bool startFee(const RewardRequest& request) override { lastRequest = request; return start("fee"); }
    bool startDistribution(const RewardRequest& request) override { lastRequest = request; return start("distribute"); }
    bool isWorking() const override { return fWorking; }
    bool isValidAddress(const QString& address) const override { return address.startsWith("R"); }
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

    void finishHolders(const QString& asset, int height, const QList<HolderEntry>& holders, const QString& error = QString()) { fWorking = false; Q_EMIT holdersReady(asset, height, holders, error); }
    void finishPreview(const RewardPreview& preview, const QString& error = QString()) { fWorking = false; Q_EMIT previewReady(lastRequest, preview, error); }
    void finishFee(qint64 fee, const QString& error = QString()) { fWorking = false; Q_EMIT feeReady(lastRequest, fee, error); }
    void finishDistribution(const QString& error = QString()) { fWorking = false; Q_EMIT distributionStarted(lastRequest, error); }
    void changed() { Q_EMIT statusChanged(); }
};

SnapshotEntry Snapshot(const QString& asset, int height, SnapshotEntry::State state)
{
    SnapshotEntry entry;
    entry.asset = asset;
    entry.height = height;
    entry.state = state;
    return entry;
}

RewardSource Source(const QString& name, bool fCoin, int units, qint64 available)
{
    RewardSource source;
    source.name = name;
    source.fCoin = fCoin;
    source.units = units;
    source.available = available;
    return source;
}

DistributionEntry Distribution(const QString& id, DistributionEntry::State state, int transactions, int sent, int confirmed)
{
    DistributionEntry entry;
    entry.id = id;
    entry.request.asset = "ALPHA";
    entry.request.height = 900;
    entry.request.reward = "COIN";
    entry.request.amount = 250 * UNIT;
    entry.state = state;
    entry.transactions = transactions;
    for (int i = 0; i < sent; i++)
        entry.txids << QString("%1").arg(i + 1, 64, 16, QChar('0'));
    entry.confirmed = confirmed;
    return entry;
}

void FillBackend(FakeRewards& backend)
{
    backend.assetList = QStringList({"ALPHA", "BETA"});
    backend.snapshotList = {Snapshot("ALPHA", 900, SnapshotEntry::Taken), Snapshot("ALPHA", 980, SnapshotEntry::Taken), Snapshot("BETA", 1020, SnapshotEntry::Waiting), Snapshot("GAMMA", 800, SnapshotEntry::Missed)};
    backend.sourceList = {Source("COIN", true, 8, 500 * UNIT), Source("BETA", false, 0, 1000 * UNIT)};
    backend.distributionList = {Distribution("d1", DistributionEntry::UnderWay, 3, 2, 1), Distribution("d2", DistributionEntry::Complete, 1, 1, 1), Distribution("d3", DistributionEntry::NoFunds, 2, 0, 0)};
    backend.distributionList[1].request.height = 700;
    backend.distributionList[2].request.height = 600;
}

RewardPreview Preview()
{
    RewardPreview preview;
    RewardPreview::Payment a;
    a.address = "Ralice";
    a.holds = 75 * UNIT;
    a.amount = 7500000050;
    RewardPreview::Payment b;
    b.address = "Rbob";
    b.holds = 25 * UNIT;
    b.amount = 2500000049;
    preview.payments << a << b;
    preview.holders = 4;
    preview.excluded = 1;
    preview.unknown << "Rnobody";
    preview.total = 10000000099;
    preview.remainder = 1;
    preview.transactions = 1;
    return preview;
}

std::unique_ptr<const PlatformStyle>& Style()
{
    static std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    return style;
}

struct TestPage
{
    FakeRewards backend;
    RewardsPage page;

    TestPage() : page(Style().get())
    {
        page.confirmDelay = 0;
        FillBackend(backend);
        page.setBackend(&backend);
    }
    template <typename T> T* find(const char* name) { T* widget = page.findChild<T*>(name); Q_ASSERT(widget); return widget; }
    QPushButton* button(const char* name) { return find<QPushButton>(name); }
    QLabel* label(const char* name) { return find<QLabel>(name); }
    AssetTableView* view(const char* name) { return find<AssetTableView>(name); }
    void select(const char* name, const QString& id)
    {
        AssetTableView* table = view(name);
        for (int row = 0; row < table->model()->rowCount(); row++) {
            if (table->model()->index(row, 0).data(AssetListModel::IdRole).toString() == id) {
                table->selectRow(row);
                return;
            }
        }
        QFAIL("no such row");
    }
    /** A form that can be previewed */
    void fillForm(const QString& amount = "100")
    {
        QComboBox* snapshot = find<QComboBox>("formSnapshot");
        snapshot->setCurrentIndex(snapshot->findData("900:ALPHA"));
        find<QLineEdit>("formAmount")->setText(amount);
    }
};

/** Answer the next message box, and keep its texts */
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
            QAbstractButton* button = box->button(answer);
            if (!button)
                button = box->buttons().first();
            button->setEnabled(true);
            button->click();
            return;
        }
        qWarning("no message box");
    });
}

} // namespace

void RewardsTests::initTestCase()
{
    qRegisterMetaType<RewardRequest>("RewardRequest");
    qRegisterMetaType<RewardPreview>("RewardPreview");
    qRegisterMetaType<QList<HolderEntry> >("QList<HolderEntry>");
}

void RewardsTests::listModelTest()
{
    AssetListModel model(QStringList() << "Name" << "Amount", QList<int>() << 1, nullptr);
    AssetListProxy proxy(nullptr);
    proxy.setSourceModel(&model);
    auto row = [](const QString& id, qlonglong amount) {
        AssetListRow entry;
        entry.id = id;
        entry.texts << id << QString::number(amount);
        entry.keys << QVariant() << amount;
        return entry;
    };
    // Neighbours that are the same number as a double, and as a text in another order
    model.setRows({row("b", 2100000000000000001LL), row("a", 2100000000000000000LL), row("C", 9)});
    proxy.sort(1, Qt::AscendingOrder);
    QCOMPARE(proxy.index(0, 0).data().toString(), QString("C"));
    QCOMPARE(proxy.index(1, 0).data().toString(), QString("a"));
    QCOMPARE(proxy.index(2, 0).data().toString(), QString("b"));
    proxy.sort(0, Qt::AscendingOrder);
    QCOMPARE(proxy.index(2, 0).data().toString(), QString("C"));

    QSignalSpy reset(&model, SIGNAL(modelReset()));
    QSignalSpy changed(&model, SIGNAL(dataChanged(QModelIndex,QModelIndex,QVector<int>)));
    model.setRows({row("b", 1), row("a", 2), row("C", 3)});
    QCOMPARE(reset.count(), 0);
    QCOMPARE(changed.count(), 1);
    model.setRows({row("b", 1), row("a", 2)});
    QCOMPARE(reset.count(), 1);
    QCOMPARE(model.rowOf("a"), 1);
    QCOMPARE(model.rowOf("C"), -1);

    proxy.setText(" A ");
    QCOMPARE(proxy.rowCount(), 1);
    QVERIFY(proxy.isFiltered());
    QCOMPARE(model.index(1, 1).data(Qt::AccessibleTextRole).toString(), QString("Amount: 2"));
}

void RewardsTests::statesTest()
{
    TestPage test;
    QVERIFY(test.page.banner()->text().isEmpty());
    QVERIFY(test.page.tabs()->isEnabled());

    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, "no index");
    test.backend.changed();
    QCOMPARE(test.page.banner()->text(), QString("no index"));
    QVERIFY(!test.page.tabs()->isEnabled());
    QCOMPARE(test.view("snapshotView")->model()->rowCount(), 0);
    QCOMPARE(test.label("formText")->text(), QString("no index"));

    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, "syncing");
    test.backend.changed();
    QCOMPARE(test.page.banner()->text(), QString("syncing"));
    QVERIFY(test.page.tabs()->isEnabled());
    QCOMPARE(test.view("snapshotView")->model()->rowCount(), 4);

    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.snapshotList.clear();
    test.backend.distributionList.clear();
    test.backend.sourceList.clear();
    test.backend.changed();
    QVERIFY(!test.view("snapshotView")->shownEmptyText().isEmpty());
    QVERIFY(!test.view("holderView")->shownEmptyText().isEmpty());
    QVERIFY(!test.view("paymentView")->shownEmptyText().isEmpty());
    QVERIFY(!test.view("distributionView")->shownEmptyText().isEmpty());
    QVERIFY(test.label("formText")->text().contains("no snapshot"));
    QVERIFY(!test.button("buttonPreview")->isEnabled());

    // A page without a backend doesn't do anything
    RewardsPage empty(Style().get());
    empty.show();
    QVERIFY(!empty.findChild<QPushButton*>("buttonRequest")->isEnabled());
}

void RewardsTests::requestTest()
{
    TestPage test;
    QComboBox* asset = test.find<QComboBox>("requestAsset");
    QSpinBox* height = test.find<QSpinBox>("requestHeight");
    QCOMPARE(height->value(), 1010);
    QVERIFY(!test.button("buttonRequest")->isEnabled());
    QCOMPARE(asset->count(), 2);

    asset->setEditText("DELTA/SUB");
    QVERIFY(test.button("buttonRequest")->isEnabled());
    height->setValue(1000);
    QVERIFY(!test.button("buttonRequest")->isEnabled());
    QVERIFY(test.label("requestText")->text().contains("still to come"));
    height->setValue(1005);
    QVERIFY(test.label("requestText")->text().contains("in 5 blocks"));
    QVERIFY(test.label("requestText")->text().contains("1065"));

    test.backend.requestError = "asset does not exist";
    QString text;
    AnswerBox(QMessageBox::Ok, &text);
    test.button("buttonRequest")->click();
    QVERIFY(text.contains("asset does not exist"));
    QCOMPARE(asset->currentText(), QString("DELTA/SUB"));

    test.backend.requestError.clear();
    test.button("buttonRequest")->click();
    QCOMPARE(test.backend.snapshotList.last().asset, QString("DELTA/SUB"));
    QCOMPARE(test.backend.snapshotList.last().height, 1005);
    QCOMPARE(test.view("snapshotView")->model()->rowCount(), 5);
    QVERIFY(test.label("requestText")->text().contains("Requested"));
    QVERIFY(asset->currentText().isEmpty());

    // What is typed survives a reload
    asset->setEditText("EPS");
    test.backend.changed();
    QCOMPARE(asset->currentText(), QString("EPS"));

    test.page.focusAsset("ZETA");
    QCOMPARE(asset->currentText(), QString("ZETA"));
}

void RewardsTests::cancelTest()
{
    TestPage test;
    QVERIFY(!test.button("buttonCancelSnapshot")->isEnabled());
    test.select("snapshotView", "900:ALPHA");
    QVERIFY(!test.button("buttonCancelSnapshot")->isEnabled()); // rewards refer to it
    QVERIFY(test.button("buttonHolders")->isEnabled());
    test.select("snapshotView", "1020:BETA");
    QVERIFY(test.button("buttonCancelSnapshot")->isEnabled());
    QVERIFY(!test.button("buttonHolders")->isEnabled());
    QVERIFY(!test.button("buttonDistribute")->isEnabled());

    // The selection stays when blocks come
    test.backend.nHeight++;
    test.backend.changed();
    QVERIFY(test.button("buttonCancelSnapshot")->isEnabled());

    QString text;
    QMessageBox::StandardButton defaultButton;
    AnswerBox(QMessageBox::No, &text, &defaultButton);
    test.button("buttonCancelSnapshot")->click();
    QCOMPARE(defaultButton, QMessageBox::No);
    QVERIFY(text.contains("BETA at block 1020"));
    QCOMPARE(test.backend.snapshotList.size(), 4);

    AnswerBox(QMessageBox::Yes);
    test.button("buttonCancelSnapshot")->click();
    QCOMPARE(test.backend.snapshotList.size(), 3);
    QCOMPARE(test.view("snapshotView")->model()->rowCount(), 3);

    test.select("snapshotView", "800:GAMMA");
    QVERIFY(test.button("buttonCancelSnapshot")->isEnabled());

    test.find<QLineEdit>("snapshotText")->setText("gamma");
    QCOMPARE(test.view("snapshotView")->model()->rowCount(), 1);
    test.find<QLineEdit>("snapshotText")->setText("nothing");
    QVERIFY(test.view("snapshotView")->shownEmptyText().contains("No snapshot matches"));
}

void RewardsTests::purgeTest()
{
    TestPage test;
    QVERIFY(!test.button("buttonPurgeSnapshot")->isEnabled());
    test.select("snapshotView", "900:ALPHA");
    QVERIFY(!test.button("buttonPurgeSnapshot")->isEnabled()); // a reward from it is under way
    QVERIFY(test.button("buttonPurgeSnapshot")->toolTip().contains("under way"));
    test.select("snapshotView", "1020:BETA");
    QVERIFY(!test.button("buttonPurgeSnapshot")->isEnabled()); // not taken yet
    test.select("snapshotView", "980:ALPHA");
    QVERIFY(test.button("buttonPurgeSnapshot")->isEnabled());

    QString text;
    QMessageBox::StandardButton defaultButton;
    AnswerBox(QMessageBox::No, &text, &defaultButton);
    test.button("buttonPurgeSnapshot")->click();
    QCOMPARE(defaultButton, QMessageBox::No);
    QVERIFY(text.contains("ALPHA at block 980"));
    QCOMPARE(test.backend.snapshotList[1].state, SnapshotEntry::Taken);

    AnswerBox(QMessageBox::Yes);
    test.button("buttonPurgeSnapshot")->click();
    QCOMPARE(test.backend.snapshotList[1].state, SnapshotEntry::Missed);
    // Then the request can go
    test.select("snapshotView", "980:ALPHA");
    QVERIFY(!test.button("buttonPurgeSnapshot")->isEnabled());
    QVERIFY(test.button("buttonCancelSnapshot")->isEnabled());
}

void RewardsTests::holdersTest()
{
    TestPage test;
    test.select("snapshotView", "900:ALPHA");
    test.button("buttonHolders")->click();
    QCOMPARE(test.backend.calls, QStringList({"holders ALPHA 900"}));
    QCOMPARE(test.page.tabs()->currentIndex(), (int)RewardsPage::TAB_HOLDERS);
    QVERIFY(test.label("holdersTitle")->text().contains("Reading"));

    HolderEntry a, b;
    a.address = "Ralice";
    a.amount = 123456789 * UNIT + 50000000;
    b.address = "Rbob";
    b.amount = 25 * UNIT;
    test.backend.finishHolders("ALPHA", 900, {b, a});
    AssetTableView* view = test.view("holderView");
    QCOMPARE(view->model()->rowCount(), 2);
    QCOMPARE(view->model()->index(0, 0).data().toString(), QString("Ralice")); // the largest first
    QCOMPARE(view->model()->index(0, 1).data().toString().remove(QChar(0x2009)), QString("123456789.50"));
    QCOMPARE(view->model()->index(1, 1).data().toString(), QString("25.00"));
    test.button("buttonCopyHolders")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("Ralice,123456789.50\nRbob,25.00"));
    test.find<QLineEdit>("holdersText")->setText("bob");
    QCOMPARE(view->model()->rowCount(), 1);

    test.page.showTab(0);
    test.button("buttonHolders")->click();
    test.backend.finishHolders("ALPHA", 900, {}, "gone");
    QVERIFY(test.label("holdersTitle")->text().contains("gone"));
    QVERIFY(!test.button("buttonCopyHolders")->isEnabled());
}

void RewardsTests::formTest()
{
    TestPage test;
    QLineEdit* amount = test.find<QLineEdit>("formAmount");
    QComboBox* snapshot = test.find<QComboBox>("formSnapshot");
    QComboBox* reward = test.find<QComboBox>("formReward");
    QLabel* text = test.label("formText");
    QCOMPARE(snapshot->count(), 2); // only those that were taken

    // Too early
    test.select("snapshotView", "980:ALPHA");
    test.button("buttonDistribute")->click();
    QCOMPARE(snapshot->currentData().toString(), QString("980:ALPHA"));
    QVERIFY(text->text().contains("in 40 blocks"));
    QVERIFY(!test.button("buttonPreview")->isEnabled());

    snapshot->setCurrentIndex(snapshot->findData("900:ALPHA"));
    QVERIFY(text->text().contains("Enter the amount"));
    for (const QString& bad : {"0", "x", "-1", "1.123456789", "500.00000001", "1.2.3", "1e3"}) {
        amount->setText(bad);
        QVERIFY2(!test.button("buttonPreview")->isEnabled(), qPrintable(bad));
        QVERIFY(!text->text().isEmpty());
    }
    amount->setText("500.00000000");
    QVERIFY(test.button("buttonPreview")->isEnabled());

    // The decimals of the asset
    reward->setCurrentIndex(reward->findData("BETA"));
    amount->setText("1.5");
    QVERIFY(!test.button("buttonPreview")->isEnabled());
    QVERIFY(text->text().contains("up to 0 decimals"));
    amount->setText("1 000");
    QVERIFY(test.button("buttonPreview")->isEnabled());
    QCOMPARE(test.label("formAmountText")->text().remove(QChar(0x2009)), QString("Available: 1000 BETA"));

    QPlainTextEdit* exceptions = test.find<QPlainTextEdit>("formExceptions");
    exceptions->setPlainText("Rone, Rtwo\nRone;Xthree");
    QVERIFY(text->text().contains("Xthree is not an address"));
    exceptions->setPlainText("Rone, Rtwo\nRone");
    QVERIFY(test.button("buttonPreview")->isEnabled());
    test.find<QLineEdit>("formChange")->setText("bad");
    QVERIFY(!test.button("buttonPreview")->isEnabled());
    test.find<QLineEdit>("formChange")->setText("Rchange");

    test.button("buttonPreview")->click();
    QCOMPARE(test.backend.lastRequest.exceptions, QStringList({"Rone", "Rtwo"}));
    QCOMPARE(test.backend.lastRequest.changeAddress, QString("Rchange"));
    QCOMPARE(test.backend.lastRequest.reward, QString("BETA"));
    QCOMPARE(test.backend.lastRequest.amount, 1000 * UNIT);
    QVERIFY(!test.button("buttonPreview")->isEnabled()); // working
}

void RewardsTests::previewTest()
{
    TestPage test;
    test.fillForm("100.00000100");
    QVERIFY(!test.button("buttonReview")->isEnabled());
    test.button("buttonPreview")->click();
    QCOMPARE(test.backend.lastRequest.amount, 10000000100LL);
    test.backend.finishPreview(Preview());

    AssetTableView* view = test.view("paymentView");
    QCOMPARE(view->model()->rowCount(), 2);
    QCOMPARE(view->model()->index(0, 3).data().toString(), QString("75.00000050"));
    QCOMPARE(view->model()->index(1, 3).data().toString(), QString("25.00000049"));
    QCOMPARE(view->model()->index(0, 1).data().toString(), QString("75.00"));
    const QString text = test.label("previewText")->text();
    QVERIFY(text.contains("Holders: 4. Excluded: 1. Paid: 2"));
    QVERIFY(text.contains("100.00000099 COIN"));
    QVERIFY(text.contains("0.00000001 COIN is not paid"));
    QVERIFY(text.contains("too small to be paid: 1"));
    QVERIFY(text.contains("Rnobody"));
    QVERIFY(test.button("buttonReview")->isEnabled());

    // A block or a balance doesn't make it void, another form does
    test.backend.nHeight++;
    test.backend.changed();
    QVERIFY(test.button("buttonReview")->isEnabled());
    test.find<QLineEdit>("formAmount")->setText("100");
    QVERIFY(!test.button("buttonReview")->isEnabled());
    QCOMPARE(view->model()->rowCount(), 0);
    QVERIFY(test.label("previewText")->text().isEmpty());

    test.button("buttonPreview")->click();
    test.backend.finishPreview(RewardPreview(), "nobody to pay");
    QVERIFY(test.label("formText")->text().contains("nobody to pay"));
    QVERIFY(!test.button("buttonReview")->isEnabled());

    // A preview that comes after the form was changed doesn't count
    test.button("buttonPreview")->click();
    test.find<QLineEdit>("formAmount")->setText("50");
    test.backend.finishPreview(Preview());
    QVERIFY(!test.button("buttonReview")->isEnabled());

    test.backend.fLocked = true;
    test.button("buttonPreview")->click();
    test.backend.finishPreview(Preview());
    QVERIFY(test.label("formText")->text().contains("locked"));
}

void RewardsTests::distributeTest()
{
    TestPage test;
    test.fillForm();
    auto preview = [&test]() {
        test.button("buttonPreview")->click();
        test.backend.finishPreview(Preview());
    };
    preview();

    // The passphrase isn't given
    test.backend.fUnlock = false;
    test.button("buttonReview")->click();
    QCOMPARE(test.backend.calls, QStringList({"preview"}));

    // Not enough for the fee
    test.backend.fUnlock = true;
    test.button("buttonReview")->click();
    QVERIFY(!test.backend.unlockHandle.expired());
    QString text;
    AnswerBox(QMessageBox::Ok, &text);
    test.backend.finishFee(0, "Insufficient funds");
    QVERIFY(text.contains("Insufficient funds"));
    QVERIFY(test.backend.unlockHandle.expired()); // locked again

    // The user says no
    test.button("buttonReview")->click();
    QMessageBox::StandardButton defaultButton;
    AnswerBox(QMessageBox::Cancel, &text, &defaultButton);
    test.backend.finishFee(1234567);
    QVERIFY(text.contains("ALPHA at block 900"));
    QVERIFY(text.contains("100.00000099 COIN"));
    QVERIFY(text.contains("0.01234567 COIN"));
    QVERIFY(text.contains("can't be taken back"));
    QVERIFY(defaultButton != QMessageBox::Yes);
    QVERIFY(!test.backend.calls.contains("distribute"));
    QVERIFY(test.backend.unlockHandle.expired());

    // Yes, but the node refuses
    test.button("buttonReview")->click();
    AnswerBox(QMessageBox::Yes);
    test.backend.finishFee(1234567);
    QCOMPARE(test.backend.calls.last(), QString("distribute"));
    QVERIFY(!test.backend.unlockHandle.expired()); // unlocked until it is done
    AnswerBox(QMessageBox::Ok, &text);
    test.backend.finishDistribution("already");
    QVERIFY(text.contains("already"));
    QVERIFY(test.backend.unlockHandle.expired());

    // Yes
    test.button("buttonReview")->click();
    AnswerBox(QMessageBox::Yes);
    test.backend.finishFee(1234567);
    DistributionEntry entry = Distribution("new", DistributionEntry::UnderWay, 1, 1, 0);
    entry.request = test.backend.lastRequest;
    test.backend.distributionList << entry;
    test.backend.finishDistribution();
    QCOMPARE(test.page.tabs()->currentIndex(), (int)RewardsPage::TAB_DISTRIBUTIONS);
    QVERIFY(test.label("distributionText")->text().contains(entry.txids.first()));
    QVERIFY(test.find<QLineEdit>("formAmount")->text().isEmpty()); // not sent twice by a second click
    QVERIFY(!test.button("buttonReview")->isEnabled());

    // The form changed while the fee was worked out
    test.fillForm();
    preview();
    test.button("buttonReview")->click();
    test.find<QLineEdit>("formAmount")->setText("99");
    test.backend.calls.clear();
    test.backend.finishFee(1);
    QVERIFY(test.backend.calls.isEmpty());
    QVERIFY(test.backend.unlockHandle.expired());
}

void RewardsTests::distributionsTest()
{
    TestPage test;
    AssetTableView* view = test.view("distributionView");
    QCOMPARE(view->model()->rowCount(), 3);
    QVERIFY(!test.button("buttonCancelDistribution")->isEnabled());

    test.select("distributionView", "d1");
    QString text = test.label("distributionText")->text();
    QVERIFY(text.contains("Under way"));
    QVERIFY(text.contains("2 sent, 1 in a block, 3 in all"));
    QVERIFY(!text.contains("Paid by the wallet"));
    test.backend.distributionList[0].wallet = "second.dat";
    test.backend.changed();
    QVERIFY(test.label("distributionText")->text().contains("Paid by the wallet second.dat"));
    test.button("buttonCopyTransactions")->click();
    QCOMPARE(QApplication::clipboard()->text().split("\n").size(), 2);

    test.backend.fLocked = true;
    test.backend.changed();
    QVERIFY(test.label("distributionText")->text().contains("wallet is locked"));

    test.select("distributionView", "d2");
    QVERIFY(!test.button("buttonCancelDistribution")->isEnabled()); // complete
    QVERIFY(test.label("distributionText")->text().contains("All payments"));

    test.select("distributionView", "d3");
    QVERIFY(test.label("distributionText")->text().contains("Not enough coins"));
    QVERIFY(!test.button("buttonCopyTransactions")->isEnabled());
    AnswerBox(QMessageBox::No, &text);
    test.button("buttonCancelDistribution")->click();
    QVERIFY(text.contains("can't be taken back"));
    QVERIFY(test.backend.calls.isEmpty());
    AnswerBox(QMessageBox::Yes);
    test.button("buttonCancelDistribution")->click();
    QCOMPARE(test.backend.calls, QStringList({"stop d3"}));

    // Every state says something
    for (int state = DistributionEntry::UnderWay; state <= DistributionEntry::Failed; state++) {
        for (bool fActive : {true, false}) {
            test.backend.distributionList[0].state = (DistributionEntry::State)state;
            test.backend.distributionList[0].fActive = fActive;
            test.backend.changed();
            test.select("distributionView", "d1");
            QVERIFY(test.label("distributionText")->text().size() > 40);
        }
    }
}

void RewardsTests::accessibilityTest()
{
    TestPage test;
    QVERIFY(!test.page.accessibleName().isEmpty());

    for (QWidget* widget : test.page.findChildren<QWidget*>()) {
        if (!widget->objectName().startsWith("qt_") && widget->focusPolicy() != Qt::NoFocus && !widget->objectName().isEmpty()) {
            bool fNamed = !widget->accessibleName().isEmpty();
            if (QAbstractButton* button = qobject_cast<QAbstractButton*>(widget))
                fNamed |= !button->text().isEmpty();
            for (QLabel* label : test.page.findChildren<QLabel*>())
                fNamed |= label->buddy() == widget;
            if (qobject_cast<QTabWidget*>(widget) || qobject_cast<QLabel*>(widget))
                fNamed = true;
            QVERIFY2(fNamed, qPrintable(widget->objectName() + " " + widget->metaObject()->className()));
        }
    }

    // No key is used twice on one tab, nor by the left bar of the window (O, S, R, T, C, M, E, W) and its menus (F, W, H)
    for (int tab = 0; tab < test.page.tabs()->count(); tab++) {
        QStringList keys = {"Alt+O", "Alt+S", "Alt+R", "Alt+T", "Alt+C", "Alt+M", "Alt+E", "Alt+W", "Alt+F", "Alt+H"};
        QStringList texts;
        for (int i = 0; i < test.page.tabs()->count(); i++)
            texts.append(test.page.tabs()->tabText(i));
        for (QAbstractButton* button : test.page.tabs()->widget(tab)->findChildren<QAbstractButton*>())
            texts.append(button->text());
        for (QLabel* label : test.page.tabs()->widget(tab)->findChildren<QLabel*>()) {
            if (label->buddy())
                texts.append(label->text());
        }
        for (const QString& text : texts) {
            const QString key = QKeySequence::mnemonic(text).toString();
            QVERIFY2(key.isEmpty() || !keys.contains(key), qPrintable(text));
            keys.append(key);
        }
    }
}

void RewardsTests::coreBackendTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    const bool fIndexBefore = fAssetIndex;
    CRewardSnapshot request("CORE", "RVN", "", 100 * COIN, 1);

    {
        CoreRewardsBackend backend;
        fAssetIndex = false;
        QCOMPARE(backend.status().state, AssetFeatureStatus::Unavailable);
        QVERIFY(backend.status().text.contains("-assetindex"));
        fAssetIndex = true;

        std::unique_ptr<CSnapshotRequestDB> requestDb(new CSnapshotRequestDB(1 << 20, true, true));
        std::unique_ptr<CAssetSnapshotDB> snapshotDb(new CAssetSnapshotDB(1 << 20, true, true));
        std::unique_ptr<CDistributeSnapshotRequestDB> distributeDb(new CDistributeSnapshotRequestDB(1 << 20, true, true));
        CSnapshotRequestDB* requestBefore = pSnapshotRequestDb;
        CAssetSnapshotDB* snapshotBefore = pAssetSnapshotDb;
        CDistributeSnapshotRequestDB* distributeBefore = pDistributeSnapshotDb;
        CAssetsDB* assetsDbBefore = passetsdb;
        std::unique_ptr<CAssetsDB> assetsDb;
        if (!passetsdb) {
            assetsDb.reset(new CAssetsDB(1 << 20, true, true));
            passetsdb = assetsDb.get();
        }
        pSnapshotRequestDb = nullptr;
        QCOMPARE(backend.status().state, AssetFeatureStatus::Unavailable);
        QVERIFY(!backend.status().text.contains("-assetindex"));

        pSnapshotRequestDb = requestDb.get();
        pAssetSnapshotDb = snapshotDb.get();
        pDistributeSnapshotDb = distributeDb.get();
        // Where assets are active from the first block, this node is still synchronizing
        QCOMPARE(backend.status().state, AreAssetsDeployed() ? AssetFeatureStatus::Syncing : AssetFeatureStatus::NotActive);

        QString error;
        QSignalSpy changed(&backend, SIGNAL(rewardsChanged()));
        QVERIFY(!backend.requestSnapshot("core", 10, error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!backend.requestSnapshot("CORE!", 10, error));
        QVERIFY(!backend.requestSnapshot("NOSUCHASSET", 10, error));

        // Requests, as the database has them
        QVERIFY(pSnapshotRequestDb->ScheduleSnapshot("CORE", 10));
        QVERIFY(pSnapshotRequestDb->ScheduleSnapshot("GONE", 0));
        QList<SnapshotEntry> snapshots = backend.snapshots();
        QCOMPARE(snapshots.size(), 2);
        for (const SnapshotEntry& entry : snapshots)
            QCOMPARE(entry.state, entry.asset == "CORE" ? SnapshotEntry::Waiting : SnapshotEntry::Missed);
        QVERIFY(backend.cancelSnapshot("CORE", 10, error));
        QCOMPARE(backend.snapshots().size(), 1);
        QVERIFY(changed.wait());
        QCOMPARE(backend.rewardHeight(100), GetRewardHeight(100));

        // Distributions
        CRewardPayer payer("wallet.dat", "");
        QVERIFY(AddDistributeRewardSnapshot(request, payer));
        QList<DistributionEntry> distributions = backend.distributions();
        QCOMPARE(distributions.size(), 1);
        QCOMPARE(distributions[0].request.asset, QString("CORE"));
        QCOMPARE(distributions[0].request.amount, (qint64)(100 * COIN));
        QCOMPARE(distributions[0].state, DistributionEntry::UnderWay);
        QCOMPARE(distributions[0].wallet, QString("wallet.dat"));
        QVERIFY(distributions[0].fActive);
        QVERIFY(changed.wait());
        QVERIFY(backend.cancelDistribution(distributions[0].id, error));
        QVERIFY(!backend.cancelDistribution(distributions[0].id, error));
        QVERIFY(!error.isEmpty());
        QVERIFY(backend.distributions().isEmpty());

        // Work in the background
        QSignalSpy holders(&backend, SIGNAL(holdersReady(QString,int,QList<HolderEntry>,QString)));
        QVERIFY(backend.startHolders("CORE", 1));
        QVERIFY(!backend.startHolders("CORE", 1));
        QVERIFY(holders.wait());
        QVERIFY(!holders.first().at(3).toString().isEmpty());
        QVERIFY(!backend.isWorking());
        QVERIFY(!backend.startPreview(RewardRequest())); // no wallet
        QVERIFY(!backend.unlockWallet());

        pSnapshotRequestDb = requestBefore;
        pAssetSnapshotDb = snapshotBefore;
        pDistributeSnapshotDb = distributeBefore;
        passetsdb = assetsDbBefore;
    }
    fAssetIndex = fIndexBefore;
}

void RewardsTests::screenshots()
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

            const QString prefix = QString("%1/%2-%3-rewards-").arg(dir, fDark ? "dark" : "light", fLarge ? "large" : "normal");
            TestPage test;
            test.page.resize(1100, 720);
            test.page.show();
            auto shot = [&test, &prefix](const QString& name) {
                QTest::qWait(50);
                QVERIFY(test.page.grab().save(prefix + name + ".png"));
            };
            auto shotBox = [&prefix](const QString& object, const QString& name) {
                QTimer::singleShot(50, qApp, [prefix, object, name]() {
                    for (QWidget* widget : QApplication::topLevelWidgets()) {
                        if (widget->objectName() == object) {
                            widget->grab().save(prefix + name + ".png");
                            widget->close();
                        }
                    }
                });
            };
            test.select("snapshotView", "1020:BETA");
            test.find<QComboBox>("requestAsset")->setEditText("ALPHA");
            shot("snapshots");
            shotBox("cancelSnapshot", "cancel");
            test.button("buttonCancelSnapshot")->click();

            test.select("snapshotView", "900:ALPHA");
            test.button("buttonHolders")->click();
            QList<HolderEntry> holders;
            for (int i = 0; i < 12; i++) {
                HolderEntry entry;
                entry.address = QString("RHolderAddressNumber%1xxxxxxxxxxxxx").arg(i, 2, 10, QChar('0'));
                entry.amount = (i + 1) * (i + 1) * 12345 * 1000000LL;
                holders << entry;
            }
            test.backend.finishHolders("ALPHA", 900, holders);
            shot("holders");

            test.fillForm("100.00000100");
            test.find<QPlainTextEdit>("formExceptions")->setPlainText("RHolderAddressNumber11xxxxxxxxxxxxx");
            test.page.showTab(2);
            test.button("buttonPreview")->click();
            RewardPreview preview = Preview();
            preview.payments[0].address = holders[3].address;
            preview.payments[1].address = holders[2].address;
            test.backend.finishPreview(preview);
            shot("preview");
            test.button("buttonReview")->click();
            shotBox("confirmRewards", "confirm");
            test.backend.finishFee(1234567);

            test.page.showTab(3);
            test.select("distributionView", "d1");
            shot("payments");
            test.backend.fLocked = true;
            test.backend.changed();
            shot("payments-locked");

            test.page.showTab(0);
            test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, CoreRewardsBackend::tr("Snapshots and rewards need the asset index, which is off. Add assetindex=1 to the configuration file, or start with -assetindex. The node then has to read all blocks again once (-reindex), which takes hours."));
            test.backend.changed();
            shot("state-no-index");
            test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, CoreRewardsBackend::tr("The node is still synchronizing. Snapshots of blocks that are still to come are taken meanwhile; rewards are paid when it has finished."));
            test.backend.changed();
            shot("state-syncing");
            test.backend.currentStatus = AssetFeatureStatus();
            test.backend.snapshotList.clear();
            test.backend.changed();
            shot("state-empty");
        }
    }
    darkModeEnabled = false;
    qApp->setStyleSheet(QString());
    QApplication::setStyle("fusion");
    QApplication::setPalette(QApplication::style()->standardPalette());
    QApplication::setFont(font);
}
