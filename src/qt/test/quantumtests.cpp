// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "quantumtests.h"
#include "fakequantumbackend.h"

#include "qt/quantumdialog.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QLineEdit>
#include <QDir>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QTabWidget>
#include <QTableWidget>

static FakeQuantumBackend::ExposedAddress Row(const char* addr, qint64 amount, int utxos, bool onChain, bool signedMsg, bool sister, int received)
{
    FakeQuantumBackend::ExposedAddress a;
    a.address = addr;
    a.amount = amount;
    a.utxos = utxos;
    a.onChain = onChain;
    a.signedMessage = signedMsg;
    a.sisterChain = sister;
    a.received = received;
    return a;
}

static void Fill(FakeQuantumBackend& b)
{
    b.rows.clear();
    b.rows << Row("mfWxJ45yp2SFn7UciZyNpvDKrzbhyfKrY8", 1250000000, 2, true, false, false, 3);
    b.rows << Row("n3GNqMveyvaPvUbH469vDRadqpJMPc84JA", 300000000, 1, false, true, false, 1);
    FakeQuantumBackend::ExposedAddress a = Row("mzBc4XEFSdzCDcTxAgf6EZXgsZWpztRhef", 0, 1, false, false, true, 1);
    a.assets << "GOLD 25.00000000";
    a.label = "savings";
    b.rows << a;
    b.plan.ok = true;
    b.plan.amount = 1550000000;
    b.plan.utxos = 3;
    b.plan.assetUtxos = 1;
    b.plan.fee = 52000;
    b.plan.bytes = 520;
    b.plan.vbytes = 520;
}

static void ActivePQ(FakeQuantumBackend& b)
{
    b.pq.defined = true;
    b.pq.active = true;
    b.pq.outputBytes = 43;
    b.pq.spendWitness = 3773;
    b.pq.spendVBytes = 985;
    b.pq.spendWitnessBackup = 7927;
    b.migrationPlan.ok = true;
    b.migrationPlan.assets << "GOLD 25.00000000" << "GOLD! 1.00000000";
    b.migrationPlan.coin = b.plan;
    b.migrationPlan.coin.bytes = 485;
    b.migrationPlan.coin.vbytes = 485;
}

void QuantumTests::exposedTableTest()
{
    FakeQuantumBackend b;
    Fill(b);
    QuantumDialog d(&b);
    QTableWidget* t = d.exposedTable();
    QCOMPARE(t->rowCount(), 3);
    QCOMPARE(t->item(0, 5)->text(), QString("spent from"));
    QCOMPARE(t->item(1, 5)->text(), QString("signed a message"));
    QCOMPARE(t->item(2, 5)->text(), QString("sister chain"));
    QCOMPARE(t->item(0, 6)->text(), QString("3 (reused)"));
    QCOMPARE(t->item(2, 4)->text(), QString("GOLD 25.00000000"));
    QCOMPARE(t->item(2, 1)->text(), QString("savings"));
    QVERIFY(d.moveButton()->isEnabled());
}

void QuantumTests::emptyAndBusyTest()
{
    FakeQuantumBackend b;
    QuantumDialog d(&b);
    QCOMPARE(d.exposedTable()->rowCount(), 0);
    QVERIFY(!d.moveButton()->isEnabled());
    // Only an asset left: nothing for the coin move
    Fill(b);
    b.rows.removeFirst();
    b.rows.removeFirst();
    d.refresh();
    QCOMPARE(d.exposedTable()->rowCount(), 1);
    QVERIFY(!d.moveButton()->isEnabled());
    // A busy wallet keeps the table and says so
    b.busy = true;
    d.refresh();
    QCOMPARE(d.exposedTable()->rowCount(), 1);
    bool saysBusy = false;
    for (QLabel* l : d.findChildren<QLabel*>())
        saysBusy |= l->text().contains("busy");
    QVERIFY(saysBusy);
    b.busy = false;
}

void QuantumTests::moveFlowTest()
{
    FakeQuantumBackend b;
    Fill(b);
    QuantumDialog d(&b);
    QString asked, told;
    bool answer = false, toldError = false;
    d.confirm = [&](const QString&, const QString& text) { asked = text; return answer; };
    d.inform = [&](const QString&, const QString& text, bool error) { told = text; toldError = error; };

    // Cancel: dry run only
    d.moveClicked();
    QCOMPARE(b.planCalls, 1);
    QCOMPARE(b.moveCalls, 0);
    QVERIFY(asked.contains("520 bytes"));
    QVERIFY(asked.contains("0.00052"));
    QVERIFY(asked.contains("asset output"));
    QVERIFY(asked.contains("links these addresses"));

    // Yes: sent, result shown
    answer = true;
    b.done = b.plan;
    b.done.to = "mhNew1111111111111111111111111111";
    b.done.txid = "ab12";
    d.moveClicked();
    QCOMPARE(b.moveCalls, 1);
    QVERIFY(!toldError);
    QVERIFY(told.contains("ab12"));

    // Failure when sending
    b.done = FakeQuantumBackend::MovePlan();
    b.done.error = "locked";
    d.moveClicked();
    QVERIFY(toldError);
    QVERIFY(told.contains("Nothing was sent"));

    // Nothing to move: no question asked
    asked.clear();
    b.plan = FakeQuantumBackend::MovePlan();
    d.moveClicked();
    QVERIFY(asked.isEmpty());
    QVERIFY(!toldError);
}

void QuantumTests::accessibilityTest()
{
    FakeQuantumBackend b;
    Fill(b);
    ActivePQ(b);
    QuantumDialog d(&b);
    QVERIFY(!d.exposedTable()->accessibleName().isEmpty());
    QSet<QChar> keys;
    for (QAbstractButton* btn : d.findChildren<QAbstractButton*>()) {
        if (!qobject_cast<QPushButton*>(btn))
            continue;
        int amp = btn->text().indexOf('&');
        QVERIFY2(amp >= 0, qPrintable(btn->text()));
        QChar k = btn->text().at(amp + 1).toLower();
        QVERIFY2(!keys.contains(k), qPrintable(btn->text()));
        keys.insert(k);
    }
    for (int i = 0; i < d.tabWidget()->count(); i++) {
        QString t = d.tabWidget()->tabText(i);
        int amp = t.indexOf('&');
        QVERIFY(amp >= 0);
        QVERIFY2(!keys.contains(t.at(amp + 1).toLower()), qPrintable(t));
        keys.insert(t.at(amp + 1).toLower());
    }
}

void QuantumTests::pqHiddenUntilActiveTest()
{
    FakeQuantumBackend b;
    Fill(b);
    QuantumDialog d(&b);
    // Main net and testnet: not defined; regtest before activation: defined, not active. Both hide the tab.
    QCOMPARE(d.tabWidget()->count(), 1);
    QVERIFY(d.pqTab() == nullptr);
    b.pq.defined = true;
    d.refresh();
    QCOMPARE(d.tabWidget()->count(), 1);
    ActivePQ(b);
    d.refresh();
    QCOMPARE(d.tabWidget()->count(), 2);
    QVERIFY(d.pqTab() != nullptr);
    QCOMPARE(d.tabWidget()->tabText(1), QString("&Post-quantum"));
    bool explains = false;
    for (QLabel* l : d.pqTab()->findChildren<QLabel*>())
        explains |= l->text().contains("985 virtual bytes") && l->text().contains("3773 bytes") && l->text().contains("6.7 times");
    QVERIFY(explains);
    // A reorg back below activation hides it again
    b.pq.active = false;
    d.refresh();
    QCOMPARE(d.tabWidget()->count(), 1);
    QVERIFY(d.pqTab() == nullptr);
}

void QuantumTests::pqNewAddressTest()
{
    FakeQuantumBackend b;
    ActivePQ(b);
    QuantumDialog d(&b);
    QString told;
    d.inform = [&](const QString&, const QString& text, bool) { told = text; };
    d.newPQButton()->click();
    QVERIFY(d.pqAddressField()->text().startsWith("rcrt1z"));
    QVERIFY(!b.lastWrapped);
    d.pqWrappedBox()->setChecked(true);
    d.newPQButton()->click();
    QVERIFY(b.lastWrapped);
    QVERIFY(d.pqAddressField()->text().startsWith("2"));
    QCOMPARE(b.pq.handedOut, 2);
    b.pq.active = false;
    d.newPQClicked();
    QCOMPARE(told, QString("not active"));
}

void QuantumTests::pqMigrationTest()
{
    FakeQuantumBackend b;
    Fill(b);
    ActivePQ(b);
    QuantumDialog d(&b);
    QString asked, told;
    bool answer = false, toldError = false;
    d.confirm = [&](const QString&, const QString& text) { asked = text; return answer; };
    d.inform = [&](const QString&, const QString& text, bool error) { told = text; toldError = error; };
    d.migrateButton()->click();
    QCOMPARE(b.migrateCalls, 0);
    QVERIFY(asked.contains("GOLD 25.00000000, GOLD! 1.00000000"));
    QVERIFY(asked.contains("485 bytes"));
    QVERIFY(asked.contains("about 985 virtual bytes per input instead of about 148"));
    answer = true;
    b.migrationDone = b.migrationPlan;
    b.migrationDone.assetResults << "aa11" << "not sent: insufficient funds";
    b.migrationDone.coin.txid = "cc33";
    b.migrationDone.coin.to = "rcrt1zxyz";
    d.migrateClicked();
    QCOMPARE(b.migrateCalls, 1);
    QVERIFY(told.contains("GOLD 25.00000000: aa11"));
    QVERIFY(told.contains("not sent: insufficient funds"));
    QVERIFY(told.contains("cc33"));
    QVERIFY(!toldError);
    // Nothing exposed: no question
    asked.clear();
    b.migrationPlan.assets.clear();
    b.migrationPlan.coin = FakeQuantumBackend::MovePlan();
    d.migrateClicked();
    QVERIFY(asked.isEmpty());
    // Not active: the backend says why
    b.migrationPlan = FakeQuantumBackend::Migration();
    b.migrationPlan.error = "not active";
    d.migrateClicked();
    QVERIFY(toldError);
    QCOMPARE(told, QString("not active"));
}

void QuantumTests::screenshots()
{
    QString dir = qgetenv("QUANTUM_SCREENSHOTS");
    if (dir.isEmpty())
        QSKIP("QUANTUM_SCREENSHOTS not set");
    QDir().mkpath(dir);
    FakeQuantumBackend b;
    Fill(b);
    ActivePQ(b);
    QuantumDialog d(&b);
    d.show();
    QTest::qWait(200);
    QVERIFY(d.grab().save(dir + "/exposed-addresses.png"));
    d.newPQClicked();
    QString text = d.moveConfirmationText(b.plan);
    QVERIFY(!text.isEmpty());
    for (int i = 1; i < d.tabWidget()->count(); i++) {
        d.tabWidget()->setCurrentIndex(i);
        QTest::qWait(200);
        QVERIFY(d.grab().save(dir + QString("/post-quantum-tab.png")));
    }
}
