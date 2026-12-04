// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_QUANTUMTESTS_H
#define RAVEN_QT_TEST_QUANTUMTESTS_H

#include <QObject>
#include <QTest>

/** QuantumDialog against a fake backend; QUANTUM_SCREENSHOTS=<dir> also saves screenshots */
class QuantumTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void exposedTableTest();
    void emptyAndBusyTest();
    void moveFlowTest();
    void accessibilityTest();
    void pqHiddenUntilActiveTest();
    void pqNewAddressTest();
    void pqMigrationTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_QUANTUMTESTS_H
