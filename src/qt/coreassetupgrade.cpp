// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "coreassetupgrade.h"

#include "clientmodel.h"

#include "chainparams.h"
#include "sync.h"
#include "validation.h"
#include "versionbits.h"

#include <QDateTime>
#include <QTimer>

#include <algorithm>

static const int RETRY_DELAY = 250; // milliseconds

/** A date so far away means that there is none (2100-01-01) */
static const int64_t NO_DATE = 4102444800LL;

CoreAssetUpgradeBackend::CoreAssetUpgradeBackend(QObject* parent) :
    AssetUpgradeBackend(parent),
    clientModel(nullptr)
{
    timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, SIGNAL(timeout()), this, SLOT(update()));
}

void CoreAssetUpgradeBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), timer, SLOT(start()));
    update();
}

void CoreAssetUpgradeBackend::update()
{
    AssetUpgradeState state;
    {
        // Don't stop the GUI while a block is being connected
        TRY_LOCK(cs_main, lockMain);
        if (!lockMain) {
            timer->start(RETRY_DELAY);
            return;
        }
        if (chainActive.Tip()) {
            const Consensus::Params& params = GetParams().GetConsensus();
            const Consensus::BIP9Deployment& deployment = params.vDeployments[Consensus::DEPLOYMENT_ASSETS_V2];
            state.height = chainActive.Height();
            state.startTime = deployment.nStartTime;
            state.fSyncing = IsInitialBlockDownload();
            const bool fPlanned = deployment.nTimeout > 0 && deployment.nStartTime < NO_DATE;
            switch (VersionBitsTipState(params, Consensus::DEPLOYMENT_ASSETS_V2)) {
            case THRESHOLD_DEFINED: state.stage = fPlanned ? AssetUpgradeState::Waiting : AssetUpgradeState::Unplanned; break;
            case THRESHOLD_STARTED: state.stage = AssetUpgradeState::Signalling; break;
            case THRESHOLD_LOCKED_IN: state.stage = AssetUpgradeState::LockedIn; break;
            case THRESHOLD_ACTIVE: state.stage = AssetUpgradeState::Active; break;
            case THRESHOLD_FAILED: state.stage = fPlanned ? AssetUpgradeState::Failed : AssetUpgradeState::Unplanned; break;
            }
            if (state.stage == AssetUpgradeState::Signalling) {
                const BIP9Stats stats = VersionBitsTipStatistics(params, Consensus::DEPLOYMENT_ASSETS_V2);
                state.count = stats.count;
                state.elapsed = stats.elapsed;
                state.period = stats.period;
                state.threshold = stats.threshold;
            } else if (state.stage == AssetUpgradeState::LockedIn) {
                const int nWindow = deployment.nOverrideMinerConfirmationWindow ? deployment.nOverrideMinerConfirmationWindow : params.nMinerConfirmationWindow;
                state.activeHeight = VersionBitsTipStateSinceHeight(params, Consensus::DEPLOYMENT_ASSETS_V2) + std::max<int>(deployment.nLockedInPeriods, 1) * nWindow;
            } else if (state.stage == AssetUpgradeState::Active) {
                state.activeHeight = GetAssetsV2Height(chainActive.Tip());
            }
        }
    }

    if (state == current)
        return;
    const bool fActive = current.isActive();
    current = state;
    Q_EMIT stateChanged();
    if (fActive != current.isActive())
        Q_EMIT activeChanged(current.isActive());
}
