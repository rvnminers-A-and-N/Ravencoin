// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ECIESDIALOG_H
#define RAVEN_QT_ECIESDIALOG_H

#include <QDialog>
#include <QString>

#include <string>

class CKey;
class CPubKey;
class PlatformStyle;
class WalletModel;

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
QT_END_NAMESPACE

/**
 * Messages encrypted to a public key as Electrum does it (ECIES, "BIE1"): an ephemeral key, ECDH, SHA-512 of the shared point for
 * the IV, an AES-128-CBC key and an HMAC-SHA256 key; base64 of magic, ephemeral public key, ciphertext and MAC. Electrum and this
 * wallet read each other's messages.
 */
namespace Ecies {
/** The ephemeral key is random unless one is given (for tests) */
bool encrypt(const CPubKey& pubkey, const std::string& message, std::string& base64, const CKey* ephemeral = nullptr);
bool decrypt(const CKey& key, const std::string& base64, std::string& message, QString& error);
}

class EciesBackend
{
public:
    virtual ~EciesBackend() {}
    /** The public key of an address of this wallet, or a public key in hex as it is */
    virtual bool publicKey(const QString& addressOrKey, QString& pubkey, QString& error) = 0;
    virtual bool encrypt(const QString& pubkey, const QString& message, QString& encrypted, QString& error) = 0;
    /** With the key of an address of this wallet */
    virtual bool decrypt(const QString& address, const QString& encrypted, QString& message, QString& error) = 0;
};

class CoreEciesBackend : public EciesBackend
{
public:
    explicit CoreEciesBackend(WalletModel* model);
    bool publicKey(const QString& addressOrKey, QString& pubkey, QString& error) override;
    bool encrypt(const QString& pubkey, const QString& message, QString& encrypted, QString& error) override;
    bool decrypt(const QString& address, const QString& encrypted, QString& message, QString& error) override;

private:
    WalletModel* model;
};

/** Encrypt a message to a public key, or decrypt one with a key of this wallet (Electrum compatible) */
class EciesDialog : public QDialog
{
    Q_OBJECT

public:
    EciesDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(EciesBackend* backend);
    QTabWidget* tabs() const { return tabWidget; }

public Q_SLOTS:
    void encryptClicked();
    void decryptClicked();
    void showKeyClicked();
    void inputChanged();

private:
    void showResult(QLabel* label, const QString& text, bool fError);

    EciesBackend* backend = nullptr;
    QTabWidget* tabWidget;
    QLineEdit* encryptTo;
    QPlainTextEdit* plainIn;
    QPlainTextEdit* encryptedOut;
    QLabel* encryptResult;
    QLineEdit* decryptWith;
    QPlainTextEdit* encryptedIn;
    QPlainTextEdit* plainOut;
    QLabel* decryptResult;
    QPushButton* buttonEncrypt;
    QPushButton* buttonDecrypt;
    QPushButton* buttonShowKey;
};

#endif // RAVEN_QT_ECIESDIALOG_H
