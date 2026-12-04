// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_SEEDCHECKDIALOG_H
#define RAVEN_QT_SEEDCHECKDIALOG_H

#include <QDialog>
#include <QString>

#include <memory>

class PlatformStyle;
class WalletModel;

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
QT_END_NAMESPACE

struct SeedCheck
{
    enum Result { Match, WrongWords, WrongPassphrase, NoWords, Locked };
    Result result = NoWords;
    int wordCount = 0;      //!< words typed
    int firstWrong = -1;    //!< 1-based position of the first word that differs, -1 if not known
};

class SeedBackend
{
public:
    virtual ~SeedBackend() {}
    /** Whether the wallet was made from words (BIP39) */
    virtual bool hasWords() = 0;
    /** Compare what was typed with the words and passphrase of the wallet; the words never leave the backend */
    virtual SeedCheck check(const QString& words, const QString& passphrase) = 0;
};

/** The words of the wallet, unlocked for the check and locked again after it */
class CoreSeedBackend : public SeedBackend
{
public:
    explicit CoreSeedBackend(WalletModel* model);
    bool hasWords() override;
    SeedCheck check(const QString& words, const QString& passphrase) override;

    /** Lower case, one space between words */
    static QString normalise(const QString& words);
    static SeedCheck compare(const QString& typed, const QString& passphrase, const QString& words, const QString& walletPassphrase);

private:
    WalletModel* model;
};

/**
 * Check a written backup of the 12 words: type them (and the passphrase, if one was set) and the wallet says whether they are the
 * words it was made from, without showing them. Electrum asks for the words back when a wallet is made; this can be done at any
 * time.
 */
class SeedCheckDialog : public QDialog
{
    Q_OBJECT

public:
    SeedCheckDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    ~SeedCheckDialog();
    void setBackend(SeedBackend* backend);

public Q_SLOTS:
    void checkClicked();
    void inputChanged();

private:
    SeedBackend* backend = nullptr;
    QPlainTextEdit* words;
    QLineEdit* passphrase;
    QLabel* result;
    QPushButton* buttonCheck;
};

#endif // RAVEN_QT_SEEDCHECKDIALOG_H
