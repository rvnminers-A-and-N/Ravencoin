// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_VOTINGTESTS_H
#define RAVEN_QT_TEST_VOTINGTESTS_H

#include <QObject>
#include <QTemporaryDir>
#include <QTest>

class VotingTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();

    void modelTest();
    void filterTest();
    void textTest();
    void documentTest();
    void pageStatesTest();
    void searchTest();
    void detailsTest();
    void gatewayTest();
    void weightsTest();
    void ballotTest();
    void approvalTest();
    void signedTest();
    void countTest();
    void liveTest();
    void reorgTest();
    void auditTest();
    void formTest();
    void createTest();
    void accessibilityTest();
    void parseBallotsTest();
    void coreBackendTest();
    void walletGoneTest();
    void screenshots();
    void tokenFormTest();
    void tokenPanelTest();
    void tokenResultTest();
    void tokenScreenshots();

private:
    QTemporaryDir settingsDir;
};

#endif // RAVEN_QT_TEST_VOTINGTESTS_H
