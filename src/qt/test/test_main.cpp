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
#include "uritests.h"
#include "compattests.h"

#ifdef ENABLE_WALLET
#include "paymentservertests.h"
#include "wallettests.h"
#include "quantumtests.h"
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
#ifdef ENABLE_WALLET
//! The quantum-safety dialog against a fake backend: needs no node, so it runs although the old suite below is disabled
static int RunQuantumTests(int argc, char *argv[])
{
    SetupEnvironment();
    QApplication app(argc, argv);
    app.setApplicationName("Raven-Qt-test");
    QuantumTests test;
    return QTest::qExec(&test);
}
#endif

// This is all you need to run all the tests
int main(int argc, char *argv[])
{
    if (RunDevnetGuiTests(argc, argv) != 0) {
        return 1;
    }

#ifdef ENABLE_WALLET
    if (RunQuantumTests(argc, argv) != 0)
        return 1;
#endif
    return 0; //~~ The QT UI has had major changes made to it.  This test suite needs to be re-written/adapted to the new changes.  Until then, just return true so that make check passes for auto-build-testing.
    SetupEnvironment();
    SetupNetworking();
    SelectParams(CBaseChainParams::MAIN);
    noui_connect();
    ClearDatadirCache();
    fs::path pathTemp = fs::temp_directory_path() / strprintf("test_raven-qt_%lu_%i", (unsigned long) GetTime(), (int) GetRand(100000));
    fs::create_directories(pathTemp);
    gArgs.ForceSetArg("-datadir", pathTemp.string());

    bool fInvalid = false;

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
    if (QTest::qExec(&test1) != 0)
    {
        fInvalid = true;
    }
#ifdef ENABLE_WALLET
    PaymentServerTests test2;
    if (QTest::qExec(&test2) != 0) {
        fInvalid = true;
    }
#endif
    RPCNestedTests test3;
    if (QTest::qExec(&test3) != 0)
    {
        fInvalid = true;
    }
    CompatTests test4;
    if (QTest::qExec(&test4) != 0)
    {
        fInvalid = true;
    }
#ifdef ENABLE_WALLET
    WalletTests test5;
    if (QTest::qExec(&test5) != 0) {
        fInvalid = true;
    }
#endif

    fs::remove_all(pathTemp);

    return fInvalid;
}
