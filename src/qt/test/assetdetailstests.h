// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_ASSETDETAILSTESTS_H
#define RAVEN_QT_TEST_ASSETDETAILSTESTS_H

#include <QObject>
#include <QTest>

class AssetDetailsTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void amountTest();
    void detailsTest();
    void restrictedTest();
    void gatewayTest();
    void holdersTest();
    void historyTest();
    void coinsTest();
    void statesTest();
    void accessibilityTest();
    void coreBackendTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_ASSETDETAILSTESTS_H
