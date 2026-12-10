// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_GOVERNANCETESTS_H
#define RAVEN_QT_TEST_GOVERNANCETESTS_H

#include <QObject>
#include <QTest>

class GovernanceTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void statesTest();
    void proposalsTest();
    void voteTest();
    void executeTest();
    void proposeTest();
    void donateTest();
    void vetoTest();
    void splitTest();
    void accessibilityTest();
    void contrastTest();
    void coreTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_GOVERNANCETESTS_H
