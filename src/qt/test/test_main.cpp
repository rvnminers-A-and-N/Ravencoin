// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include "config/raven-config.h"
#endif

#include "chainparams.h"
#include "devnetguitests.h"
#include "rpcnestedtests.h"
#include "util.h"
#include "unitstests.h"
#include "uritests.h"
#include "compattests.h"

#ifdef ENABLE_WALLET
#include "assetdetailstests.h"
#include "assetupdatetests.h"
#include "guitests.h"
#include "messagingtests.h"
#include "mineabletests.h"
#include "rewardstests.h"
#include "vaultstests.h"
#include "paymentservertests.h"
#include "votingtests.h"
#include "wallettests.h"
#include "walletplustests.h"
#include "swapstests.h"
#endif

#include <QApplication>
#include <QObject>
#include <QTest>

#include <openssl/ssl.h>

#if defined(QT_STATICPLUGIN)
#include <QtPlugin>
#if QT_VERSION < 0x050000
Q_IMPORT_PLUGIN(qcncodecs)
Q_IMPORT_PLUGIN(qjpcodecs)
Q_IMPORT_PLUGIN(qtwcodecs)
Q_IMPORT_PLUGIN(qkrcodecs)
#else
#if defined(QT_QPA_PLATFORM_MINIMAL)
Q_IMPORT_PLUGIN(QMinimalIntegrationPlugin);
#endif
#if defined(QT_QPA_PLATFORM_XCB)
Q_IMPORT_PLUGIN(QXcbIntegrationPlugin);
#elif defined(QT_QPA_PLATFORM_WINDOWS)
Q_IMPORT_PLUGIN(QWindowsIntegrationPlugin);
#elif defined(QT_QPA_PLATFORM_COCOA)
Q_IMPORT_PLUGIN(QCocoaIntegrationPlugin);
#endif
#endif
#endif

extern void noui_connect();

static int RunDevnetGuiTests(int argc, char *argv[])
{
    SetupEnvironment();
    SetupNetworking();
    SelectParams(CBaseChainParams::MAIN);
    ClearDatadirCache();
    const fs::path pathTemp = fs::temp_directory_path() / strprintf("test_raven-qt_devnet_%lu_%i", (unsigned long) GetTime(), (int) GetRand(100000));
    fs::create_directories(pathTemp);
    gArgs.ForceSetArg("-datadir", pathTemp.string());
#if defined(WIN32)
    _putenv_s("QT_QPA_PLATFORM", "minimal");
#else
    setenv("QT_QPA_PLATFORM", "minimal", 0);
#endif
    int result;
    {
        QApplication app(argc, argv);
        app.setApplicationName("Raven-Qt-test");
        Q_INIT_RESOURCE(raven);
        DevnetGuiTests devnetGuiTests;
        result = QTest::qExec(&devnetGuiTests);
    }
    fs::remove_all(pathTemp);
    return result;
}

// This is all you need to run all the tests
int main(int argc, char *argv[])
{
    UnitsTests unitsTests;
    if (QTest::qExec(&unitsTests) != 0) {
        return 1;
    }

    if (RunDevnetGuiTests(argc, argv) != 0) {
        return 1;
    }

    SetupEnvironment();
    SetupNetworking();
    SelectParams(CBaseChainParams::MAIN);
    noui_connect();
    ClearDatadirCache();
    fs::path pathTemp = fs::temp_directory_path() / strprintf("test_raven-qt_%lu_%i", (unsigned long) GetTime(), (int) GetRand(100000));
    fs::create_directories(pathTemp);
    gArgs.ForceSetArg("-datadir", pathTemp.string());

    bool fInvalid = false;

    // These tests still expect what Bitcoin has (addresses, the genesis block, RPCs, the pages of the wallet). Switch them on
    // when they have been adapted.
    const bool fOldTests = false;

    // Prefer the "minimal" platform for the test instead of the normal default
    // platform ("xcb", "windows", or "cocoa") so tests can't unintentionally
    // interfere with any background GUIs and don't require extra resources.
#if defined(WIN32)
    _putenv_s("QT_QPA_PLATFORM", "minimal");
#else
    setenv("QT_QPA_PLATFORM", "minimal", 0);
#endif

    // Don't remove this, it's needed to access
    // QApplication:: and QCoreApplication:: in the tests
    static int qt_argc = 1;
    static const char* qt_argv = "Raven-Qt-test";

    QApplication app(qt_argc, const_cast<char **>(&qt_argv));
    app.setApplicationName("Raven-Qt-test");

    SSL_library_init();

    URITests test1;
    if (fOldTests && QTest::qExec(&test1) != 0)
    {
        fInvalid = true;
    }
#ifdef ENABLE_WALLET
    PaymentServerTests test2;
    if (fOldTests && QTest::qExec(&test2) != 0) {
        fInvalid = true;
    }
#endif
    RPCNestedTests test3;
    if (fOldTests && QTest::qExec(&test3) != 0)
    {
        fInvalid = true;
    }
    CompatTests test4;
    if (QTest::qExec(&test4) != 0)
    {
        fInvalid = true;
    }
#ifdef ENABLE_WALLET
    GuiTests test9;
    if (QTest::qExec(&test9) != 0) {
        fInvalid = true;
    }
    RewardsTests test7;
    if (QTest::qExec(&test7) != 0) {
        fInvalid = true;
    }
    AssetDetailsTests test8;
    if (QTest::qExec(&test8) != 0) {
        fInvalid = true;
    }
    VaultsTests vaultsTests;
    if (QTest::qExec(&vaultsTests) != 0) {
        fInvalid = true;
    }
    MineableTests mineableTests;
    if (QTest::qExec(&mineableTests) != 0) {
        fInvalid = true;
    }
    AssetUpdateTests assetUpdateTests;
    if (QTest::qExec(&assetUpdateTests) != 0) {
        fInvalid = true;
    }
    MessagingTests test6;
    if (QTest::qExec(&test6) != 0) {
        fInvalid = true;
    }
    VotingTests votingTests;
    if (QTest::qExec(&votingTests) != 0) {
        fInvalid = true;
    }
    WalletPlusTests walletPlusTests;
    if (QTest::qExec(&walletPlusTests) != 0) {
        fInvalid = true;
    }
    SwapsTests swapsTests;
    if (QTest::qExec(&swapsTests) != 0) {
        fInvalid = true;
    }
    WalletTests test5;
    if (fOldTests && QTest::qExec(&test5) != 0) {
        fInvalid = true;
    }
    WalletsTests test10; // last: it activates assets for the whole process
    if (QTest::qExec(&test10) != 0) {
        fInvalid = true;
    }
#endif

    fs::remove_all(pathTemp);

    return fInvalid;
}
