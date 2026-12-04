// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_SWAPSTESTS_H
#define RAVEN_QT_TEST_SWAPSTESTS_H

#include <QObject>
#include <QTest>

/**
 * The Lightning swaps page: the page with a fake backend, and the HTTP backend against a small server in the test that replays
 * the recorded answers of rvnlight-buyerd (data/buyerd, API v1). Where the wallet starts the daemon, a shell script stands in for
 * Node: no real daemon, relay or network.
 */
class SwapsTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // Parts
    void endpointTest();
    void amountTest();
    void stateTextTest();
    void coreWalletTest();
    // The page with a fake backend
    void pageConnectTest();
    void pageFlowTest();
    void pageStatesTest();
    void pageAssetTest();
    void pageInputTest();
    void pageErrorTest();
    void pageUnreachableTest();
    void pageIndexNoticeTest();
    void pageHistoryTest();
    void pageLooksTest();
    void pageEventsTest();
    void pagePayNodeTest();
    void pageQrTest();
    // The daemon as a process of the wallet, with a script in the place of Node
    void daemonConfigTest();
    void daemonProcessTest();
    void pageDaemonTest();
    // The HTTP backend with the recorded answers
    void httpFixturesTest();
    void httpErrorsTest();
    void httpTokenTest();
    void httpSequenceTest();
    void httpNowhereElseTest();
    void httpUnreachableTest();
    void httpEventsTest();
    // Both together
    void pageHttpTest();
    void pageHttpEventsTest();
    void pageTollTest();
    void pageReceiveTest();
    void pageDevnetTest();
    void httpTollFixturesTest();
    void httpCoinActiveFixturesTest();
    void pageHttpTollTest();
};

#endif // RAVEN_QT_TEST_SWAPSTESTS_H
