// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "devnetguitests.h"

#include "base58.h"
#include "chainparams.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "networkstyle.h"
#include "util.h"
#ifdef ENABLE_WALLET
#include "optionsmodel.h"
#include "paymentserver.h"
#include "walletmodel.h"
#endif

#include <QDir>
#include <QFile>
#include <QFileOpenEvent>
#include <QScopedPointer>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>

#include <memory>
#include <vector>

namespace
{

/** A key address of the network */
QString Address(const std::string &chain)
{
    const std::string selected = GetParams().NetworkIDString();
    SelectParams(chain);
    const QString address = QString::fromStdString(EncodeDestination(CKeyID(uint160(std::vector<unsigned char>(20, 7)))));
    SelectParams(selected);
    return address;
}

void SetNetworkArgs(const std::string &chain)
{
    gArgs.ForceSetArg("-testnet", chain == CBaseChainParams::TESTNET ? "1" : "0");
    gArgs.ForceSetArg("-regtest", chain == CBaseChainParams::REGTEST ? "1" : "0");
    gArgs.ForceSetArg("-devnet", chain == CBaseChainParams::DEVNET ? "1" : "0");
}

} // namespace

void DevnetGuiTests::cleanup()
{
    SetNetworkArgs(CBaseChainParams::MAIN);
    SelectParams(CBaseChainParams::MAIN);
}

void DevnetGuiTests::styleTest()
{
    QScopedPointer<const NetworkStyle> style(NetworkStyle::instantiate("devnet"));
    QVERIFY(!style.isNull());
    QCOMPARE(style->getAppName(), QString(QAPP_APP_NAME_DEVNET));
    QCOMPARE(style->getTitleAddText(), QString("[devnet]"));

    // The icon has a colour of its own
    const QImage icon = style->getAppIcon().pixmap(QSize(64, 64)).toImage();
    QVERIFY(!icon.isNull());
    for (const char *network : {"main", "test", "regtest"}) {
        QScopedPointer<const NetworkStyle> other(NetworkStyle::instantiate(network));
        QVERIFY(other->getAppName() != style->getAppName());
        QVERIFY(other->getTitleAddText() != style->getTitleAddText());
        QVERIFY(other->getAppIcon().pixmap(QSize(64, 64)).toImage() != icon);
    }
}

void DevnetGuiTests::settingsTest()
{
    QTemporaryDir dir;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    const QString before = QApplication::applicationName();
    QApplication::setOrganizationName(QAPP_ORG_NAME);

    // As the GUI does at the start: the application name is that of the network
    const auto settings = [](const char *network) {
        QScopedPointer<const NetworkStyle> style(NetworkStyle::instantiate(network));
        QApplication::setApplicationName(style->getAppName());
        return std::unique_ptr<QSettings>(new QSettings());
    };
    settings("devnet")->setValue("devnetTest", 5);
    QCOMPARE(settings("devnet")->value("devnetTest").toInt(), 5);
    for (const char *network : {"main", "test", "regtest"}) {
        QVERIFY(!settings(network)->contains("devnetTest"));
    }
    settings("main")->setValue("devnetTest", 6);
    settings("test")->setValue("devnetTest", 7);
    QCOMPARE(settings("devnet")->value("devnetTest").toInt(), 5);

    for (const char *network : {"devnet", "main", "test"}) {
        settings(network)->remove("devnetTest");
    }
    QApplication::setApplicationName(before);
}

void DevnetGuiTests::autostartTest()
{
#if defined(WIN32) || defined(MAC_OSX)
    QSKIP("The entry is a file only on Linux and BSD", SkipAll);
#else
    QTemporaryDir dir;
    const QByteArray before = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", dir.path().toLocal8Bit());

    QSet<QString> names;
    for (const std::string &chain : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST, CBaseChainParams::DEVNET}) {
        SetNetworkArgs(chain);
        QVERIFY(!GUIUtil::GetStartOnSystemStartup());
        QVERIFY(GUIUtil::SetStartOnSystemStartup(true));
        QVERIFY(GUIUtil::GetStartOnSystemStartup());

        // One more file; its command starts this network and no other
        QDir autostart(dir.path() + "/autostart");
        const QSet<QString> now = autostart.entryList(QDir::Files).toSet();
        QCOMPARE((now - names).size(), 1);
        const QString name = *(now - names).begin();
        names = now;
        QFile file(autostart.filePath(name));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString content = file.readAll();
        QVERIFY(content.contains(chain == CBaseChainParams::TESTNET ? "-testnet=1" : "-testnet=0"));
        QVERIFY(content.contains(chain == CBaseChainParams::REGTEST ? "-regtest=1" : "-regtest=0"));
        QVERIFY(content.contains(chain == CBaseChainParams::DEVNET ? "-devnet=1" : "-devnet=0"));
        if (chain == CBaseChainParams::DEVNET) {
            QVERIFY(name.contains("devnet"));
            QVERIFY(content.contains("Name=Raven (devnet)\n"));
        }
    }

    // Switching it off on devnet leaves the others on
    SetNetworkArgs(CBaseChainParams::DEVNET);
    QVERIFY(GUIUtil::SetStartOnSystemStartup(false));
    QVERIFY(!GUIUtil::GetStartOnSystemStartup());
    SetNetworkArgs(CBaseChainParams::MAIN);
    QVERIFY(GUIUtil::GetStartOnSystemStartup());

    if (before.isNull())
        qunsetenv("XDG_CONFIG_HOME");
    else
        qputenv("XDG_CONFIG_HOME", before);
#endif
}

void DevnetGuiTests::uriTest()
{
#ifdef ENABLE_WALLET
    SelectParams(CBaseChainParams::DEVNET);
    SendCoinsRecipient recipient;
    recipient.address = Address(CBaseChainParams::DEVNET);
    recipient.amount = 12 * COIN;
    recipient.label = "devnet label";
    const QString uri = GUIUtil::formatRavenURI(recipient);
    QVERIFY(uri.startsWith("raven:d"));
    SendCoinsRecipient parsed;
    QVERIFY(GUIUtil::parseRavenURI(uri, &parsed));
    QCOMPARE(parsed.address, recipient.address);
    QCOMPARE(parsed.amount, recipient.amount);
    QCOMPARE(parsed.label, recipient.label);
#endif
}

void DevnetGuiTests::uriSelectsNetworkTest()
{
#ifdef ENABLE_WALLET
    // An URI on the command line selects the network of its address
    for (const std::string &chain : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::DEVNET}) {
        SelectParams(CBaseChainParams::MAIN);
        std::string program = "raven-qt", uri = "raven:" + Address(chain).toStdString() + "?amount=1";
        char *argv[] = {&program[0], &uri[0]};
        PaymentServer::ipcParseCommandLine(2, argv);
        QCOMPARE(GetParams().NetworkIDString(), chain);
        // with its proof of work
        QVERIFY(GetParams().GenesisBlock().GetHash() == GetParams().GetConsensus().hashGenesisBlock);
    }
    SelectParams(CBaseChainParams::DEVNET);
    std::string program = "raven-qt", uri = "raven:nothing?amount=1";
    char *argv[] = {&program[0], &uri[0]};
    PaymentServer::ipcParseCommandLine(2, argv);
    QCOMPARE(GetParams().NetworkIDString(), CBaseChainParams::DEVNET);
    QVERIFY(GetParams().GenesisBlock().GetHash() == GetParams().GetConsensus().hashGenesisBlock);
#endif
}

void DevnetGuiTests::uriOpenTest()
{
#ifdef ENABLE_WALLET
    // An URI opened in a running GUI: accepted only with an address of its network
    SelectParams(CBaseChainParams::DEVNET);
    OptionsModel optionsModel;
    PaymentServer server(nullptr, false);
    server.setOptionsModel(&optionsModel);
    server.uiReady();
    DevnetUriCatcher catcher;
    QVERIFY(connect(&server, SIGNAL(receivedPaymentRequest(SendCoinsRecipient)), &catcher, SLOT(received(SendCoinsRecipient))));
    QVERIFY(connect(&server, SIGNAL(message(QString, QString, unsigned int)), &catcher, SLOT(message(QString, QString, unsigned int))));

    const auto open = [&server](const std::string &chain) {
        QObject object;
        object.installEventFilter(&server);
        QFileOpenEvent event(QUrl("raven:" + Address(chain) + "?amount=3"));
        QCoreApplication::sendEvent(&object, &event);
    };
    open(CBaseChainParams::DEVNET);
    QCOMPARE(catcher.recipients.size(), 1);
    QCOMPARE(catcher.messages, 0);
    QCOMPARE(catcher.recipients[0].address, Address(CBaseChainParams::DEVNET));
    QCOMPARE(catcher.recipients[0].amount, 3 * COIN);
    open(CBaseChainParams::MAIN);
    open(CBaseChainParams::TESTNET);
    QCOMPARE(catcher.recipients.size(), 1);
    QCOMPARE(catcher.messages, 2);

    SelectParams(CBaseChainParams::MAIN);
    open(CBaseChainParams::DEVNET);
    QCOMPARE(catcher.recipients.size(), 1);
    QCOMPARE(catcher.messages, 3);
#endif
}
