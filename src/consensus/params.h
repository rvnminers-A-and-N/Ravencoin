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

/**
 * Proof of work of a network. One value holds for the whole chain, from the
 * genesis block on: it is fixed by the chain parameters, never by an option
 * and never by a block time.
 */
enum class PowAlgo
{
    RVN_STANDARD, //!< X16R, X16RV2, then KAWPOW, by block time (main, test, regtest)
    SHA256D,      //!< SHA256d of the 80 byte header (devnet)
};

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
    DEPLOYMENT_PQ_V2,               // Post-quantum outputs, witness version 2 (docs/proposals/pq-outputs.md); not scheduled on main net or testnet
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

    /**
     * Special value for nStartTime: the deployment is active from the genesis
     * block on, without signalling. Only devnet uses it.
     */
    static constexpr int64_t ALWAYS_ACTIVE = -1;
    /**
     * Special value for nStartTime: the deployment is never signalled and stays DEFINED, then FAILED
     * at its timeout. No deployment uses it now (pq_v2 is configured with DEPLOYMENT_START_TBD below).
     */
    static constexpr int64_t NEVER_ACTIVE = -2;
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
    PowAlgo powAlgo = PowAlgo::RVN_STANDARD;
    uint256 powLimit;
    uint256 kawpowLimit;
    bool fPowAllowMinDifficultyBlocks;
    bool fPowNoRetargeting;
    int64_t nPowTargetSpacing;
    int64_t nPowTargetTimespan;
    /** Number of blocks DarkGravityWave averages over */
    int64_t nDGWPastBlocks = 180; // ~3hr
    /**
     * If not zero: once a block is this many seconds later than its parent, its
     * target doubles for every further nPowTargetSpacing, up to powLimit.
     */
    int64_t nPowEasingDelay = 0;
    int64_t DifficultyAdjustmentInterval() const { return nPowTargetTimespan / nPowTargetSpacing; }
    uint256 nMinimumChainWork;
    uint256 defaultAssumeValid;
    bool nSegwitEnabled;
    bool nCSVEnabled;
    int nHeightHeaderCheckActivation;
};
} // namespace Consensus

#endif // RAVEN_CONSENSUS_PARAMS_H
