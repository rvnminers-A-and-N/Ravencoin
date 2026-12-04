// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_NAMESTESTS_H
#define RAVEN_QT_TEST_NAMESTESTS_H

#include <QObject>
#include <QTest>

class NamesTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void listTest();
    void recordFormTest();
    void transferTest();
    void registerTest();
    void lookupTest();
    void payToFieldTest();
    void confirmationTest();
    void paymentRequestTest();
    void rowLayoutTest();
    void accessibilityTest();
    void contrastTest();
    void coreTest();
    void screenshots();
};

#endif // RAVEN_QT_TEST_NAMESTESTS_H
