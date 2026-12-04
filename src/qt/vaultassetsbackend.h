// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VAULTASSETSBACKEND_H
#define RAVEN_QT_VAULTASSETSBACKEND_H

// Vault assets ^NAME (vault_assets): what the page needs from the core and the wallet. Not the token-controlled addresses
// (P2AH), whose classes are called Vaults* for historical reasons.

#include "assetpage.h"

#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** The binding vote of a vault, its last one */
struct VaultAssetProposal
{
    QString txid;
    QString state;          //!< waiting, voting, closed, executed, expired
    QString actionHash;
    int snapshotHeight = 0;
    int votingStarts = 0;
    int endHeight = 0;
    int quorum = 0;         //!< 1/10000 of the eligible supply
    int threshold = 0;      //!< 1/10000 of yes + no
    qint64 yes = 0;
    qint64 no = 0;
    qint64 abstain = 0;
    qint64 eligible = 0;
    bool fPassed = false;
    bool fExecuted = false;
    bool fExecutable = false;
};

/** A vault and its state, settled to the tip */
struct VaultAssetEntry
{
    QString name;           //!< with the leading "^"
    QString ownerToken;
    int units = 0;
    qint64 total = 0;
    qint64 melted = 0;
    qint64 circulating = 0;
    qint64 fund = 0;
    qint64 reserve = 0;
    qint64 faceValue = 0;   //!< of one whole unit, rounded down
    bool fRemintable = false;
    bool fUnmeltByVote = false;
    bool fZeroRemintByVote = false;
    bool fTermsByVote = false;
    bool fMetadataMutable = false;
    int period = 0;
    qint64 rate = 0;        //!< parts per 10^9 of the fund per period
    qint64 fixed = 0;
    QString interestAddress;
    QString kind;           //!< interest, demurrage, none
    qint64 nextChange = 0;
    qint64 nextBoundary = 0;
    int quorumMin = 0;
    int thresholdMin = 0;
    int mintHeight = 0;
    QString metadataHash;
    qint64 held = 0;        //!< units in this wallet
    bool fOwner = false;    //!< this wallet holds the owner token
    bool fProposal = false;
    VaultAssetProposal proposal;
    QString pendingTxid;    //!< its operation in the mempool: a vault takes one at a time
};

/** A future period of the interest schedule */
struct VaultAssetPeriod
{
    qint64 period = 0;
    qint64 height = 0;
    qint64 change = 0;
    qint64 fund = 0;
    qint64 reserve = 0;
    qint64 faceValue = 0;
};

/** A token-controlled address (P2AH) that this wallet watches: melt, top-up and votes can come from it */
struct VaultAssetSource
{
    QString address;
    int required = 0;               //!< tokens that have to move
    QStringList names;              //!< its tokens
    QStringList held;               //!< the ones this wallet holds
    qint64 coins = 0;
    QMap<QString, qint64> units;    //!< vault units at it, by vault

    /** This wallet's tokens are enough to authorize it alone */
    bool opensAlone() const { return held.size() >= required; }
};

/** One thing to do with a vault. Amounts in base units; -1 means "the default the node computes" */
struct VaultAssetRequest
{
    enum Operation { Issue, Melt, Unmelt, Remint, TopUp, Reserve, Withdraw, Propose, Vote, Execute };

    Operation op = Issue;
    QString name;
    qint64 amount = 0;      //!< units (issue, melt, unmelt, remint) or coins (top-up, reserve, withdraw)
    qint64 fund = 0;        //!< issue
    qint64 reserve = 0;     //!< issue
    qint64 coins = -1;      //!< melt: payout; unmelt, remint, execute: deposit
    QString address;        //!< where units or coins go; empty: a new address of the wallet
    int units = 0;          //!< issue; remint: -1 unchanged
    bool fRemintable = true;
    bool fUnmeltByVote = false;
    bool fZeroRemintByVote = false;
    bool fTermsByVote = false;
    bool fMetadataMutable = false;
    QString ipfsHash;
    int period = 1440;
    qint64 rate = 0;
    qint64 fixed = 0;
    QString interestAddress;
    int quorumMin = 5000;
    int thresholdMin = 5001;
    // votes
    QString actionType;     //!< unmelt, zero_remint, terms, withdraw
    qint64 actionAmount = 0;
    int snapshotDelay = 10;
    int duration = 1440;
    QString proposal;
    QString choice;         //!< yes, no, abstain
    // melt, top-up and votes from a token-controlled address
    QString from;                   //!< empty: this wallet's own addresses
    QMap<QString, QString> roots;   //!< tokens of other holders and where they are (txid:n)
};

class VaultAssetsBackend : public QObject
{
    Q_OBJECT

public:
    explicit VaultAssetsBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    virtual int height() const = 0;

    /** As read last; vaultsChanged tells when there is something new */
    virtual QList<VaultAssetEntry> entries() const = 0;
    /** Vault names that can be issued with the owner tokens of this wallet, with the leading "^" */
    virtual QStringList issuableNames() const = 0;
    /** Token-controlled addresses this wallet watches, as read with the entries */
    virtual QList<VaultAssetSource> sources() const = 0;
    virtual bool schedule(const QString& name, int periods, QList<VaultAssetPeriod>& rows, QString& error) const = 0;
    virtual bool checkHash(const QString& hash) const = 0;
    virtual bool checkAddress(const QString& address) const = 0;
    virtual QString actionHash(const VaultAssetRequest& request, QString& error) const = 0;

    /** Work in the background, one at a time; false if there is work already. sent tells the result. */
    virtual bool startSend(const VaultAssetRequest& request) = 0;
    virtual bool isWorking() const = 0;

    virtual bool isWalletLocked() const = 0;
    virtual std::shared_ptr<void> unlockWallet() = 0;
    virtual QString formatCoins(qint64 amount) const = 0;
    virtual QString formatUnits(qint64 amount, int units) const = 0;

Q_SIGNALS:
    void statusChanged();
    void vaultsChanged();
    /** txid empty and error set if it failed; detail: what the node computed (payout, deposit) */
    void sent(const VaultAssetRequest& request, const QString& txid, const QString& detail, const QString& error);
    /** From a token-controlled address: signed for this wallet's tokens, the other holders still have to sign the PSBT */
    void signaturesNeeded(const VaultAssetRequest& request, const QString& psbt, const QStringList& tokens, const QString& detail);
};

#endif // RAVEN_QT_VAULTASSETSBACKEND_H
