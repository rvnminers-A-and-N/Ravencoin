// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_GUITESTS_H
#define RAVEN_QT_TEST_GUITESTS_H

#include <QObject>
#include <QTemporaryDir>
#include <QTest>

/** The colours, the settings, and records and lists of the older pages */
class GuiTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void contrastTest();
    void webSitesTest();
    void priceSourceTest();
    void priceFeedTest();
    void priceKeyTest();
    void priceStatusTest();
    void priceOptionsTest();
    void selectionTest();
    void receivedTest();
    void reissueTest();
    void restrictedPageTest();
    void confirmationsTest();
    void assetFeeTest();
    void sourceAddressTest();
    void assetFilterTest();

private:
    QTemporaryDir settingsDir;
};

/** Several wallets in one window. It activates assets on its chain, which stays known to the
 *  whole process, so it runs after the other tests. */
class WalletsTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void walletsTest();

private:
    QTemporaryDir settingsDir;
};

#endif // RAVEN_QT_TEST_GUITESTS_H
