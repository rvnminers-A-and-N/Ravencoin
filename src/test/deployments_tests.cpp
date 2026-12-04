// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Fork deployments: configured on main net and testnet, not started (doc/deployments.md)

#include "chain.h"
#include "chainparams.h"
#include "consensus/params.h"
#include "rpc/server.h"
#include "test/test_raven.h"
#include "validation.h"
#include "versionbits.h"

#include <boost/test/unit_test.hpp>

#include <univalue.h>

UniValue CallRPC(std::string args);

namespace {

struct Expected {
    std::string name;
    int bit;
    int threshold;
};

// The fork deployments of this branch
const std::vector<Expected> FORKS = {
    {"assets_v2", 14, 1815},
    {"pq_v2", 15, 1814}
};

int Position(const std::string& name)
{
    for (int i = 0; i < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++)
        if (name == VersionBitsDeploymentInfo[i].name)
            return i;
    return -1;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(deployments_tests, TestingSetup)

BOOST_AUTO_TEST_CASE(configured_not_started)
{
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET}) {
        SelectParams(network);
        const Consensus::Params& params = GetParams().GetConsensus();
        for (const Expected& fork : FORKS) {
            const int i = Position(fork.name);
            BOOST_REQUIRE_MESSAGE(i >= 0, fork.name);
            const Consensus::BIP9Deployment& d = params.vDeployments[i];
            BOOST_CHECK_EQUAL(d.bit, fork.bit);
            BOOST_CHECK_EQUAL(d.nStartTime, Consensus::DEPLOYMENT_START_TBD);
            BOOST_CHECK_EQUAL(d.nTimeout, d.nStartTime + Consensus::DEPLOYMENT_WINDOW);
            BOOST_CHECK_EQUAL(Consensus::DEPLOYMENT_WINDOW, 365 * 24 * 60 * 60);
            BOOST_CHECK_EQUAL(d.nOverrideMinerConfirmationWindow, 2016U);
            BOOST_CHECK_EQUAL(d.nOverrideRuleChangeActivationThreshold, (uint32_t)fork.threshold);
            BOOST_CHECK_EQUAL(d.nLockedInPeriods, Consensus::DEPLOYMENT_LOCKED_IN_PERIODS);
            // at least 30 days between lock-in and activation
            BOOST_CHECK_GE((int64_t)d.nLockedInPeriods * d.nOverrideMinerConfirmationWindow * params.nPowTargetSpacing, 30 * 24 * 60 * 60);
        }
        // No two deployments share a bit while they overlap in time
        for (int i = 0; i < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++) {
            for (int j = i + 1; j < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; j++) {
                const Consensus::BIP9Deployment& a = params.vDeployments[i];
                const Consensus::BIP9Deployment& b = params.vDeployments[j];
                if (a.bit != b.bit || a.nStartTime < 0 || b.nStartTime < 0)
                    continue;
                BOOST_CHECK_MESSAGE(a.nTimeout <= b.nStartTime || b.nTimeout <= a.nStartTime,
                                    std::string(VersionBitsDeploymentInfo[i].name) + " and " + VersionBitsDeploymentInfo[j].name);
            }
        }
    }
    // The placeholder is 2100-01-01 00:00:00 UTC
    BOOST_CHECK_EQUAL(Consensus::DEPLOYMENT_START_TBD, 4102444800LL);
    SelectParams(CBaseChainParams::REGTEST);
}

BOOST_AUTO_TEST_CASE(devnet_always_active)
{
    // Devnet: every fork deployment is active from the first block
    const auto devnet = CreateChainParams(CBaseChainParams::DEVNET);
    for (const Expected& fork : FORKS) {
        const int i = Position(fork.name);
        BOOST_CHECK_EQUAL(devnet->GetConsensus().vDeployments[i].bit, fork.bit);
        BOOST_CHECK_EQUAL(devnet->GetConsensus().vDeployments[i].nStartTime, Consensus::BIP9Deployment::ALWAYS_ACTIVE);
    }
}

BOOST_AUTO_TEST_CASE(getblockchaininfo_shows_them)
{
    SelectParams(CBaseChainParams::MAIN);
    {
        LOCK(cs_main);
        versionbitscache.Clear();
    }
    UniValue info;
    BOOST_CHECK_NO_THROW(info = CallRPC("getblockchaininfo"));
    SelectParams(CBaseChainParams::REGTEST);
    {
        LOCK(cs_main);
        versionbitscache.Clear();
    }
    const UniValue& forks = find_value(info.get_obj(), "bip9_softforks");
    for (const Expected& fork : FORKS) {
        const UniValue& d = find_value(forks.get_obj(), fork.name);
        BOOST_REQUIRE_MESSAGE(d.isObject(), fork.name);
        BOOST_CHECK_EQUAL(find_value(d.get_obj(), "status").get_str(), "defined");
        BOOST_CHECK_EQUAL(find_value(d.get_obj(), "startTime").get_int64(), Consensus::DEPLOYMENT_START_TBD);
        BOOST_CHECK_EQUAL(find_value(d.get_obj(), "timeout").get_int64(), Consensus::DEPLOYMENT_START_TBD + Consensus::DEPLOYMENT_WINDOW);
    }
}

BOOST_AUTO_TEST_SUITE_END()
