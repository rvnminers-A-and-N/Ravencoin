// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "coregovernancebackend.h"

#include "assetworker.h"
#include "clientmodel.h"
#include "corecall.h"
#include "walletmodel.h"

#include "base58.h"
#include "core_io.h"
#include "rpc/server.h"
#include "sync.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <univalue.h>

#include <QTimer>

static const int REPORT_DELAY = 250; // milliseconds

namespace {

qint64 Coins(const UniValue& object, const char* key)
{
    const UniValue& value = find_value(object, key);
    if (value.isNull())
        return 0;
    try {
        return AmountFromValue(value);
    } catch (...) {
        return 0;
    }
}

int Int(const UniValue& object, const char* key)
{
    const UniValue& value = find_value(object, key);
    return value.isNum() ? (int)value.get_int64() : 0;
}

QString Text(const UniValue& object, const char* key)
{
    const UniValue& value = find_value(object, key);
    return value.isStr() ? QString::fromStdString(value.get_str()) : QString();
}

bool Bool(const UniValue& object, const char* key)
{
    const UniValue& value = find_value(object, key);
    return value.isBool() && value.get_bool();
}

double Share(const UniValue& shares, const char* key)
{
    const UniValue& value = find_value(shares, key);
    return value.isNum() ? value.get_real() : 0;
}

} // namespace

CoreGovernanceBackend::CoreGovernanceBackend(QObject* parent) :
    GovernanceBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    reader(new AssetWorker(this)),
    fReload(false),
    fWasActive(false),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading..."))
{
    reportTimer = new QTimer(this);
    reportTimer->setSingleShot(true);
    connect(reportTimer, SIGNAL(timeout()), this, SLOT(report()));
}

CoreGovernanceBackend::~CoreGovernanceBackend()
{
    delete worker; // before what they use
    delete reader;
}

CWallet* CoreGovernanceBackend::wallet() const
{
    return walletModel ? walletModel->getWallet() : nullptr;
}

void CoreGovernanceBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(reload()));
    reload();
}

void CoreGovernanceBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    if (walletModel) {
        connect(walletModel, SIGNAL(transactionsChanged()), this, SLOT(reload()));
        connect(walletModel, SIGNAL(encryptionStatusChanged(int)), this, SIGNAL(statusChanged()));
    }
    reload();
}

AssetFeatureStatus CoreGovernanceBackend::status() const
{
    if (!walletModel)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The wallet is not available."));

    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain)
        return cachedStatus;

    if (!IsFeeSplitActiveAfter(chainActive.Tip()))
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate the community fund have not been downloaded yet.") : tr("The fee split and the community fund are not active on this network yet."));
    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. What is shown may be out of date."));
    return cachedStatus = AssetFeatureStatus();
}

bool CoreGovernanceBackend::checkAddress(const QString& address) const
{
    return IsValidDestination(DecodeDestination(address.toStdString()));
}

FeeSplitSummary CoreGovernanceBackend::SummaryFromJSON(const UniValue& info, const UniValue& fund)
{
    FeeSplitSummary s;
    s.fActive = Bool(info, "active");
    s.height = Int(info, "height");
    const UniValue& shares = find_value(info, "shares");
    s.burnShare = Share(shares, "burn");
    s.poolShare = Share(shares, "pool");
    s.fundShare = Share(shares, "fund");
    const UniValue& pool = find_value(info, "pool");
    s.poolBalance = Coins(pool, "balance");
    s.nextPayout = Coins(pool, "next_payout");
    s.releaseBlocks = Int(pool, "release_blocks");
    s.poolPaid = Coins(pool, "paid");
    const UniValue& escrow = find_value(info, "fund");
    s.fundBalance = Coins(escrow, "balance");
    s.cap = Coins(escrow, "cap");
    s.spent = Coins(escrow, "spent");
    s.available = Coins(escrow, "available");
    s.periodEnds = Int(escrow, "period_ends");
    const UniValue& totals = find_value(info, "totals");
    s.fees = Coins(totals, "fees");
    s.burned = Coins(totals, "burned");
    s.toPool = Coins(totals, "to_pool");
    s.toFund = Coins(totals, "to_fund");
    s.deposit = Coins(fund, "deposit");
    s.open = Int(fund, "open");
    s.maxOpen = Int(fund, "max_open");
    s.voteBlocks = Int(fund, "vote_blocks");
    s.objectionBlocks = Int(fund, "objection_blocks");
    s.executeBlocks = Int(fund, "execute_blocks");
    s.quorumBps = Int(fund, "quorum_bps");
    s.thresholdBps = Int(fund, "threshold_bps");
    return s;
}

FundProposalEntry CoreGovernanceBackend::ProposalFromJSON(const UniValue& p)
{
    FundProposalEntry e;
    e.txid = Text(p, "txid");
    e.title = Text(p, "title");
    e.payee = Text(p, "payee");
    e.documentHash = Text(p, "document_hash");
    e.status = Text(p, "status");
    e.height = Int(p, "height");
    e.voteEnd = Int(p, "vote_end");
    e.objectionEnd = Int(p, "objection_end");
    e.executeEnd = Int(p, "execute_end");
    e.executedHeight = Int(p, "executed_height");
    e.amount = Coins(p, "amount");
    e.yes = Coins(p, "yes");
    e.no = Coins(p, "no");
    e.abstain = Coins(p, "abstain");
    e.quorum = Coins(p, "quorum");
    e.fQuorumMet = Bool(p, "quorum_met");
    e.fPassed = Bool(p, "passed");
    e.vetoes = Int(p, "vetoes");
    e.vetoNeeded = Int(p, "veto_needed");
    return e;
}

QString CoreGovernanceBackend::reasonText(const QString& reason)
{
    const QString code = reason.section(':', 0, 0).trimmed();
    if (code == "bad-fund-cap")
        return tr("The fund can't pay this much in this period. The cap is a share of the fund at the start of each period; try again in the next one.");
    if (code == "bad-fund-execute")
        return tr("This proposal can't be paid now: it has to have passed, its objection window has to be over, and it can only be paid once.");
    if (code == "bad-fund-too-many")
        return tr("There are as many open proposals as the rules allow. Wait until one closes.");
    if (code == "bad-fund-value")
        return tr("A proposal has to carry the deposit.");
    if (code == "bad-fund-ballot-window")
        return tr("Voting on this proposal is closed, or it starts with the next block.");
    if (code == "bad-fund-ballot-weight")
        return tr("This wallet has no coins that are older than the proposal, so it has no vote on it.");
    if (code == "fund-proposal-in-mempool")
        return tr("Another proposal is waiting for a block. Only one can wait at a time; try again after the next block.");
    if (code == "fund-execute-in-mempool")
        return tr("Another payment from the fund is waiting for a block. Try again after the next block.");
    if (code == "bad-fund-payload")
        return tr("The proposal is not in the fixed format: a title of 1 to 64 plain characters, an address and a 64-digit document hash.");
    return reason;
}

bool CoreGovernanceBackend::startCall(int action, const std::string& method, const UniValue& params)
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return false;
    return worker->start([this, action, method, params, pwallet]() -> AssetWorker::Result {
        UniValue result;
        QString error, text;
        if (CoreCall(pwallet, method, params, result, error)) {
            if (result.isStr())
                text = QString::fromStdString(result.get_str());
            else if (action == VOTE)
                text = QString::number(find_value(result, "txids").size()) + " " + QString::number(Coins(result, "weight"));
            else
                text = Text(result, "txid");
        } else {
            error = reasonText(error);
        }
        return [this, action, text, error]() {
            reload();
            Q_EMIT finished(action, text, error);
        };
    });
}

bool CoreGovernanceBackend::startPropose(qint64 amount, const QString& payee, const QString& title, const QString& documentHash)
{
    UniValue params(UniValue::VARR);
    params.push_back(ValueFromAmount(amount));
    params.push_back(payee.toStdString());
    params.push_back(title.toStdString());
    params.push_back(documentHash.toStdString());
    return startCall(PROPOSE, "createfundproposal", params);
}

bool CoreGovernanceBackend::startVote(const QString& txid, const QString& choice)
{
    UniValue params(UniValue::VARR);
    params.push_back(txid.toStdString());
    params.push_back(choice.toStdString());
    return startCall(VOTE, "votefundproposal", params);
}

bool CoreGovernanceBackend::startExecute(const QString& txid)
{
    UniValue params(UniValue::VARR);
    params.push_back(txid.toStdString());
    return startCall(EXECUTE, "executefundproposal", params);
}

bool CoreGovernanceBackend::startDonate(const QString& target, qint64 amount)
{
    UniValue params(UniValue::VARR);
    params.push_back(target.toStdString());
    params.push_back(ValueFromAmount(amount));
    return startCall(DONATE, "donatefeesplit", params);
}

QStringList CoreGovernanceBackend::vetoes() const
{
    return cachedVetoes;
}

bool CoreGovernanceBackend::setVeto(const QString& txid, bool fVeto, QString& error)
{
    UniValue params(UniValue::VARR), result;
    params.push_back(txid.toStdString());
    params.push_back(UniValue(fVeto)); // not the int overload
    if (!CoreCall(nullptr, "setfundveto", params, result, error))
        return false;
    cachedVetoes.removeAll(txid);
    if (fVeto)
        cachedVetoes.append(txid);
    Q_EMIT changed();
    return true;
}

bool CoreGovernanceBackend::feeSplit(qint64 fee, qint64& burn, qint64& pool, qint64& fund) const
{
    UniValue params(UniValue::VARR), result;
    params.push_back(ValueFromAmount(fee));
    QString error;
    if (!CoreCall(nullptr, "getfeesplitamounts", params, result, error))
        return false;
    burn = Coins(result, "burn");
    pool = Coins(result, "pool");
    fund = Coins(result, "fund");
    return true;
}

bool CoreGovernanceBackend::isWorking() const
{
    return worker->isWorking();
}

bool CoreGovernanceBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreGovernanceBackend::unlockWallet()
{
    return UnlockWalletModel(walletModel);
}

QString CoreGovernanceBackend::formatCoins(qint64 amount) const
{
    return FormatCoins(walletModel, amount);
}

void CoreGovernanceBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY);
}

void CoreGovernanceBackend::reload()
{
    fReload = true;
    startReport();
}

void CoreGovernanceBackend::report()
{
    const AssetFeatureStatus before = cachedStatus;
    if (status() != before)
        Q_EMIT statusChanged();
    const bool fActive = cachedStatus.usable();
    if (fActive != fWasActive) {
        fWasActive = fActive;
        Q_EMIT activeChanged(fActive);
    }
    if (!fActive || !fReload)
        return;
    if (reader->isWorking()) {
        startReport();
        return;
    }

    fReload = false;
    reader->start([this]() -> AssetWorker::Result {
        UniValue info, fund, list, vetoList;
        QString error;
        const bool fOk = CoreCall(nullptr, "getfeesplitinfo", UniValue(UniValue::VARR), info, error) &&
                         CoreCall(nullptr, "getfundinfo", UniValue(UniValue::VARR), fund, error) &&
                         CoreCall(nullptr, "listfundproposals", UniValue(UniValue::VARR), list, error) &&
                         CoreCall(nullptr, "listfundvetoes", UniValue(UniValue::VARR), vetoList, error);
        FeeSplitSummary summary;
        QList<FundProposalEntry> entries;
        QStringList vetoed;
        if (fOk) {
            summary = SummaryFromJSON(info, fund);
            for (unsigned int i = 0; i < list.size(); i++)
                entries.append(ProposalFromJSON(list[i]));
            for (unsigned int i = 0; i < vetoList.size(); i++)
                if (vetoList[i].isStr())
                    vetoed.append(QString::fromStdString(vetoList[i].get_str()));
        }
        return [this, fOk, summary, entries, vetoed]() {
            if (!fOk)
                return;
            cachedSummary = summary;
            cachedProposals = entries;
            cachedVetoes = vetoed;
            Q_EMIT changed();
        };
    });
}
