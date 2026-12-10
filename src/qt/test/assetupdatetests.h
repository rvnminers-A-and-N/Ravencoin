// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_ASSETUPDATETESTS_H
#define RAVEN_QT_TEST_ASSETUPDATETESTS_H

#include <QObject>
#include <QTest>

class AssetUpdateTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void statesTest();
    void metadataTest();
    void oldFixedTest();
    void ownerTest();
    void burnTest();
    void remintTest();
    void rightsFieldsTest();
    void tollTest();
    void tollFieldsTest();
    void tollChangeFieldsTest();
    void consumeTest();
    void locksHistoryTest();
    void renewTest();
    void percentageTollTest();
    void coreV3Test();
    void upgradeTest();
    void warningsTest();
    void managePageTest();
    void accessibilityTest();
    void contrastTest();
    void coreTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_ASSETUPDATETESTS_H
