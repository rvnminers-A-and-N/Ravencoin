// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TOKENADDRESSOPDIALOG_H
#define RAVEN_QT_TOKENADDRESSOPDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

class AssetWorker;
class PlatformStyle;
class UniValue;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** A token-controlled address of this wallet, and what is held at it (listassetauthaddresses) */
struct TokenAddressHolding
{
    QString address;
    int required = 0;
    QStringList names;              //!< the owner tokens that open it
    QStringList heldByWallet;       //!< those of them that this wallet holds
    qint64 balance = 0;
    QMap<QString, qint64> assets;   //!< assets held at the address: the tokens an operation can use
};

/** An operation of walletassetauthop: a token held at the address leaves it and comes back in the same transaction */
struct TokenAddressOp
{
    QString address;
    QString op;                     //!< issue, issueunique, reissue, tag, untag, freeze, unfreeze, freezeall, unfreezeall, message
    QString name;                   //!< asset, root, tag or channel, as the operation needs
    qint64 qty = 0;
    int units = 0;
    bool fReissuable = true;
    QString to;                     //!< to_address (issues) or address (tags, freezes)
    QStringList tags;               //!< issueunique
    QString ipfs;
    bool fFeeFromWallet = false;
    QMap<QString, QString> roots;   //!< tokens of other holders and their places (txid:n)
};

struct TokenAddressOpResult
{
    QString txid;                   //!< sent
    QString proposal;               //!< not sent: the text for the other holders ({"hex", "prevtxs"}, as Vaults > Co-sign reads it)
    bool fComplete = false;
    QStringList required;
    qint64 fee = -1;
};

class TokenAddressOpBackend
{
public:
    virtual ~TokenAddressOpBackend() {}
    virtual bool holdings(QList<TokenAddressHolding>& result, QString& error) = 0;
    /** fBroadcast: sign and send; otherwise sign what this wallet can and return the text for the other holders */
    virtual bool run(const TokenAddressOp& op, bool fBroadcast, TokenAddressOpResult& result, QString& error) = 0;
};

class CoreTokenAddressOpBackend : public TokenAddressOpBackend
{
public:
    explicit CoreTokenAddressOpBackend(const CoreCaller& caller);
    bool holdings(QList<TokenAddressHolding>& result, QString& error) override;
    bool run(const TokenAddressOp& op, bool fBroadcast, TokenAddressOpResult& result, QString& error) override;
    static QList<TokenAddressHolding> fromList(const UniValue& value);
    static UniValue params(const TokenAddressOp& op, bool fBroadcast);
    static TokenAddressOpResult fromResult(const UniValue& value);

private:
    CoreCaller call;
};

/** Use a token held at a token-controlled address: issue, reissue, tag, freeze or send a message. Alone, or prepared for co-signers. */
class TokenAddressOpDialog : public QDialog
{
    Q_OBJECT

public:
    explicit TokenAddressOpDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(TokenAddressOpBackend* backend);
    bool isWorking() const;

    /** The token an operation uses, for the name typed */
    static QString tokenFor(const QString& op, const QString& name);
    /** "NAME! txid:n" lines (as Vaults > Co-sign copies them); false with the line that isn't one */
    static bool parseRoots(const QString& text, QMap<QString, QString>& roots, QString& error);
    /** The operation in the fields; false with why not */
    bool currentOp(TokenAddressOp& op, QString& error) const;

Q_SIGNALS:
    /** The prepared text is to be reviewed and signed by the other holders: Vaults > Co-sign */
    void cosignRequested(const QString& text);

private Q_SLOTS:
    void opChanged();
    void addressChanged();
    void inputChanged();
    void sendClicked();
    void prepareClicked();

private:
    void run(bool fBroadcast);
    void showHolding();

    TokenAddressOpBackend* backend = nullptr;
    AssetWorker* worker;
    QList<TokenAddressHolding> holdingList;
    QComboBox* address;
    QLabel* holding;
    QComboBox* operation;
    QFormLayout* form;
    QLineEdit* name;
    QLineEdit* qty;
    QSpinBox* units;
    QCheckBox* reissuable;
    QLineEdit* to;
    QLineEdit* tags;
    QLineEdit* ipfs;
    QCheckBox* feeFromWallet;
    QPlainTextEdit* roots;
    QLabel* hint;
    QLabel* result;
    QPlainTextEdit* proposal;
    QPushButton* buttonSend;
    QPushButton* buttonPrepare;
    QPushButton* buttonCopy;
    QPushButton* buttonCosign;
};

#endif // RAVEN_QT_TOKENADDRESSOPDIALOG_H
