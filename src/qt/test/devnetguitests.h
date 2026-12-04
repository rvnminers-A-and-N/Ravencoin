// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_DEVNETGUITESTS_H
#define RAVEN_QT_TEST_DEVNETGUITESTS_H

#include "config/raven-config.h"

#include <QObject>
#include <QTest>

/** What the GUI does differently on devnet. Needs a QApplication. */
class DevnetGuiTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void styleTest();
    void settingsTest();
    void autostartTest();
    void uriTest();
    void uriSelectsNetworkTest();
    void uriOpenTest();
};

#ifdef ENABLE_WALLET
#include "walletmodel.h"

/** Catches what the payment server makes of an URI. */
class DevnetUriCatcher : public QObject
{
    Q_OBJECT

public Q_SLOTS:
    void received(const SendCoinsRecipient &r) { recipients.append(r); }
    void message(const QString &, const QString &, unsigned int) { messages++; }

public:
    QList<SendCoinsRecipient> recipients;
    int messages = 0;
};
#endif

#endif // RAVEN_QT_TEST_DEVNETGUITESTS_H
