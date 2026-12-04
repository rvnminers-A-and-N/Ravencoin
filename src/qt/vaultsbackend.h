// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VAULTSBACKEND_H
#define RAVEN_QT_VAULTSBACKEND_H

#include "assetpage.h"

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** A token that opens a vault, and where it is. */
struct VaultToken
{
    enum Place {
        Elsewhere,  //!< not in this wallet
        Here,       //!< held by a key of this wallet
        InVault,    //!< in a vault that this wallet knows
        NotIssued   //!< nobody has it: whoever issues it will control the vault
    };

    QString name;
    Place place = Elsewhere;
    QString address;    //!< where it is, if that is known
};

/** Something in a vault. */
struct VaultContent
{
    QString asset;      //!< empty for coins
    qint64 amount = 0;
    int units = 8;
    int outputs = 0;    //!< pieces that it is made of

    bool isCoin() const { return asset.isEmpty(); }
};

/** A vault (pay to asset hash) that this wallet knows. */
struct VaultEntry
{
    QString address;
    QString label;
    QString preimage;
    int required = 0;
    QList<VaultToken> tokens;
    QList<VaultContent> contents;
    bool fOpens = false;    //!< this wallet can open it without anybody else

    int held() const
    {
        int n = 0;
        for (const VaultToken& token : tokens)
            n += token.place == VaultToken::Here;
        return n;
    }
    bool isEmpty() const { return contents.isEmpty(); }
    /** Can be found again from the tokens alone, without a backup */
    bool isDerived() const { return tokens.size() == 1; }
    QStringList names() const
    {
        QStringList list;
        for (const VaultToken& token : tokens)
            list << token.name;
        return list;
    }
};

/** A token of this wallet that can be the key of a vault, with the place that a co-signer has to know. */
struct VaultKey
{
    QString name;
    bool fUnique = false;
    QString outpoint;   //!< txid:n
};

/** Something that can be moved into a vault. */
struct VaultSource
{
    QString asset;      //!< empty for coins
    int units = 8;
    qint64 available = 0;
};

struct VaultDeposit
{
    QString vault;
    QString asset;      //!< empty for coins
    qint64 amount = 0;

    bool operator==(const VaultDeposit& other) const { return vault == other.vault && asset == other.asset && amount == other.amount; }
};

struct VaultSpend
{
    QString vault;
    QString asset;      //!< empty for coins
    qint64 amount = 0;
    QString to;
    bool fFeeFromWallet = false;
    QMap<QString, QString> roots;   //!< tokens of other holders, with their places (txid:n)
    bool fPsbt = false;             //!< for co-signers: a partially signed transaction instead of the text with the raw one (not compared)

    bool operator==(const VaultSpend& other) const
    {
        return vault == other.vault && asset == other.asset && amount == other.amount && to == other.to && fFeeFromWallet == other.fFeeFromWallet && roots == other.roots;
    }
};

/** A transaction that spends from vaults, with everything that a signer has to see. */
struct VaultTransaction
{
    struct Input
    {
        QString outpoint;
        QString address;
        QString asset;          //!< empty for coins
        qint64 amount = 0;
        int units = 8;
        bool fKnown = true;     //!< this node knows what it is
        bool fMine = false;     //!< this wallet signs for it
        bool fVault = false;
        int required = 0;       //!< vaults: how many of the names have to move
        QStringList names;
        QStringList moved;      //!< the ones that do
        bool fAuthorised = false;

        /** A token that opens a vault of this transaction */
        bool fKey = false;
    };
    struct Output
    {
        QString address;        //!< empty if it has none
        QString asset;
        qint64 amount = 0;
        int units = 8;
        bool fMine = false;
        bool fVault = false;
    };

    QString hex;
    QString txid;
    QList<Input> inputs;
    QList<Output> outputs;
    qint64 fee = -1;        //!< -1 if it isn't known
    bool fComplete = false; //!< every input is signed
    bool fPsbt = false;     //!< text is a partially signed transaction (base64); hex is the final one once it is complete
    QString problem;        //!< why it can't be valid; empty if nothing is known against it

    QString text;           //!< for the other holders: the transaction and what is needed to check it

    bool isNull() const { return hex.isEmpty(); }
    bool isKnown() const
    {
        for (const Input& input : inputs) {
            if (!input.fKnown)
                return false;
        }
        return true;
    }
    /** The inputs that the move of tokens would authorise */
    QList<Input> vaultInputs() const
    {
        QList<Input> list;
        for (const Input& input : inputs) {
            if (input.fVault)
                list << input;
        }
        return list;
    }
    /** Keys of this wallet that the signature moves */
    QStringList ownKeys() const
    {
        QStringList list;
        for (const Input& input : inputs) {
            if (input.fKey && input.fMine && !input.fVault)
                list << input.asset;
        }
        return list;
    }
};

/** What the vaults page needs from the core and the wallet, see RewardsBackend. */
class VaultsBackend : public QObject
{
    Q_OBJECT

public:
    explicit VaultsBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    /** Most tokens that a vault can have */
    virtual int maxTokens() const = 0;
    /** Whether the node knows who holds an asset (needs the asset index) */
    virtual bool knowsHolders() const = 0;

    /** As read last; vaultsChanged tells when there is something new */
    virtual QList<VaultEntry> vaults() const = 0;
    virtual QList<VaultKey> keys() const = 0;
    virtual QList<VaultSource> sources() const = 0;

    virtual bool isTokenName(const QString& name) const = 0;
    virtual bool isValidAddress(const QString& address) const = 0;

    /** Work in the background, one at a time. Returns false if there is work already. The signals tell the result. */
    virtual bool startPreview(int required, const QStringList& names) = 0;
    virtual bool startAdd(int required, const QStringList& names, const QString& label) = 0;
    virtual bool startDeposit(const VaultDeposit& deposit) = 0;                 //!< prepares it; needs an unlocked wallet
    virtual bool startSendDeposit() = 0;                                        //!< what was prepared last
    virtual bool startSpend(const VaultSpend& spend) = 0;                       //!< signs it; needs an unlocked wallet
    virtual bool startProposal(const VaultSpend& spend) = 0;                    //!< for co-signers, unsigned
    virtual bool startFindTokens(const QStringList& names) = 0;                 //!< looks through all unspent outputs
    virtual bool startReview(const QString& text) = 0;
    virtual bool startSign(const VaultTransaction& transaction) = 0;            //!< needs an unlocked wallet
    virtual bool startCombine(const VaultTransaction& transaction, const QString& text) = 0;
    virtual bool startSend(const VaultTransaction& transaction) = 0;
    virtual bool startRescan(int height) = 0;                                   //!< earlier deposits of the known vaults
    virtual bool isWorking() const = 0;

    virtual bool isWalletLocked() const = 0;
    /** Ask for the passphrase if it is needed. The wallet stays unlocked as long as the result lives; null if it was cancelled. */
    virtual std::shared_ptr<void> unlockWallet() = 0;
    /** An amount of the coin, with its unit */
    virtual QString formatCoins(qint64 amount) const = 0;

    /**
     * Partially signed transactions. A wallet that has them offers to save and open them next to the text; without them
     * the page has no such buttons.
     */
    virtual bool hasPsbt() const { return false; }
    virtual bool toPsbt(const VaultTransaction& transaction, QByteArray& psbt, QString& error) const
    {
        Q_UNUSED(transaction);
        Q_UNUSED(psbt);
        error = tr("Not available");
        return false;
    }
    /** The text that startReview takes */
    virtual bool fromPsbt(const QByteArray& psbt, QString& text, QString& error) const
    {
        Q_UNUSED(psbt);
        Q_UNUSED(text);
        error = tr("Not available");
        return false;
    }

Q_SIGNALS:
    void statusChanged();
    void vaultsChanged();
    /** error is empty on success */
    void previewReady(int required, const QStringList& names, const QString& address, const QStringList& warnings, const QString& error);
    void added(const QString& address, const QString& error);
    void depositReady(const VaultDeposit& deposit, qint64 fee, const QString& error);
    void depositSent(const VaultDeposit& deposit, const QString& txid, const QString& error);
    void spendReady(const VaultSpend& spend, const VaultTransaction& transaction, const QString& error);
    void proposalReady(const VaultSpend& spend, const VaultTransaction& transaction, const QString& error);
    void tokensFound(const QMap<QString, QString>& places, const QString& error);
    void reviewReady(const VaultTransaction& transaction, const QString& error);
    void signedReady(const VaultTransaction& transaction, const QString& error);
    void sent(const QString& txid, const QString& error);
    void rescanned(const QString& error);
};

#endif // RAVEN_QT_VAULTSBACKEND_H
