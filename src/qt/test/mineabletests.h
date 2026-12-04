// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_MINEABLETESTS_H
#define RAVEN_QT_TEST_MINEABLETESTS_H

#include <QObject>
#include <QTest>

class MineableTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void statesTest();
    void schedulesTest();
    void testRunTest();
    void registerTest();
    void claimsTest();
    void accessibilityTest();
    void contrastTest();
    void coreTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_MINEABLETESTS_H
