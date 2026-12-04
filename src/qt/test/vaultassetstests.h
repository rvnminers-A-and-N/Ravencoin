// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_VAULTASSETSTESTS_H
#define RAVEN_QT_TEST_VAULTASSETSTESTS_H

#include <QObject>
#include <QTest>

/** Manage Assets > Vault assets (vault_assets), with a fake backend; the RPC calls the page makes */
class VaultAssetsTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void statesTest();
    void detailsTest();
    void actionsTest();
    void issueTest();
    void decisionsTest();
    void votesTest();
    void fromAddressTest();
    void coreCallsTest();
    void accessibilityTest();
    void contrastTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_VAULTASSETSTESTS_H
