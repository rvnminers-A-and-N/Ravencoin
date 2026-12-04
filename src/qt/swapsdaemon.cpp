// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "swapsdaemon.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegExp>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

namespace {

const int MAX_LINES = 500;
const int MAX_LINE = 2000;
const qint64 MAX_LOG = 4 * 1024 * 1024;

const QFile::Permissions OWNER_ONLY = QFile::ReadOwner | QFile::WriteOwner;

bool isLoopback(const QUrl& url)
{
    QHostAddress address;
    return url.host().toLower() == "localhost" || (address.setAddress(url.host()) && address.isLoopback());
}

}

SwapsDaemon::SwapsDaemon(QObject* parent) : QObject(parent), killTimer(new QTimer(this))
{
    killTimer->setSingleShot(true);
    connect(killTimer, &QTimer::timeout, this, [this]() {
        if (process)
            process->kill();
    });
}

SwapsDaemon::~SwapsDaemon()
{
    // The wallet closes: nobody listens any more, the process just has to be gone
    if (process) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->terminate();
            if (!process->waitForFinished(graceTime)) {
                process->kill();
                process->waitForFinished(2000);
            }
        }
    }
}

bool SwapsDaemon::isRunning() const
{
    return process != nullptr;
}

bool SwapsDaemon::parseRelays(const QString& text, QStringList& relays, QString& error)
{
    relays.clear();
    for (const QString& part : text.split(QRegExp("[\\s,;]+"), QString::SkipEmptyParts)) {
        const QUrl url(part, QUrl::StrictMode);
        if (!url.isValid() || (url.scheme() != "ws" && url.scheme() != "wss") || url.host().isEmpty() || !url.userInfo().isEmpty()) {
            error = tr("\"%1\" is not the address of a relay: those start with wss:// or ws://").arg(part);
            return false;
        }
        if (!relays.contains(part))
            relays << part;
    }
    return true;
}

QString SwapsDaemon::defaultRelay(const QString& chain, const QString& network)
{
    if (chain == "evrmore" && (network == "mainnet" || network == "testnet"))
        return "wss://nostr4evr.evrmorecoin.org";
    return QString();
}

QByteArray SwapsDaemon::configJson(const SwapsDaemonConfig& config, QString& error)
{
    if (config.port < 1 || config.port > 65535) {
        error = tr("The port of the swap daemon is a number from 1 to 65535");
        return QByteArray();
    }
    if (config.stateDir.isEmpty() || config.chain.isEmpty() || config.network.isEmpty()) {
        error = tr("The swap daemon needs a state directory and the chain of this wallet");
        return QByteArray();
    }
    // The daemon has a relay of its own only for Evrmore mainnet and testnet; elsewhere an empty list stops it at start
    if (config.relays.isEmpty() && defaultRelay(config.chain, config.network).isEmpty()) {
        error = tr("Give at least one relay (wss://...): on %1 %2 the swap daemon has no relay of its own and would not start without one").arg(config.chain, config.network);
        return QByteArray();
    }
    const QUrl rpc(config.rpcUrl, QUrl::StrictMode);
    if (!rpc.isValid() || rpc.scheme() != "http" || !isLoopback(rpc) || !rpc.userInfo().isEmpty()) {
        error = tr("The swap daemon asks the node of this wallet, on this computer; \"%1\" is not that").arg(config.rpcUrl);
        return QByteArray();
    }
    QJsonObject chain;
    chain["chain"] = config.chain;
    chain["network"] = config.network;
    chain["rpc_url"] = config.rpcUrl;
    chain["rpc_user"] = config.rpcUser;
    chain["relays"] = QJsonArray::fromStringList(config.relays);
    QJsonObject object;
    // Always the loopback address: the daemon holds the swaps and is driven by whoever reaches it
    object["listen"] = QString("127.0.0.1:%1").arg(config.port);
    object["state_dir"] = config.stateDir;
    object["chains"] = QJsonArray() << chain;
    if (!config.lightningFile.isEmpty()) {
        QFile file(config.lightningFile);
        QJsonParseError parse;
        const QJsonDocument lightning = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.read(65536), &parse) : QJsonDocument();
        if (!lightning.isObject() || lightning.object().isEmpty()) {
            error = tr("The file with the Lightning settings, %1, can't be read as a JSON object like {\"ln_backend\": \"lnd\", ...}").arg(config.lightningFile);
            return QByteArray();
        }
        object["lightning"] = lightning.object();
    }
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

bool SwapsDaemon::start(const SwapsDaemonConfig& config, QString& error)
{
    if (process) {
        error = tr("The swap daemon runs already");
        return false;
    }
    QString program = config.nodePath.trimmed();
    if (program.isEmpty()) {
        error = tr("Give the Node program that runs the swap daemon (node, or its whole path)");
        return false;
    }
    if (program.contains('/') || program.contains('\\')) {
        if (!QFileInfo(program).isFile()) {
            error = tr("The Node program %1 does not exist").arg(program);
            return false;
        }
    } else {
        const QString found = QStandardPaths::findExecutable(program);
        if (found.isEmpty()) {
            error = tr("No program \"%1\" was found. Install Node, or give its whole path.").arg(program);
            return false;
        }
        program = found;
    }
    const QString script = config.daemonPath.trimmed();
    if (script.isEmpty() || !QFileInfo(script).isFile()) {
        error = tr("Give the swap daemon: the file buyerd/server.js of RvnLight");
        return false;
    }
    const QByteArray json = configJson(config, error);
    if (json.isEmpty())
        return false;
    if (!QDir().mkpath(config.stateDir)) {
        error = tr("The state directory %1 can't be made").arg(config.stateDir);
        return false;
    }
    stateDir = QDir(config.stateDir).absolutePath();
    port = config.port;
    // The swaps in it are worth money: for the owner only
    QFile::setPermissions(stateDir, OWNER_ONLY | QFile::ExeOwner);
    QFile file(configFile());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || !file.setPermissions(OWNER_ONLY) || file.write(json) != json.size()) {
        error = tr("The configuration %1 can't be written: %2").arg(configFile(), file.errorString());
        return false;
    }
    file.close();
    if (QFileInfo(logFile()).size() > MAX_LOG)
        QFile::remove(logFile());

    output.clear();
    partial.clear();
    fStopping = false;
    process = new QProcess(this);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // The password of the node goes the way the daemon reads it without a file
    environment.insert("RPC_PASSWORD_" + config.chain.toUpper(), config.rpcPassword);
    process->setProcessEnvironment(environment);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setStandardInputFile(QProcess::nullDevice());
    process->setWorkingDirectory(stateDir);
    connect(process, &QProcess::readyReadStandardOutput, this, &SwapsDaemon::readOutput);
    connect(process, &QProcess::started, this, &SwapsDaemon::started);
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError problem) {
        if (problem == QProcess::FailedToStart)
            ended(tr("The swap daemon could not be started: %1").arg(process->errorString()));
    });
    connect(process, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus) {
        ended(fStopping ? QString() : tr("The swap daemon ended by itself (exit code %1). What it printed is below and in %2.").arg(code).arg(logFile()));
    });
    process->start(program, QStringList() << script << configFile());
    return true;
}

void SwapsDaemon::stop()
{
    if (!process)
        return;
    fStopping = true;
    process->terminate();
    killTimer->start(graceTime);
}

void SwapsDaemon::stopAndWait()
{
    if (!process)
        return;
    fStopping = true;
    QProcess* running = process;
    running->terminate();
    if (!running->waitForFinished(graceTime)) {
        running->kill();
        running->waitForFinished(2000);
    }
    if (process == running)
        ended(QString());
}

void SwapsDaemon::ended(const QString& why)
{
    if (!process)
        return;
    readOutput();
    if (!partial.isEmpty()) {
        partial += '\n';
        readOutput();
    }
    killTimer->stop();
    process->disconnect(this);
    process->deleteLater();
    process = nullptr;
    fStopping = false;
    Q_EMIT stopped(why);
}

void SwapsDaemon::readOutput()
{
    if (!process)
        return;
    partial += process->readAll();
    QFile log(logFile());
    const bool fLog = log.open(QIODevice::WriteOnly | QIODevice::Append);
    if (fLog)
        log.setPermissions(OWNER_ONLY);
    int end;
    while ((end = partial.indexOf('\n')) >= 0) {
        QString text = QString::fromUtf8(partial.left(end)).remove('\r');
        partial.remove(0, end + 1);
        if (text.size() > MAX_LINE)
            text.truncate(MAX_LINE);
        if (fLog)
            log.write(QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8() + " " + text.toUtf8() + "\n");
        output << text;
        while (output.size() > MAX_LINES)
            output.removeFirst();
        Q_EMIT line(text);
    }
    // A line without an end can't grow for ever
    if (partial.size() > 4 * MAX_LINE)
        partial += '\n';
}
