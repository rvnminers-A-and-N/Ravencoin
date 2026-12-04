// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_CONSENSUS_PARAMS_H
#define RAVEN_CONSENSUS_PARAMS_H

#include "uint256.h"
#include <map>
#include <string>

namespace Consensus {

enum DeploymentPos
{
    DEPLOYMENT_TESTDUMMY,
    DEPLOYMENT_ASSETS, // Deployment of RIP2
    DEPLOYMENT_MSG_REST_ASSETS, // Delpoyment of RIP5 and Restricted assets
    DEPLOYMENT_TRANSFER_SCRIPT_SIZE,
    DEPLOYMENT_ENFORCE_VALUE,
    DEPLOYMENT_COINBASE_ASSETS,
    DEPLOYMENT_TRANSFER_OVERFLOW,   // Deployment of asset transfer qty overflow check   
    DEPLOYMENT_ASSETS_V2,           // assets_v2 (hard fork): the shared asset upgrade of Ravencoin and Evrmore
    DEPLOYMENT_FEE_SPLIT,           // fee_split (hard fork): asset fees split between burn, miner pool and community fund
    // DEPLOYMENT_CSV, // Deployment of BIP68, BIP112, and BIP113.
//    DEPLOYMENT_SEGWIT, // Deployment of BIP141, BIP143, and BIP147.
    // NOTE: Also add new deployments to VersionBitsDeploymentInfo in versionbits.cpp
    MAX_VERSION_BITS_DEPLOYMENTS
};

/**
 * Struct for each individual consensus rule change using BIP9.
 */
struct BIP9Deployment {
    /** Bit position to select the particular bit in nVersion. */
    int bit;
    /** Start MedianTime for version bits miner confirmation. Can be a date in the past */
    int64_t nStartTime;
    /** Timeout/expiry MedianTime for the deployment attempt. */
    int64_t nTimeout;
    /** Use to override the confirmation window on a specific BIP */
    uint32_t nOverrideMinerConfirmationWindow;
    /** Use to override the the activation threshold on a specific BIP */
    uint32_t nOverrideRuleChangeActivationThreshold;
    /** How many windows the deployment stays LOCKED_IN before it is ACTIVE. 1 is BIP9 */
    uint32_t nLockedInPeriods = 1;
};

/**
 * Fork deployments (doc/deployments.md) are configured on main net and testnet but not started: their start is
 * DEPLOYMENT_START_TBD until a release sets a date, the one value to change per deployment and network. Testnet's date is
 * meant to precede main net's by at least six months.
 */
static const int64_t DEPLOYMENT_START_TBD = 4102444800LL; // 2100-01-01 00:00:00 UTC: not scheduled
//! Signalling window on main net and testnet: one year from the start
static const int64_t DEPLOYMENT_WINDOW = 365LL * 24 * 60 * 60;
//! Windows in LOCKED_IN: 22 x 2016 blocks of one minute are 30.8 days, at least 30 days between lock-in and activation
static const uint32_t DEPLOYMENT_LOCKED_IN_PERIODS = 22;

/**
 * Parameters that influence chain consensus.
 */
struct Params {
    uint256 hashGenesisBlock;
    int nSubsidyHalvingInterval;
    /** Block height and hash at which BIP34 becomes active */
    bool nBIP34Enabled;
    bool nBIP65Enabled;
    bool nBIP66Enabled;
    // uint256 BIP34Hash;
    /** Block height at which BIP65 becomes active */
    // int BIP65Height;
    /** Block height at which BIP66 becomes active */
    // int BIP66Height;
    /**
     * Minimum blocks including miner confirmation of the total of 2016 blocks in a retargeting period,
     * (nPowTargetTimespan / nPowTargetSpacing) which is also used for BIP9 deployments.
     * Examples: 1916 for 95%, 1512 for testchains.
     */
    uint32_t nRuleChangeActivationThreshold;
    /**
     * Does the P2AH spending rule, once active, also cover coins of the form that were created before? Fixed per chain
     * before release: yes if the chain has no unspent output of the form (docs/proposals/p2ah.md). Holder records of
     * such coins keep their old address in either case.
     */
    bool fAssetAuthEarlyCoins = false;
    uint32_t nMinerConfirmationWindow;
    BIP9Deployment vDeployments[MAX_VERSION_BITS_DEPLOYMENTS];
    /** Proof of work parameters */
    uint256 powLimit;
    uint256 kawpowLimit;
    bool fPowAllowMinDifficultyBlocks;
    bool fPowNoRetargeting;
    int64_t nPowTargetSpacing;
    int64_t nPowTargetTimespan;
    int64_t DifficultyAdjustmentInterval() const { return nPowTargetTimespan / nPowTargetSpacing; }
    uint256 nMinimumChainWork;
    uint256 defaultAssumeValid;
    bool nSegwitEnabled;
    bool nCSVEnabled;
    int nHeightHeaderCheckActivation;

    /**
     * fee_split (docs/proposals/fee-split.md): shares of every asset fee in parts per 10,000 (they add up to 10,000; fixed
     * at activation, changed only by a later fork), the pool's release and the community fund's safeguards.
     */
    int nFeeSplitBurnBps = 5000;
    int nFeeSplitPoolBps = 3000;
    int nFeeSplitFundBps = 2000;
    int nFeePoolReleaseBlocks = 10080;  //!< pool payout per block = ceil(pool / this)
    int nFundVoteBlocks = 10080;        //!< voting window after a proposal
    int nFundObjectionBlocks = 10080;   //!< delay between a passed vote and payout (miner veto window)
    int nFundExecuteBlocks = 43200;     //!< window in which a passed proposal may be executed
    int nFundCapPeriod = 43200;         //!< cap period in blocks
    int nFundCapBps = 1000;             //!< share of the fund (at the start of a period) payable per period
    int nFundQuorumBps = 100;           //!< minimum turnout, of the supply before the proposal
    int nFundThresholdBps = 6000;       //!< yes share of yes + no
    int nFundVetoBps = 5000;            //!< share of the objection window's blocks that vetoes
    int64_t nFundProposalDeposit = 100 * 100000000LL; //!< minimum proposal deposit (to the fund)
    int nFundMaxOpen = 32;              //!< proposals voting, in objection or payable at one time
    uint8_t nFundElectorate = 2;        //!< FundElectorate: 2 = coin age + miner veto (recommended, owner to confirm)
};
} // namespace Consensus

#endif // RAVEN_CONSENSUS_PARAMS_H
