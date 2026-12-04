// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "arith_uint256.h"
#include "base58.h"
#include "chain.h"
#include "chainparams.h"
#include "chainparamsbase.h"
#include "fs.h"
#include "hash.h"
#include "key.h"
#include "pow.h"
#include "random.h"
#include "streams.h"
#include "util.h"
#include "validation.h"
#include "version.h"
#include "versionbits.h"
#include "test/test_raven.h"

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>

namespace
{

const std::vector<std::string> OTHER_CHAINS = {"main", "test", "regtest"};

const std::vector<CChainParams::Base58Type> BASE58_TYPES = {
    CChainParams::PUBKEY_ADDRESS, CChainParams::SCRIPT_ADDRESS, CChainParams::SECRET_KEY,
    CChainParams::EXT_PUBLIC_KEY, CChainParams::EXT_SECRET_KEY};

/** What a network is known by, written out so that a change to any of them is noticed. */
struct Identifiers {
    const char *name;
    unsigned char magic[4];
    int port;
    int rpcPort;
    std::vector<std::vector<unsigned char>> base58; // in the order of BASE58_TYPES
};

// This chain
const std::vector<Identifiers> RAVENCOIN = {
    {"main", {'R', 'A', 'V', 'N'}, 8767, 8766, {{60}, {122}, {128}, {0x04, 0x88, 0xB2, 0x1E}, {0x04, 0x88, 0xAD, 0xE4}}},
    {"test", {'R', 'V', 'N', 'T'}, 18770, 18766, {{111}, {196}, {239}, {0x04, 0x35, 0x87, 0xCF}, {0x04, 0x35, 0x83, 0x94}}},
    {"regtest", {'C', 'R', 'O', 'W'}, 18444, 18443, {{111}, {196}, {239}, {0x04, 0x35, 0x87, 0xCF}, {0x04, 0x35, 0x83, 0x94}}},
    {"devnet", {'R', 'V', 'N', 'D'}, 28767, 28766, {{90}, {125}, {226}, {0x04, 0x08, 0x01, 0x35}, {0x04, 0x07, 0xFC, 0xF9}}},
};

// Evrmore, which shares the code and the tools
const std::vector<Identifiers> EVRMORE = {
    {"main", {'E', 'V', 'R', 'M'}, 8820, 8819, {{33}, {92}, {128}, {0x04, 0x88, 0xB2, 0x1E}, {0x04, 0x88, 0xAD, 0xE4}}},
    {"test", {'E', 'V', 'R', 'T'}, 18820, 18819, {{111}, {196}, {239}, {0x04, 0x35, 0x87, 0xCF}, {0x04, 0x35, 0x83, 0x94}}},
    {"regtest", {0xfa, 0xbf, 0xb5, 0xda}, 18444, 18443, {{111}, {196}, {239}, {0x04, 0x35, 0x87, 0xCF}, {0x04, 0x35, 0x83, 0x94}}},
    {"devnet", {'E', 'V', 'R', 'D'}, 28820, 28819, {{132}, {135}, {232}, {0x03, 0x0E, 0x82, 0x45}, {0x03, 0x0E, 0x7E, 0x0A}}},
};

void CheckNoCollision(const Identifiers &a, const Identifiers &b)
{
    BOOST_CHECK_MESSAGE(memcmp(a.magic, b.magic, 4) != 0, "magic " << a.name << " " << b.name);
    const std::set<int> ports = {a.port, a.rpcPort, b.port, b.rpcPort};
    BOOST_CHECK_MESSAGE(ports.size() == 4, "ports " << a.name << " " << b.name);
    for (const auto &x : a.base58) {
        for (const auto &y : b.base58) {
            BOOST_CHECK_MESSAGE(x != y, "base58 prefix " << a.name << " " << b.name);
        }
    }
}

CBlockHeader TestHeader(uint32_t nTime)
{
    CBlockHeader header;
    header.nVersion = 0x30000000;
    header.hashPrevBlock = uint256S("0x1111111111111111111111111111111111111111111111111111111111111111");
    header.hashMerkleRoot = uint256S("0x2222222222222222222222222222222222222222222222222222222222222222");
    header.nTime = nTime;
    header.nBits = 0x1f00ffff;
    header.nNonce = 0x33333333;
    header.nHeight = 7;
    header.nNonce64 = 0x4444444444444444;
    header.mix_hash = uint256S("0x5555555555555555555555555555555555555555555555555555555555555555");
    return header;
}

const std::vector<uint32_t> TEST_TIMES = {0, 1524179366, 1567533600, 1569945600, 1588788000, 1795996800, 0xfffffffe, 0xffffffff};

/** A chain of block indexes to ask the difficulty rule about */
class FakeChain
{
private:
    std::vector<std::unique_ptr<CBlockIndex>> blocks;

public:
    explicit FakeChain(uint32_t nTime)
    {
        std::unique_ptr<CBlockIndex> genesis(new CBlockIndex());
        genesis->nHeight = 0;
        genesis->nTime = nTime;
        genesis->nBits = GetParams().GenesisBlock().nBits;
        blocks.push_back(std::move(genesis));
    }

    const CBlockIndex *Tip() const { return blocks.back().get(); }

    arith_uint256 NextTarget(int64_t nSpacing) const
    {
        CBlockHeader header;
        header.nTime = Tip()->nTime + nSpacing;
        bool fNegative, fOverflow;
        arith_uint256 target;
        target.SetCompact(GetNextWorkRequired(Tip(), &header, GetParams().GetConsensus()), &fNegative, &fOverflow);
        BOOST_CHECK(!fNegative && !fOverflow && target > 0);
        return target;
    }

    void Add(int64_t nSpacing)
    {
        std::unique_ptr<CBlockIndex> block(new CBlockIndex());
        block->nBits = NextTarget(nSpacing).GetCompact();
        block->pprev = blocks.back().get();
        block->nHeight = block->pprev->nHeight + 1;
        block->nTime = block->pprev->nTime + nSpacing;
        blocks.push_back(std::move(block));
    }
};

bool IsSecret(const std::string &str)
{
    CRavenSecret secret;
    return secret.SetString(str);
}

/**
 * Blocks found at a given hash rate. The time to a block is drawn from the
 * targets of the difficulty rule itself, which change while the block is late.
 */
class Simulation
{
private:
    FastRandomContext rng;
    FakeChain chain;
    double now; // seconds since the genesis block

    int64_t Gap(double time) const { return (int64_t) (genesisTime + time) - chain.Tip()->nTime; }
    uint32_t genesisTime;

public:
    Simulation() : rng(true), chain(GetParams().GenesisBlock().nTime), now(0), genesisTime(GetParams().GenesisBlock().nTime) {}

    /** Seconds each of the blocks took */
    std::vector<double> Mine(int count, double hashesPerSecond)
    {
        std::vector<double> spacings;
        const int64_t nDelay = GetParams().GetConsensus().nPowEasingDelay;
        const int64_t nStep = GetParams().GetConsensus().nPowTargetSpacing;
        const double start = chain.Tip()->nTime - genesisTime;
        double last = now > start ? now : start;
        for (int i = 0; i < count; i++) {
            // Exponential work, done at the rate the target of the moment allows
            double work = -std::log((rng.rand32() + 0.5) / 4294967296.0);
            double time = last;
            while (true) {
                const int64_t nGap = Gap(time);
                const arith_uint256 target = chain.NextTarget(nGap);
                const double rate = hashesPerSecond * std::ldexp(target.getdouble(), -256);
                // The target holds until the block is late by one more step
                const int64_t nUntil = nGap <= nDelay ? nDelay + 1 : nDelay + 1 + ((nGap - nDelay - 1) / nStep + 1) * nStep;
                const double end = (double) chain.Tip()->nTime + nUntil - genesisTime;
                if (target >= GetLimit() || time + work / rate < end) {
                    time += work / rate;
                    break;
                }
                work -= rate * (end - time);
                time = end;
            }
            chain.Add(Gap(time));
            spacings.push_back(time - last);
            last = time;
        }
        now = last;
        return spacings;
    }

    void Rest(double seconds) { now += seconds; }

    static arith_uint256 GetLimit()
    {
        arith_uint256 limit;
        return limit.SetCompact(UintToArith256(GetParams().GetConsensus().powLimit).GetCompact());
    }
};

double Sum(const std::vector<double> &values, size_t from, size_t to)
{
    double sum = 0;
    for (size_t i = from; i < to; i++) {
        sum += values[i];
    }
    return sum;
}

/** Number of blocks before the first 20 whose mean is above 30 seconds */
size_t FastBlocks(const std::vector<double> &spacings)
{
    size_t i = 0;
    while (i + 20 <= spacings.size() && Sum(spacings, i, i + 20) < 20 * 30) {
        i++;
    }
    return i;
}

arith_uint256 Limit()
{
    arith_uint256 limit;
    return limit.SetCompact(UintToArith256(GetParams().GetConsensus().powLimit).GetCompact());
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(devnet_tests, BasicTestingSetup)

    BOOST_AUTO_TEST_CASE(devnet_parameters_test)
    {
        const auto params = CreateChainParams(CBaseChainParams::DEVNET);
        const Consensus::Params &consensus = params->GetConsensus();

        BOOST_CHECK_EQUAL(params->NetworkIDString(), "devnet");
        BOOST_CHECK(consensus.powAlgo == Consensus::PowAlgo::SHA256D);
        BOOST_CHECK(!params->MineBlocksOnDemand());
        BOOST_CHECK(!params->MiningRequiresPeers());
        BOOST_CHECK(!params->RequireStandard());
        BOOST_CHECK(params->DNSSeeds().empty());
        BOOST_CHECK(params->FixedSeeds().empty());
        BOOST_CHECK(params->Checkpoints().mapCheckpoints.empty());
        BOOST_CHECK(consensus.nMinimumChainWork.IsNull());
        BOOST_CHECK(consensus.defaultAssumeValid.IsNull());
        BOOST_CHECK(consensus.nBIP34Enabled && consensus.nBIP65Enabled && consensus.nBIP66Enabled);
        BOOST_CHECK(consensus.nSegwitEnabled && consensus.nCSVEnabled);
        BOOST_CHECK_EQUAL(params->DefaultMaxTipAge(), 30 * 24 * 60 * 60);

        // Amounts and the spacing are those of the main network
        const auto main = CreateChainParams(CBaseChainParams::MAIN);
        BOOST_CHECK_EQUAL(consensus.nPowTargetSpacing, main->GetConsensus().nPowTargetSpacing);
        BOOST_CHECK_EQUAL(consensus.nSubsidyHalvingInterval, main->GetConsensus().nSubsidyHalvingInterval);
        BOOST_CHECK_EQUAL(params->IssueAssetBurnAmount(), main->IssueAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->ReissueAssetBurnAmount(), main->ReissueAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->IssueSubAssetBurnAmount(), main->IssueSubAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->IssueUniqueAssetBurnAmount(), main->IssueUniqueAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->IssueMsgChannelAssetBurnAmount(), main->IssueMsgChannelAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->IssueQualifierAssetBurnAmount(), main->IssueQualifierAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->IssueSubQualifierAssetBurnAmount(), main->IssueSubQualifierAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->IssueRestrictedAssetBurnAmount(), main->IssueRestrictedAssetBurnAmount());
        BOOST_CHECK_EQUAL(params->AddNullQualifierTagBurnAmount(), main->AddNullQualifierTagBurnAmount());
        BOOST_CHECK_EQUAL(params->MaxReorganizationDepth(), main->MaxReorganizationDepth());
    }

    BOOST_AUTO_TEST_CASE(other_networks_unchanged_test)
    {
        for (const std::string &chain : OTHER_CHAINS) {
            const auto params = CreateChainParams(chain);
            const Consensus::Params &consensus = params->GetConsensus();
            BOOST_CHECK(consensus.powAlgo == Consensus::PowAlgo::RVN_STANDARD);
            BOOST_CHECK_EQUAL(consensus.nDGWPastBlocks, 180);
            BOOST_CHECK_EQUAL(consensus.nPowEasingDelay, 0);
            BOOST_CHECK_EQUAL(params->DefaultMaxTipAge(), DEFAULT_MAX_TIP_AGE);
            for (int i = 0; i < (int) Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++) {
                // pq_v2 is not scheduled on main net and testnet (NEVER_ACTIVE, docs/proposals/pq-outputs.md)
                if (i == Consensus::DEPLOYMENT_PQ_V2 && chain != "regtest") {
                    BOOST_CHECK_EQUAL(consensus.vDeployments[i].nStartTime, Consensus::BIP9Deployment::NEVER_ACTIVE);
                    continue;
                }
                BOOST_CHECK(consensus.vDeployments[i].nStartTime >= 0);
            }
        }

        const auto main = CreateChainParams(CBaseChainParams::MAIN);
        BOOST_CHECK(main->GetConsensus().hashGenesisBlock == uint256S("0000006b444bc2f2ffe627be9d9e7e7a0730000870ef6eb6da46c8eae389df90"));
        BOOST_CHECK(main->GenesisBlock().hashMerkleRoot == uint256S("28ff00a867739a352523808d301f504bc4547699398d70faf2266a8bae5f3516"));
        const auto test = CreateChainParams(CBaseChainParams::TESTNET);
        BOOST_CHECK(test->GetConsensus().hashGenesisBlock == uint256S("000000ecfc5e6324a079542221d00e10362bdc894d56500c414060eea8a3ad5a"));
        BOOST_CHECK(test->GenesisBlock().hashMerkleRoot == uint256S("28ff00a867739a352523808d301f504bc4547699398d70faf2266a8bae5f3516"));
        const auto regtest = CreateChainParams(CBaseChainParams::REGTEST);
        BOOST_CHECK(regtest->GetConsensus().hashGenesisBlock == uint256S("0b2c703dc93bb63a36c4e33b85be4855ddbca2ac951a7a0a29b8de0408200a3c"));
        BOOST_CHECK(regtest->GenesisBlock().hashMerkleRoot == uint256S("28ff00a867739a352523808d301f504bc4547699398d70faf2266a8bae5f3516"));

        // With the network selected, the header hashes to the same
        for (const std::string &chain : OTHER_CHAINS) {
            SelectParams(chain);
            BOOST_CHECK(networkPowAlgo == Consensus::PowAlgo::RVN_STANDARD);
            uint256 mix_hash;
            BOOST_CHECK(GetParams().GenesisBlock().GetHash() == GetParams().GetConsensus().hashGenesisBlock);
            BOOST_CHECK(GetParams().GenesisBlock().GetHashFull(mix_hash) == GetParams().GetConsensus().hashGenesisBlock);
        }
    }

    BOOST_AUTO_TEST_CASE(devnet_identifiers_test)
    {
        // The table says what the code says
        std::set<std::string> datadirs;
        std::set<uint256> genesis, merkle;
        for (const Identifiers &network : RAVENCOIN) {
            const auto params = CreateChainParams(network.name);
            const auto base = CreateBaseChainParams(network.name);
            BOOST_CHECK(memcmp(params->MessageStart(), network.magic, 4) == 0);
            BOOST_CHECK_EQUAL(params->GetDefaultPort(), network.port);
            BOOST_CHECK_EQUAL(base->RPCPort(), network.rpcPort);
            for (size_t i = 0; i < BASE58_TYPES.size(); i++) {
                BOOST_CHECK(params->Base58Prefix(BASE58_TYPES[i]) == network.base58[i]);
            }
            datadirs.insert(base->DataDir());
            genesis.insert(params->GetConsensus().hashGenesisBlock);
            merkle.insert(params->GenesisBlock().hashMerkleRoot);
        }
        BOOST_CHECK_EQUAL(datadirs.size(), 4U);
        BOOST_CHECK_EQUAL(genesis.size(), 4U);
        BOOST_CHECK_EQUAL(merkle.size(), 2U); // main, test and regtest share theirs

        // Neither devnet shares anything with a network of either chain
        for (const Identifiers &devnet : {RAVENCOIN.back(), EVRMORE.back()}) {
            for (const auto &chain : {RAVENCOIN, EVRMORE}) {
                for (const Identifiers &other : chain) {
                    if (memcmp(devnet.magic, other.magic, 4) != 0) {
                        CheckNoCollision(devnet, other);
                    }
                }
            }
        }
        CheckNoCollision(RAVENCOIN.back(), EVRMORE.back());
        for (const Identifiers &devnet : {RAVENCOIN.back(), EVRMORE.back()}) {
            BOOST_CHECK_EQUAL(std::set<std::vector<unsigned char>>(devnet.base58.begin(), devnet.base58.end()).size(), 5U);
            BOOST_CHECK(devnet.port != devnet.rpcPort);
        }
    }

    BOOST_AUTO_TEST_CASE(devnet_addresses_test)
    {
        const auto devnet = CreateChainParams(CBaseChainParams::DEVNET);
        CKey key;
        key.MakeNewKey(true);
        CExtKey extKey;
        const unsigned char seed[32] = {1};
        extKey.SetSeed(seed, sizeof(seed));

        SelectParams(CBaseChainParams::DEVNET);
        const std::string keyAddress = EncodeDestination(key.GetPubKey().GetID());
        const std::string scriptAddress = EncodeDestination(CScriptID(CScript() << OP_TRUE));
        const std::string secret = CRavenSecret(key).ToString();
        const std::string extSecret = CRavenExtKey(extKey).ToString();
        const std::string extPublic = CRavenExtPubKey(extKey.Neuter()).ToString();
        BOOST_CHECK_EQUAL(keyAddress[0], 'd');
        BOOST_CHECK_EQUAL(scriptAddress[0], 's');
        BOOST_CHECK_EQUAL(secret[0], 'a');
        BOOST_CHECK_EQUAL(extSecret.substr(0, 4), "rdrv");
        BOOST_CHECK_EQUAL(extPublic.substr(0, 4), "rdub");
        BOOST_CHECK(IsValidDestinationString(keyAddress));
        BOOST_CHECK(IsValidDestinationString(scriptAddress));
        BOOST_CHECK(IsSecret(secret));

        for (const std::string &chain : OTHER_CHAINS) {
            SelectParams(chain);
            BOOST_CHECK(!IsValidDestinationString(keyAddress));
            BOOST_CHECK(!IsValidDestinationString(scriptAddress));
            BOOST_CHECK(!IsSecret(secret));
            BOOST_CHECK(!IsValidDestinationString(EncodeDestination(key.GetPubKey().GetID()), *devnet));
            BOOST_CHECK(!IsValidDestinationString(EncodeDestination(CScriptID(CScript() << OP_TRUE)), *devnet));
            const std::string otherSecret = CRavenSecret(key).ToString();
            SelectParams(CBaseChainParams::DEVNET);
            BOOST_CHECK(!IsSecret(otherSecret));
        }

        const std::vector<std::string> burn = {
            devnet->IssueAssetBurnAddress(), devnet->ReissueAssetBurnAddress(), devnet->IssueSubAssetBurnAddress(),
            devnet->IssueUniqueAssetBurnAddress(), devnet->IssueMsgChannelAssetBurnAddress(),
            devnet->IssueQualifierAssetBurnAddress(), devnet->IssueSubQualifierAssetBurnAddress(),
            devnet->IssueRestrictedAssetBurnAddress(), devnet->AddNullQualifierTagBurnAddress(), devnet->GlobalBurnAddress()};
        std::set<std::string> distinct;
        for (const std::string &address : burn) {
            BOOST_CHECK_MESSAGE(IsValidDestinationString(address, *devnet), address);
            BOOST_CHECK(devnet->IsBurnAddress(address));
            distinct.insert(address);
        }
        BOOST_CHECK_EQUAL(distinct.size(), burn.size());
    }

    BOOST_AUTO_TEST_CASE(devnet_genesis_test)
    {
        SelectParams(CBaseChainParams::DEVNET);
        const CBlock &genesis = GetParams().GenesisBlock();
        const Consensus::Params &consensus = GetParams().GetConsensus();
        BOOST_CHECK(genesis.GetHash() == consensus.hashGenesisBlock);
        uint256 mix_hash;
        BOOST_CHECK(genesis.GetHashFull(mix_hash) == consensus.hashGenesisBlock);
        BOOST_CHECK(mix_hash.IsNull());
        BOOST_CHECK_EQUAL(genesis.nBits, UintToArith256(consensus.powLimit).GetCompact());
        BOOST_CHECK(CheckProofOfWork(consensus.hashGenesisBlock, genesis.nBits, consensus));
        // A header of the devnet may not have a version lower than this
        BOOST_CHECK(genesis.nVersion >= VERSIONBITS_TOP_BITS_ASSETS);
    }

    BOOST_AUTO_TEST_CASE(devnet_header_test)
    {
        SelectParams(CBaseChainParams::DEVNET);
        for (uint32_t nTime : TEST_TIMES) {
            const CBlockHeader header = TestHeader(nTime);
            CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
            ss << header;
            BOOST_CHECK_EQUAL(ss.size(), 80U);
            BOOST_CHECK(header.GetHash() == Hash(ss.begin(), ss.end()));
            uint256 mix_hash;
            BOOST_CHECK(header.GetHashFull(mix_hash) == header.GetHash());

            CBlockHeader read;
            ss >> read;
            BOOST_CHECK(ss.empty());
            BOOST_CHECK(read.GetHash() == header.GetHash());
            BOOST_CHECK_EQUAL(read.nNonce, header.nNonce);

            // What the block index keeps gives the same hash
            CBlockIndex index(header);
            const uint256 hash = header.GetHash();
            index.phashBlock = &hash;
            CDiskBlockIndex disk(&index);
            disk.hashPrev = header.hashPrevBlock;
            CDataStream ssDisk(SER_DISK, CLIENT_VERSION);
            ssDisk << disk;
            CDiskBlockIndex diskRead;
            ssDisk >> diskRead;
            BOOST_CHECK(ssDisk.empty());
            BOOST_CHECK(diskRead.GetBlockHash() == hash);
        }

        // Back on another network, the header is chosen by the time again
        SelectParams(CBaseChainParams::MAIN);
        for (uint32_t nTime : TEST_TIMES) {
            CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
            ss << TestHeader(nTime);
            BOOST_CHECK_EQUAL(ss.size(), nTime < 1588788000 ? 80U : 120U);
        }

        // Creating the parameters, as the help text does, must not change the selected network
        CreateChainParams(CBaseChainParams::DEVNET);
        BOOST_CHECK(networkPowAlgo == Consensus::PowAlgo::RVN_STANDARD);
        BOOST_CHECK_EQUAL(nKAWPOWActivationTime, 1588788000U);
        SelectParams(CBaseChainParams::DEVNET);
        CreateChainParams(CBaseChainParams::MAIN);
        BOOST_CHECK(networkPowAlgo == Consensus::PowAlgo::SHA256D);
        BOOST_CHECK(GetParams().GenesisBlock().GetHash() == GetParams().GetConsensus().hashGenesisBlock);
    }

    BOOST_AUTO_TEST_CASE(devnet_deployments_test)
    {
        SelectParams(CBaseChainParams::DEVNET);
        const Consensus::Params &consensus = GetParams().GetConsensus();
        VersionBitsCache cache;
        FakeChain chain(GetParams().GenesisBlock().nTime);
        std::set<int> bits;
        for (int i = 0; i < (int) Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++) {
            const Consensus::DeploymentPos pos = (Consensus::DeploymentPos) i;
            BOOST_CHECK(VersionBitsState(nullptr, consensus, pos, cache) == THRESHOLD_ACTIVE);
            BOOST_CHECK(VersionBitsState(chain.Tip(), consensus, pos, cache) == THRESHOLD_ACTIVE);
            BOOST_CHECK_EQUAL(VersionBitsStateSinceHeight(nullptr, consensus, pos, cache), 0);
            BOOST_CHECK_EQUAL(VersionBitsStateSinceHeight(chain.Tip(), consensus, pos, cache), 0);
            bits.insert(consensus.vDeployments[i].bit);
        }
        BOOST_CHECK_EQUAL(bits.size(), (size_t) Consensus::MAX_VERSION_BITS_DEPLOYMENTS);
    }

    BOOST_AUTO_TEST_CASE(devnet_difficulty_test)
    {
        SelectParams(CBaseChainParams::DEVNET);
        const arith_uint256 limit = Limit();
        FakeChain chain(GetParams().GenesisBlock().nTime);

        // The first blocks have the lowest difficulty, at any pace
        for (int i = 0; i < 24; i++) {
            BOOST_CHECK(chain.NextTarget(1) == limit);
            BOOST_CHECK(chain.NextTarget(7 * 24 * 60 * 60) == limit);
            chain.Add(1);
        }

        // A block a second: the difficulty goes up
        for (int i = 0; i < 100; i++) {
            chain.Add(1);
        }
        BOOST_CHECK(chain.NextTarget(1) < limit / 100);

        // A block a minute and a bit (the average counts 23 spacings for 24 blocks):
        // the difficulty settles
        for (int i = 0; i < 200; i++) {
            chain.Add(60);
        }
        const arith_uint256 settled = chain.NextTarget(60);
        BOOST_CHECK(settled < limit / 100);
        for (int i = 0; i < 10; i++) {
            chain.Add(i % 2 ? 62 : 63);
        }
        const arith_uint256 later = chain.NextTarget(60);
        BOOST_CHECK(later < settled * 2 && later > settled / 2);

        // Up to the delay the target does not depend on the time of the block
        BOOST_CHECK(chain.NextTarget(-60) == later);
        BOOST_CHECK(chain.NextTarget(0) == later);
        BOOST_CHECK(chain.NextTarget(300) == later);
        // Then it doubles with each minute (the compact form drops low bits)
        for (int minute = 0; minute < 5; minute++) {
            arith_uint256 expected = later;
            expected <<= (minute + 1);
            expected.SetCompact(expected.GetCompact());
            BOOST_CHECK(chain.NextTarget(300 + 60 * minute + 1) >= expected - (expected >> 12));
            BOOST_CHECK(chain.NextTarget(300 + 60 * minute + 1) <= expected + (expected >> 12));
            BOOST_CHECK(chain.NextTarget(300 + 60 * minute + 60) == chain.NextTarget(300 + 60 * minute + 1));
        }
        // and it is never above the limit, however late the block is
        BOOST_CHECK(chain.NextTarget(60 * 60) == limit);
        BOOST_CHECK(chain.NextTarget(365 * 24 * 60 * 60) == limit);

        // After a pause of a day the next blocks are easy, and the chain owes no blocks for the time missed
        chain.Add(24 * 60 * 60);
        BOOST_CHECK(chain.NextTarget(60) > limit / 16);
        for (int i = 0; i < 200; i++) {
            chain.Add(1);
        }
        BOOST_CHECK(chain.NextTarget(1) < limit / 100);
    }

    BOOST_AUTO_TEST_CASE(devnet_difficulty_simulation_test)
    {
        // The figures of docs/devnet.md, with some room
        SelectParams(CBaseChainParams::DEVNET);

        // A steady hash rate gives a block a minute, with few late ones
        for (double rate : {1e6, 1e9, 1e12}) {
            Simulation simulation;
            simulation.Mine(400, rate);
            const std::vector<double> spacings = simulation.Mine(2000, rate);
            const double mean = Sum(spacings, 0, 2000) / 2000;
            BOOST_CHECK_MESSAGE(mean > 57 && mean < 67, rate << " " << mean);
            const auto late = std::count_if(spacings.begin(), spacings.end(), [](double s) { return s > 300; });
            BOOST_CHECK_MESSAGE(late < 2000 / 40, rate << " " << late);
            BOOST_CHECK(*std::max_element(spacings.begin(), spacings.end()) < 10 * 60);
        }

        // A new chain: the first coinbase is mature soon
        {
            Simulation simulation;
            BOOST_CHECK(Sum(simulation.Mine(101, 1e6), 0, 101) < 20 * 60);
        }

        // The hash rate falls by a thousand, a million, a billion
        for (int fall : {3, 6, 9}) {
            std::vector<double> tens;
            for (int run = 0; run < 8; run++) {
                Simulation simulation;
                // other random numbers for each run
                simulation.Mine(run, 1e6);
                simulation.Mine(400, 1e6 * std::pow(10, fall));
                const std::vector<double> spacings = simulation.Mine(160, 1e6);
                BOOST_CHECK_MESSAGE(spacings[0] < 60 * (10 + 10 * fall / 3 + 5), fall << " " << spacings[0]);
                const double mean = Sum(spacings, 60, 160) / 100;
                BOOST_CHECK_MESSAGE(mean > 40 && mean < 85, fall << " " << mean);
                tens.push_back(Sum(spacings, 0, 10));
            }
            std::sort(tens.begin(), tens.end());
            BOOST_CHECK_MESSAGE(tens[4] < 75 * 60, fall << " " << tens[4]);
            BOOST_CHECK_MESSAGE(tens.back() < 100 * 60, fall << " " << tens.back());
        }

        // It rises: the fast blocks are few and soon over
        for (int rise : {3, 6}) {
            Simulation simulation;
            simulation.Mine(400, 1e6);
            const std::vector<double> spacings = simulation.Mine(500, 1e6 * std::pow(10, rise));
            const size_t fast = FastBlocks(spacings);
            BOOST_CHECK_MESSAGE(fast > 20 && fast < (rise == 3 ? 130U : 260U), rise << " " << fast);
            BOOST_CHECK(Sum(spacings, 0, fast) < 10 * 60);
        }

        // After two days of rest the chain goes on at once and is back at its pace soon
        {
            Simulation simulation;
            simulation.Mine(400, 1e6);
            simulation.Rest(2 * 24 * 60 * 60);
            const std::vector<double> spacings = simulation.Mine(400, 1e6);
            BOOST_CHECK(spacings[0] < 5);
            BOOST_CHECK_MESSAGE(FastBlocks(spacings) < 150, FastBlocks(spacings));
            BOOST_CHECK(Sum(spacings, 0, FastBlocks(spacings)) < 10 * 60);
        }
    }

    BOOST_AUTO_TEST_CASE(difficulty_of_other_networks_test)
    {
        // The rule is unchanged: 180 blocks, and the time of the block does not count
        SelectParams(CBaseChainParams::TESTNET);
        FakeChain chain(GetParams().GenesisBlock().nTime);
        for (int i = 0; i < 180; i++) {
            BOOST_CHECK(chain.NextTarget(60) == Limit());
            chain.Add(60);
        }
        for (int i = 0; i < 20; i++) {
            chain.Add(10);
        }
        const arith_uint256 target = chain.NextTarget(60);
        BOOST_CHECK(target < Limit());
        BOOST_CHECK(chain.NextTarget(7 * 24 * 60 * 60) == target);
    }

    BOOST_AUTO_TEST_CASE(devnet_chain_name_test)
    {
        const auto set = [](bool test, bool reg, bool dev) {
            gArgs.ForceSetArg("-testnet", test ? "1" : "0");
            gArgs.ForceSetArg("-regtest", reg ? "1" : "0");
            gArgs.ForceSetArg("-devnet", dev ? "1" : "0");
        };
        set(false, false, true);
        BOOST_CHECK_EQUAL(ChainNameFromCommandLine(), "devnet");
        set(true, false, true);
        BOOST_CHECK_THROW(ChainNameFromCommandLine(), std::runtime_error);
        set(false, true, true);
        BOOST_CHECK_THROW(ChainNameFromCommandLine(), std::runtime_error);
        set(true, true, false);
        BOOST_CHECK_THROW(ChainNameFromCommandLine(), std::runtime_error);
        set(true, false, false);
        BOOST_CHECK_EQUAL(ChainNameFromCommandLine(), "test");
        set(false, true, false);
        BOOST_CHECK_EQUAL(ChainNameFromCommandLine(), "regtest");
        set(false, false, false);
        BOOST_CHECK_EQUAL(ChainNameFromCommandLine(), "main");
    }

    BOOST_AUTO_TEST_CASE(devnet_config_section_test)
    {
        const fs::path path = fs::temp_directory_path() / strprintf("test_devnet_%lu_%i.conf", (unsigned long) GetTime(), (int) (InsecureRandRange(100000)));
        const auto write = [&path](const std::string &head) {
            fs::ofstream file(path);
            file << head << "rpcport=1\nport=2\naddnode=a\n[devnet]\nrpcport=3\naddnode=b\nnolisten=1\n[regtest]\nport=4\n";
        };

        write("devnet=1\n");
        ArgsManager args;
        args.ReadConfigFile(path.string());
        BOOST_CHECK_EQUAL(args.GetArg("-rpcport", ""), "3");
        BOOST_CHECK_EQUAL(args.GetArg("-port", ""), "2");
        BOOST_CHECK(!args.GetBoolArg("-listen", true));
        const std::vector<std::string> expected = {"b", "a"};
        BOOST_CHECK(args.GetArgs("-addnode") == expected);

        // The command line comes first
        ArgsManager command;
        command.ForceSetArg("-rpcport", "5");
        command.ReadConfigFile(path.string());
        BOOST_CHECK_EQUAL(command.GetArg("-rpcport", ""), "5");

        // and it can choose the network
        ArgsManager other;
        other.ForceSetArg("-devnet", "0");
        other.ReadConfigFile(path.string());
        BOOST_CHECK_EQUAL(other.GetArg("-rpcport", ""), "1");

        // On other networks the section is not used
        for (const std::string &head : {"", "testnet=1\n", "nodevnet=1\n"}) {
            write(head);
            ArgsManager off;
            off.ReadConfigFile(path.string());
            BOOST_CHECK_EQUAL(off.GetArg("-rpcport", ""), "1");
            BOOST_CHECK(off.GetBoolArg("-listen", true));
            BOOST_CHECK_EQUAL(off.GetArgs("-addnode").size(), 1U);
        }
        ArgsManager on;
        on.ForceSetArg("-devnet", "1");
        on.ReadConfigFile(path.string());
        BOOST_CHECK_EQUAL(on.GetArg("-rpcport", ""), "3");

        fs::remove(path);
    }

BOOST_AUTO_TEST_SUITE_END()
