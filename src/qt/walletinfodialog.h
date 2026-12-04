// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_WALLETINFODIALOG_H
#define RAVEN_QT_WALLETINFODIALOG_H

#include <QDialog>
#include <QMap>

class PlatformStyle;

QT_BEGIN_NAMESPACE
class QFormLayout;
class QLabel;
QT_END_NAMESPACE

/** What is known about a wallet, as getwalletinfo and the wallet file say. */
struct WalletInfoData
{
    enum Kind {
        NotHD,      //!< keys made one by one: every new key needs a new backup
        HD,         //!< keys from a seed, paths m/0'/0'/n'
        HD44        //!< keys from the 12 words, paths m/44'/coin'/0'/0/n
    };

    QString name;
    QString file;
    int version = 0;
    Kind kind = NotHD;
    QString seedId;
    int coinType = 0;
    int keypool = 0;
    int keypoolInternal = -1;   //!< -1: change keys come from the same pool
    qint64 keypoolOldest = 0;   //!< seconds since 1970
    bool fEncrypted = false;
    qint64 unlockedUntil = 0;   //!< 0: locked (if encrypted)
    int transactions = 0;
    bool fWatchOnly = false;    //!< has addresses it watches without keys

    /** The paths of receiving and change keys */
    QString receivingPath() const;
    QString changePath() const;
};

class WalletInfoBackend
{
public:
    virtual ~WalletInfoBackend() {}
    virtual bool info(WalletInfoData& data, QString& error) = 0;
};

/** Electrum's "Wallet information": name, type, seed id, derivation, key pool, encryption, file. */
class WalletInfoDialog : public QDialog
{
    Q_OBJECT

public:
    WalletInfoDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    /** The backend stays with the caller */
    void setBackend(WalletInfoBackend* backend);
    /** The text of a row, by its object name */
    QString value(const QString& name) const;

public Q_SLOTS:
    void refresh();

private:
    void addRow(const QString& name, const QString& label, bool fCopy = false);

    WalletInfoBackend* backend = nullptr;
    QFormLayout* form;
    QMap<QString, QLabel*> values;
    QLabel* error;
};

#endif // RAVEN_QT_WALLETINFODIALOG_H
