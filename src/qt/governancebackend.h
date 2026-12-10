// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_GOVERNANCEBACKEND_H
#define RAVEN_QT_GOVERNANCEBACKEND_H

#include "assetpage.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

/** The split of asset fees, the future-miner pool and the community fund, as getfeesplitinfo and getfundinfo tell them. */
struct FeeSplitSummary
{
    bool fActive = false;
    int height = 0;
    double burnShare = 50, poolShare = 30, fundShare = 20;  //!< percent
    qint64 poolBalance = 0;
    qint64 nextPayout = 0;
    int releaseBlocks = 0;
    qint64 poolPaid = 0;
    qint64 fundBalance = 0;
    qint64 cap = 0;
    qint64 spent = 0;
    qint64 available = 0;
    int periodEnds = 0;
    qint64 fees = 0, burned = 0, toPool = 0, toFund = 0;
    qint64 deposit = 0;
    int open = 0, maxOpen = 0;
    int voteBlocks = 0, objectionBlocks = 0, executeBlocks = 0;
    int quorumBps = 0, thresholdBps = 0;
};

/** A proposal to pay from the community fund, as getfundproposal tells it. */
struct FundProposalEntry
{
    QString txid;
    QString title;
    QString payee;
    QString documentHash;
    QString status;         //!< voting, rejected, objection, vetoed, payable, executed, expired
    int height = 0;
    int voteEnd = 0, objectionEnd = 0, executeEnd = 0;
    int executedHeight = 0;
    qint64 amount = 0;
    qint64 yes = 0, no = 0, abstain = 0;
    qint64 quorum = 0;      //!< the weight that has to be cast
    bool fQuorumMet = false;
    bool fPassed = false;
    int vetoes = 0, vetoNeeded = 0;

    qint64 cast() const { return yes + no + abstain; }
};

/** What the Governance page needs from the core and the wallet. The core one runs the RPC calls (docs/proposals/fee-split.md). */
class GovernanceBackend : public QObject
{
    Q_OBJECT

public:
    enum Action { PROPOSE, VOTE, EXECUTE, DONATE };

    explicit GovernanceBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetFeatureStatus status() const = 0;
    /** As read last; changed tells when there is something new */
    virtual FeeSplitSummary summary() const = 0;
    virtual QList<FundProposalEntry> proposals() const = 0;
    virtual bool checkAddress(const QString& address) const = 0;

    /** Work in the background, one at a time. False if there is work already; finished tells the result. All need an unlocked wallet. */
    virtual bool startPropose(qint64 amount, const QString& payee, const QString& title, const QString& documentHash) = 0;
    /** choice: yes, no or abstain */
    virtual bool startVote(const QString& txid, const QString& choice) = 0;
    virtual bool startExecute(const QString& txid) = 0;
    /** target: pool or fund */
    virtual bool startDonate(const QString& target, qint64 amount) = 0;
    virtual bool isWorking() const = 0;

    /** Miner veto (setfundveto): the proposals that the blocks of this node veto, kept until the node stops */
    virtual QStringList vetoes() const { return QStringList(); }
    virtual bool setVeto(const QString& txid, bool fVeto, QString& error) { Q_UNUSED(txid); Q_UNUSED(fVeto); error = "not available"; return false; }
    /** How an asset fee of this size is split (getfeesplitamounts); false if it can't be told */
    virtual bool feeSplit(qint64 fee, qint64& burn, qint64& pool, qint64& fund) const { Q_UNUSED(fee); burn = pool = fund = 0; return false; }

    virtual bool isWalletLocked() const = 0;
    virtual std::shared_ptr<void> unlockWallet() = 0;
    virtual QString formatCoins(qint64 amount) const = 0;

Q_SIGNALS:
    void statusChanged();
    void changed();
    void activeChanged(bool fActive);
    /** result: a txid, or what a vote came to; error is empty on success */
    void finished(int action, const QString& result, const QString& error);
};

#endif // RAVEN_QT_GOVERNANCEBACKEND_H
