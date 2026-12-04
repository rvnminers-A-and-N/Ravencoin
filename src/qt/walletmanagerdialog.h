// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_WALLETMANAGERDIALOG_H
#define RAVEN_QT_WALLETMANAGERDIALOG_H

#include <QDialog>
#include <QString>
#include <QStringList>

#include <functional>

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
QT_END_NAMESPACE

/**
 * Which wallets the program opens. This core opens wallets only when it starts (no loadwallet or unloadwallet), so creating,
 * opening and closing take effect at the next start: the wallets to open are kept in the settings and given as -wallet.
 */
class WalletManagerBackend
{
public:
    virtual ~WalletManagerBackend() {}
    /** Wallet files in the data directory */
    virtual QStringList walletFiles() = 0;
    /** The wallets open now */
    virtual QStringList openWallets() = 0;
    /** The wallets to open at the next start; empty: as the configuration says */
    virtual QStringList startupWallets() = 0;
    virtual void setStartupWallets(const QStringList& wallets) = 0;
    /** -wallet came from the configuration file, which the settings can't change */
    virtual bool walletsFromConfig() = 0;
    virtual void restart() = 0;
};

class CoreWalletManagerBackend : public WalletManagerBackend
{
public:
    explicit CoreWalletManagerBackend(const std::function<void()>& restarter);
    QStringList walletFiles() override;
    QStringList openWallets() override;
    QStringList startupWallets() override;
    void setStartupWallets(const QStringList& wallets) override;
    bool walletsFromConfig() override;
    void restart() override;

    /** Before the wallets load: the wallets of the settings, unless -wallet is given. Called once at start. */
    static void applyStartupWallets();
    /** A Berkeley DB file, as wallets are */
    static bool isWalletFile(const QString& path);
    /** The command line for the restart: without -wallet, so the settings decide */
    static QStringList restartArguments(const QStringList& arguments);

private:
    std::function<void()> restarter;
};

/** Create, open and close wallets: which of them open at start, and a restart to apply it */
class WalletManagerDialog : public QDialog
{
    Q_OBJECT

public:
    enum Focus { FocusList, FocusCreate, FocusClose };
    explicit WalletManagerDialog(WalletManagerBackend* backend, const QString& currentWallet, QWidget* parent = nullptr);
    void setFocusOn(Focus focus);
    /** What the list says: the wallets to open at the next start */
    QStringList chosenWallets() const;
    /** Empty or a reason the name can't be a wallet */
    static QString checkName(const QString& name, const QStringList& existing);

private Q_SLOTS:
    void createClicked();
    void applyClicked();
    void changed();

private:
    void load();

    WalletManagerBackend* backend;
    QString current;
    QStringList created;
    QListWidget* list;
    QLineEdit* name;
    QPushButton* buttonCreate;
    QPushButton* buttonApply;
    QLabel* status;
};

#endif // RAVEN_QT_WALLETMANAGERDIALOG_H
