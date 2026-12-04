// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corerewardsbackend.h"

#include "assetworker.h"
#include "clientmodel.h"
#include "optionsmodel.h"
#include "ravenunits.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "assets/assetsnapshotdb.h"
#include "assets/rewards.h"
#include "assets/snapshotrequestdb.h"
#include "base58.h"
#include "sync.h"
#include "ui_interface.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QDateTime>
#include <QTimer>

static const int REPORT_DELAY = 250; // milliseconds
static const std::string COIN_NAME = "RVN";

namespace {

CRewardSnapshot RequestToCore(const RewardRequest& request)
{
    return CRewardSnapshot(request.asset.toStdString(), request.reward.toStdString(), request.exceptions.join(",").toStdString(), request.amount, request.height);
}

DistributionEntry::State StateFromCore(int nStatus)
{
    switch (nStatus) {
    case CRewardSnapshot::PROCESSING: return DistributionEntry::UnderWay;
    case CRewardSnapshot::COMPLETE: return DistributionEntry::Complete;
    case CRewardSnapshot::LOW_FUNDS: return DistributionEntry::NoFunds;
    case CRewardSnapshot::NOT_ENOUGH_FEE: return DistributionEntry::NoFee;
    case CRewardSnapshot::LOW_REWARDS: return DistributionEntry::NoRewards;
    case CRewardSnapshot::STUCK_TX: return DistributionEntry::Conflict;
    case CRewardSnapshot::NETWORK_ERROR: return DistributionEntry::NoNetwork;
    case CRewardSnapshot::FAILED_CREATE_TRANSACTION: return DistributionEntry::NotCreated;
    case CRewardSnapshot::FAILED_COMMIT_TRANSACTION: return DistributionEntry::NotSent;
    default: return DistributionEntry::Failed;
    }
}

int UnitsOf(const std::string& name)
{
    CNewAsset asset;
    if (IsAssetNameAnOwner(name))
        return OWNER_UNITS;
    if (passets && passets->GetAssetMetaDataIfExists(name, asset))
        return asset.units;
    return MAX_UNIT;
}

} // namespace

CoreRewardsBackend::CoreRewardsBackend(QObject* parent) :
    RewardsBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    fRewardsChanged(false),
    fWalletChanged(false),
    fRetry(false),
    cachedStatus(AssetFeatureStatus::Unavailable, tr("Loading...")),
    nCachedHeight(0)
{
    reportTimer = new QTimer(this);
    reportTimer->setSingleShot(true);
    connect(reportTimer, SIGNAL(timeout()), this, SLOT(report()));

    // This comes from other threads, with locks held: only queue it
    rewardsConnection = uiInterface.NotifyRewardsChanged.connect([this]() {
        QMetaObject::invokeMethod(this, "coreRewardsChanged", Qt::QueuedConnection);
    });
}

CoreRewardsBackend::~CoreRewardsBackend()
{
    rewardsConnection.disconnect();
    delete worker; // before what it uses
}

void CoreRewardsBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(blocksChanged()));
    blocksChanged();
}

void CoreRewardsBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    cachedAssets.clear();
    cachedSources.clear();
    if (walletModel) {
        connect(walletModel, SIGNAL(balanceChanged(CAmount,CAmount,CAmount,CAmount,CAmount,CAmount)), this, SLOT(balanceChanged()));
        connect(walletModel, SIGNAL(encryptionStatusChanged()), this, SIGNAL(statusChanged()));
    }
    balanceChanged();
}

AssetFeatureStatus CoreRewardsBackend::status() const
{
    if (!fAssetIndex)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("Snapshots and rewards need the asset index, which is off. Add assetindex=1 to the configuration file, or start with -assetindex. The node then has to read all blocks again once (-reindex), which takes hours."));

    if (!passets || !passetsdb || !pSnapshotRequestDb || !pAssetSnapshotDb || !pDistributeSnapshotDb)
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Unavailable, tr("The databases of the snapshots are not available. A restart might help."));

    // Don't stop the GUI while a block is being connected
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain) {
        fRetry = true;
        return cachedStatus;
    }

    if (!AreAssetsDeployed())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, IsInitialBlockDownload() ? tr("The blocks that activate assets have not been downloaded yet.") : tr("Assets are not active on this chain yet."));

    if (IsInitialBlockDownload())
        return cachedStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, tr("The node is still synchronizing. Snapshots of blocks that are still to come are taken meanwhile; rewards are paid when it has finished."));

    return cachedStatus = AssetFeatureStatus();
}

bool CoreRewardsBackend::isSyncing() const
{
    return cachedStatus.state == AssetFeatureStatus::Syncing || cachedStatus.state == AssetFeatureStatus::NotActive;
}

int CoreRewardsBackend::height() const
{
    TRY_LOCK(cs_main, lockMain);
    if (lockMain)
        nCachedHeight = chainActive.Height();
    else
        fRetry = true;
    return nCachedHeight;
}

QStringList CoreRewardsBackend::assets() const
{
    rewardSources(); // reads both
    return cachedAssets;
}

int CoreRewardsBackend::unitsOf(const QString& asset) const
{
    // Short, and only for what is shown
    LOCK(cs_main);
    return UnitsOf(asset.toStdString());
}

QList<RewardSource> CoreRewardsBackend::rewardSources() const
{
    if (!walletModel || !walletModel->getWallet())
        return cachedSources;

    CWallet* wallet = walletModel->getWallet();
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain) {
        fRetry = true;
        return cachedSources;
    }
    TRY_LOCK(wallet->cs_wallet, lockWallet);
    if (!lockWallet) {
        fRetry = true;
        return cachedSources;
    }

    cachedAssets.clear();
    cachedSources.clear();

    RewardSource coin;
    coin.name = QString::fromStdString(COIN_NAME);
    coin.fCoin = true;
    coin.available = wallet->GetBalance();
    cachedSources.append(coin);

    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    wallet->AvailableAssets(mapAssetCoins);
    for (const auto& item : mapAssetCoins) {
        AssetType type;
        if (item.second.empty() || !IsAssetNameValid(item.first, type))
            continue;
        std::string name = item.first;
        if (type == AssetType::OWNER) {
            // The holder of the owner token can distribute the asset
            name = name.substr(0, name.size() - 1);
            RewardSource source;
            source.name = QString::fromStdString(name);
            source.units = UnitsOf(name);
            const auto coins = mapAssetCoins.find(name);
            if (coins != mapAssetCoins.end()) {
                for (const COutput& out : coins->second) {
                    CAssetOutputEntry data;
                    if (GetAssetData(out.tx->tx->vout[out.i].scriptPubKey, data, true))
                        source.available += data.nAmount;
                }
            }
            cachedSources.append(source);
        } else if (type == AssetType::UNIQUE || type == AssetType::MSGCHANNEL) {
            continue; // no snapshots
        }
        const QString asset = QString::fromStdString(name);
        if (!cachedAssets.contains(asset))
            cachedAssets.append(asset);
    }
    cachedAssets.sort();
    return cachedSources;
}

QList<SnapshotEntry> CoreRewardsBackend::snapshots() const
{
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain) {
        fRetry = true;
        return cachedSnapshots;
    }

    std::vector<CSnapshotInfo> vSnapshots;
    std::pair<int, std::string> error;
    ListSnapshots(vSnapshots, error);

    cachedSnapshots.clear();
    for (const CSnapshotInfo& info : vSnapshots) {
        SnapshotEntry entry;
        entry.asset = QString::fromStdString(info.strName);
        entry.height = info.nHeight;
        entry.state = info.state == CSnapshotInfo::PENDING ? SnapshotEntry::Waiting : info.state == CSnapshotInfo::TAKEN ? SnapshotEntry::Taken : SnapshotEntry::Missed;
        cachedSnapshots.append(entry);
    }
    return cachedSnapshots;
}

bool CoreRewardsBackend::requestSnapshot(const QString& asset, int height, QString& error)
{
    std::pair<int, std::string> coreError;
    if (RequestSnapshot(asset.toStdString(), height, coreError))
        return true;
    error = QString::fromStdString(coreError.second);
    return false;
}

bool CoreRewardsBackend::purgeSnapshot(const QString& asset, int height, QString& error)
{
    if (!pAssetSnapshotDb) {
        error = tr("The databases of the snapshots are not available.");
        return false;
    }
    LOCK(cs_main);
    if (!pAssetSnapshotDb->RemoveOwnershipSnapshot(asset.toStdString(), height)) {
        error = tr("There is no snapshot of %1 at block %2.").arg(asset).arg(height);
        return false;
    }
    return true;
}

bool CoreRewardsBackend::cancelSnapshot(const QString& asset, int height, QString& error)
{
    std::pair<int, std::string> coreError;
    if (CancelSnapshotRequest(asset.toStdString(), height, coreError))
        return true;
    error = QString::fromStdString(coreError.second);
    return false;
}

int CoreRewardsBackend::rewardHeight(int snapshotHeight) const
{
    return GetRewardHeight(snapshotHeight);
}

QList<DistributionEntry> CoreRewardsBackend::distributions() const
{
    TRY_LOCK(cs_main, lockMain);
    if (!lockMain) {
        fRetry = true;
        return cachedDistributions;
    }

    std::vector<CRewardInfo> vDistributions;
    std::pair<int, std::string> error;
    ListRewardDistributions(vDistributions, error);

    cachedDistributions.clear();
    for (const CRewardInfo& info : vDistributions) {
        DistributionEntry entry;
        entry.id = QString::fromStdString(info.hash.GetHex());
        entry.request.asset = QString::fromStdString(info.snapshot.strOwnershipAsset);
        entry.request.height = info.snapshot.nHeight;
        entry.request.reward = QString::fromStdString(info.snapshot.strDistributionAsset);
        entry.request.amount = info.snapshot.nDistributionAmount;
        if (!info.snapshot.strExceptionAddresses.empty())
            entry.request.exceptions = QString::fromStdString(info.snapshot.strExceptionAddresses).split(",");
        entry.request.changeAddress = QString::fromStdString(info.payer.strChangeAddress);
        entry.units = info.snapshot.strDistributionAsset == COIN_NAME ? MAX_UNIT : UnitsOf(info.snapshot.strDistributionAsset);
        entry.wallet = QString::fromStdString(info.payer.strWallet);
        entry.state = StateFromCore(info.snapshot.nStatus);
        entry.fActive = info.fActive;
        for (const auto& item : info.vTransactions) {
            entry.txids.append(QString::fromStdString(item.first.GetHex()));
            if (item.second > 0)
                entry.confirmed++;
        }
        // The snapshot doesn't change any more, so this is only worked out once
        if (!mapTransactions.contains(entry.id)) {
            CRewardPreview preview;
            mapTransactions[entry.id] = PreviewRewardDistribution(info.snapshot, preview, error) ? preview.nTransactions : 0;
        }
        entry.transactions = std::max(mapTransactions[entry.id], entry.txids.size());
        cachedDistributions.append(entry);
    }
    return cachedDistributions;
}

bool CoreRewardsBackend::cancelDistribution(const QString& id, QString& error)
{
    LOCK(cs_main);
    if (pDistributeSnapshotDb && CancelDistributeRewardSnapshot(uint256S(id.toStdString())))
        return true;
    error = tr("It is complete, or has been stopped already.");
    return false;
}

bool CoreRewardsBackend::startHolders(const QString& asset, int height)
{
    return worker->start([this, asset, height]() -> AssetWorker::Result {
        std::vector<OwnerAndAmount> vHolders;
        std::pair<int, std::string> coreError;
        QString error;
        if (!GetSnapshotHolders(asset.toStdString(), height, vHolders, coreError))
            error = QString::fromStdString(coreError.second);
        QList<HolderEntry> holders;
        for (const OwnerAndAmount& holder : vHolders) {
            HolderEntry entry;
            entry.address = QString::fromStdString(holder.address);
            entry.amount = holder.amount;
            holders.append(entry);
        }
        return [this, asset, height, holders, error]() { Q_EMIT holdersReady(asset, height, holders, error); };
    });
}

bool CoreRewardsBackend::startPreview(const RewardRequest& request)
{
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    if (!wallet)
        return false;

    return worker->start([this, request, wallet]() -> AssetWorker::Result {
        const CRewardSnapshot snapshot = RequestToCore(request);
        CRewardPreview corePreview;
        std::pair<int, std::string> coreError;
        QString error;
        RewardPreview preview;
        if (!CheckRewardDistribution(wallet, snapshot, request.changeAddress.toStdString(), coreError) ||
            !PreviewRewardDistribution(snapshot, corePreview, coreError)) {
            error = QString::fromStdString(coreError.second);
        } else {
            for (size_t i = 0; i < corePreview.vPayments.size(); i++) {
                RewardPreview::Payment payment;
                payment.address = QString::fromStdString(corePreview.vPayments[i].address);
                payment.holds = corePreview.vHoldings[i];
                payment.amount = corePreview.vPayments[i].amount;
                preview.payments.append(payment);
            }
            preview.holders = corePreview.nHolders;
            preview.excluded = corePreview.nExcluded;
            for (const std::string& address : corePreview.vUnknown)
                preview.unknown.append(QString::fromStdString(address));
            preview.total = corePreview.nTotal;
            preview.remainder = corePreview.nRemainder;
            preview.transactions = corePreview.nTransactions;
        }
        return [this, request, preview, error]() { Q_EMIT previewReady(request, preview, error); };
    });
}

bool CoreRewardsBackend::startFee(const RewardRequest& request)
{
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    if (!wallet)
        return false;

    return worker->start([this, request, wallet]() -> AssetWorker::Result {
        CAmount nFee = 0;
        std::pair<int, std::string> coreError;
        QString error;
        if (!EstimateRewardFee(wallet, RequestToCore(request), request.changeAddress.toStdString(), nFee, coreError))
            error = QString::fromStdString(coreError.second);
        return [this, request, nFee, error]() { Q_EMIT feeReady(request, nFee, error); };
    });
}

bool CoreRewardsBackend::startDistribution(const RewardRequest& request)
{
    CWallet* wallet = walletModel ? walletModel->getWallet() : nullptr;
    if (!wallet)
        return false;

    return worker->start([this, request, wallet]() -> AssetWorker::Result {
        CRewardSnapshot snapshot = RequestToCore(request);
        std::pair<int, std::string> coreError;
        QString error;
        if (!StartRewardDistribution(wallet, snapshot, request.changeAddress.toStdString(), coreError))
            error = QString::fromStdString(coreError.second);
        return [this, request, error]() { Q_EMIT distributionStarted(request, error); };
    });
}

bool CoreRewardsBackend::isWorking() const
{
    return worker->isWorking();
}

bool CoreRewardsBackend::isValidAddress(const QString& address) const
{
    return IsValidDestinationString(address.toStdString());
}

bool CoreRewardsBackend::isWalletLocked() const
{
    return walletModel && walletModel->getEncryptionStatus() == WalletModel::Locked;
}

std::shared_ptr<void> CoreRewardsBackend::unlockWallet()
{
    if (!walletModel)
        return nullptr;

    std::shared_ptr<WalletModel::UnlockContext> context = std::make_shared<WalletModel::UnlockContext>(walletModel->requestUnlock());
    if (!context->isValid())
        return nullptr;
    return context;
}

QString CoreRewardsBackend::formatCoins(qint64 amount) const
{
    const int nUnit = walletModel && walletModel->getOptionsModel() ? walletModel->getOptionsModel()->getDisplayUnit() : (int)RavenUnits::RVN;
    return RavenUnits::formatWithUnit(nUnit, amount, false, RavenUnits::separatorAlways);
}

void CoreRewardsBackend::startReport()
{
    if (!reportTimer->isActive())
        reportTimer->start(REPORT_DELAY);
}

void CoreRewardsBackend::coreRewardsChanged()
{
    fRewardsChanged = true;
    startReport();
}

void CoreRewardsBackend::blocksChanged()
{
    // Snapshots become due and payments confirmed
    fRewardsChanged = true;
    startReport();
}

void CoreRewardsBackend::balanceChanged()
{
    fWalletChanged = true;
    startReport();
}

void CoreRewardsBackend::report()
{
    const bool fWallet = fWalletChanged;
    const bool fRewards = fRewardsChanged;
    const bool fRetried = fRetry;
    fWalletChanged = fRewardsChanged = fRetry = false;

    const AssetFeatureStatus before = cachedStatus;
    if (status() != before)
        Q_EMIT statusChanged();
    if (fRewards || fRetried)
        Q_EMIT rewardsChanged();
    if (fWallet || fRetried)
        Q_EMIT walletChanged();

    if (fRetry)
        startReport(); // the node was busy
}
