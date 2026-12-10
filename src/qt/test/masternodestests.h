// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_MASTERNODESTESTS_H
#define RAVEN_QT_TEST_MASTERNODESTESTS_H

#include <QObject>
#include <QTest>

class MasternodesTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void statusStatesTest();
    void chainLockTest();
    void listTest();
    void registerTest();
    void registerValidationTest();
    void generateKeyTest();
    void updateServiceTest();
    void revokeTest();
    void errorTest();
    void helpTextTest();
    void lockMarkerTest();
    void historyRowTest();
};

#endif // RAVEN_QT_TEST_MASTERNODESTESTS_H
