// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_VAULTSTESTS_H
#define RAVEN_QT_TEST_VAULTSTESTS_H

#include <QObject>
#include <QTest>

class VaultsTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void statesTest();
    void listTest();
    void backupTest();
    void createTest();
    void treasurerTest();
    void unissuedTest();
    void depositTest();
    void selfLockTest();
    void spendTest();
    void preparedTest();
    void proposalTest();
    void cosignTest();
    void unknownInputTest();
    void combineTest();
    void psbtTest();
    void rescanTest();
    void accessibilityTest();
    void contrastTest();
    void walletBalanceTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_VAULTSTESTS_H
