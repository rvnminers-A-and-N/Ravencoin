// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_SWAPSDAEMON_H
#define RAVEN_QT_SWAPSDAEMON_H

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

QT_BEGIN_NAMESPACE
class QProcess;
class QTimer;
QT_END_NAMESPACE

/** What the swap daemon is started with */
struct SwapsDaemonConfig
{
    QString nodePath;       //!< the Node program: a path, or a name that is looked for in PATH
    QString daemonPath;     //!< buyerd/server.js of RvnLight
    QString stateDir;       //!< where the daemon keeps its swaps, its token (.cookie) and, written here, buyerd.json and buyerd.log
    int port = 0;           //!< the daemon listens on 127.0.0.1:<port>, never anywhere else
    QString chain;          //!< ravencoin or evrmore
    QString network;        //!< mainnet, testnet, regtest or devnet
    QStringList relays;     //!< ws:// or wss:// addresses of the relays the offers come from; empty only where defaultRelay() has one
    QString rpcUrl;         //!< the node of this wallet
    QString rpcUser;
    QString rpcPassword;    //!< given to the daemon in its environment, never written to a file
    QString lightningFile;  //!< optional: a JSON file with the "lightning" settings of the daemon, for pay=node
};

/**
 * The swap daemon rvnlight-buyerd as a process of the wallet: `node buyerd/server.js buyerd.json`, with a configuration that
 * this class writes. It is started only when asked, listens on the loopback address only, and is stopped with the wallet.
 * What it prints is given line by line and kept in buyerd.log in its state directory.
 */
class SwapsDaemon : public QObject
{
    Q_OBJECT

public:
    explicit SwapsDaemon(QObject* parent = nullptr);
    ~SwapsDaemon();

    /** Write the configuration and start the process; false and why when that can't be done. started() or stopped() follows. */
    bool start(const SwapsDaemonConfig& config, QString& error);
    /** Ask the process to end; it is ended by force when it has not gone after the grace time. stopped() follows. */
    void stop();
    /** The same, and wait until it has gone (when the wallet closes) */
    void stopAndWait();
    bool isRunning() const;
    /** Milliseconds a process that was asked to end gets before it is ended by force */
    void setGraceTime(int ms) { graceTime = ms; }

    QString cookieFile() const { return stateDir.isEmpty() ? QString() : stateDir + "/.cookie"; }
    QString configFile() const { return stateDir.isEmpty() ? QString() : stateDir + "/buyerd.json"; }
    QString logFile() const { return stateDir.isEmpty() ? QString() : stateDir + "/buyerd.log"; }
    QString url() const { return port > 0 ? QString("http://127.0.0.1:%1").arg(port) : QString(); }
    /** The last lines the daemon printed */
    const QStringList& lines() const { return output; }

    /** The relays of a line of text, separated by spaces or commas; none is fine. False and why if one is not ws:// or wss://. */
    static bool parseRelays(const QString& text, QStringList& relays, QString& error);
    /** The relay that the daemon uses when it is given none (Evrmore mainnet and testnet); empty where it has none and refuses to start */
    static QString defaultRelay(const QString& chain, const QString& network);
    /** buyerd.json for a configuration; empty and why if it can't be made. The password is not in it. */
    static QByteArray configJson(const SwapsDaemonConfig& config, QString& error);

Q_SIGNALS:
    void started();
    /** The process has gone, or never started; why is empty when it was stopped as asked */
    void stopped(const QString& why);
    void line(const QString& text);

private Q_SLOTS:
    void readOutput();

private:
    void ended(const QString& why);

    QProcess* process = nullptr;
    QTimer* killTimer;
    QString stateDir;
    int port = 0;
    int graceTime = 5000;
    bool fStopping = false;
    QByteArray partial;
    QStringList output;
};

#endif // RAVEN_QT_SWAPSDAEMON_H
