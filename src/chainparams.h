// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2020 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_CHAINPARAMS_H
#define RAVEN_CHAINPARAMS_H

#include "chainparamsbase.h"
#include "consensus/params.h"
#include "primitives/block.h"
#include "protocol.h"

#include <memory>
#include <vector>

struct CDNSSeedData {
    std::string host;
    bool supportsServiceBitsFiltering;
    CDNSSeedData(const std::string &strHost, bool supportsServiceBitsFilteringIn) : host(strHost), supportsServiceBitsFiltering(supportsServiceBitsFilteringIn) {}
};

struct SeedSpec6 {
    uint8_t addr[16];
    uint16_t port;
};

typedef std::map<int, uint256> MapCheckpoints;

struct CCheckpointData {
    MapCheckpoints mapCheckpoints;
};

struct ChainTxData {
    int64_t nTime;
    int64_t nTxCount;
    double dTxRate;
};

/**
 * CChainParams defines various tweakable parameters of a given instance of the
 * Raven system. There are four: the main network on which people trade goods
 * and services, the public test network which gets reset from time to time and
 * a regression test mode which is intended for private networks only. It has
 * minimal difficulty to ensure that blocks can be found instantly. The fourth,
 * devnet, is a network for developers, mined with SHA256d (docs/devnet.md).
 */
class CChainParams
{
public:
    enum Base58Type {
        PUBKEY_ADDRESS,
        SCRIPT_ADDRESS,
        SECRET_KEY,
        EXT_PUBLIC_KEY,
        EXT_SECRET_KEY,
        ASSET_AUTH_ADDRESS, // Pay-to-asset-hash (P2AH) addresses

        MAX_BASE58_TYPES
    };

    const Consensus::Params& GetConsensus() const { return consensus; }
    const CMessageHeader::MessageStartChars& MessageStart() const { return pchMessageStart; }
    int GetDefaultPort() const { return nDefaultPort; }

    bool MiningRequiresPeers() const {return fMiningRequiresPeers; }
    const CBlock& GenesisBlock() const { return genesis; }
    /** Default value for -checkmempool and -checkblockindex argument */
    bool DefaultConsistencyChecks() const { return fDefaultConsistencyChecks; }
    /** Policy: Filter transactions that do not match well-defined patterns */
    bool RequireStandard() const { return fRequireStandard; }
    uint64_t PruneAfterHeight() const { return nPruneAfterHeight; }
    /** Make miner stop after a block is found. In RPC, don't return until nGenProcLimit blocks are generated */
    bool MineBlocksOnDemand() const { return fMineBlocksOnDemand; }
    /** Return the BIP70 network string (main, test or regtest), or devnet */
    std::string NetworkIDString() const { return strNetworkID; }
    const std::vector<CDNSSeedData>& DNSSeeds() const { return vSeeds; }
    const std::vector<unsigned char>& Base58Prefix(Base58Type type) const { return base58Prefixes[type]; }
    int ExtCoinType() const { return nExtCoinType; }
    const std::vector<SeedSpec6>& FixedSeeds() const { return vFixedSeeds; }
    const CCheckpointData& Checkpoints() const { return checkpointData; }
    const ChainTxData& TxData() const { return chainTxData; }
    void UpdateVersionBitsParameters(Consensus::DeploymentPos d, int64_t nStartTime, int64_t nTimeout, uint32_t nLockedInPeriods = 1);
    void UpdateAssetAuthEarlyCoins(bool fEarlyCoins) { consensus.fAssetAuthEarlyCoins = fEarlyCoins; }
    void TurnOffSegwit();
    void TurnOffCSV();
    void TurnOffBIP34();
    void TurnOffBIP65();
    void TurnOffBIP66();
    bool BIP34();
    bool BIP65();
    bool BIP66();
    bool CSVEnabled() const;

    /** RVN Start **/
    const CAmount& IssueAssetBurnAmount() const { return nIssueAssetBurnAmount; }
    const CAmount& ReissueAssetBurnAmount() const { return nReissueAssetBurnAmount; }
    const CAmount& IssueSubAssetBurnAmount() const { return nIssueSubAssetBurnAmount; }
    const CAmount& IssueUniqueAssetBurnAmount() const { return nIssueUniqueAssetBurnAmount; }
    const CAmount& IssueMsgChannelAssetBurnAmount() const { return nIssueMsgChannelAssetBurnAmount; }
    const CAmount& IssueQualifierAssetBurnAmount() const { return nIssueQualifierAssetBurnAmount; }
    const CAmount& IssueSubQualifierAssetBurnAmount() const { return nIssueSubQualifierAssetBurnAmount; }
    const CAmount& IssueRestrictedAssetBurnAmount() const { return nIssueRestrictedAssetBurnAmount; }
    const CAmount& AddNullQualifierTagBurnAmount() const { return nAddNullQualifierTagBurnAmount; }
    // assets_v2: burned to the reissue burn address
    const CAmount& UpdateMetadataBurnAmount() const { return nUpdateMetadataBurnAmount; }
    const CAmount& RemintAssetBurnAmount() const { return nRemintAssetBurnAmount; }

    const std::string& IssueAssetBurnAddress() const { return strIssueAssetBurnAddress; }
    const std::string& ReissueAssetBurnAddress() const { return strReissueAssetBurnAddress; }
    const std::string& IssueSubAssetBurnAddress() const { return strIssueSubAssetBurnAddress; }
    const std::string& IssueUniqueAssetBurnAddress() const { return strIssueUniqueAssetBurnAddress; }
    const std::string& IssueMsgChannelAssetBurnAddress() const { return strIssueMsgChannelAssetBurnAddress; }
    const std::string& IssueQualifierAssetBurnAddress() const { return strIssueQualifierAssetBurnAddress; }
    const std::string& IssueSubQualifierAssetBurnAddress() const { return strIssueSubQualifierAssetBurnAddress; }
    const std::string& IssueRestrictedAssetBurnAddress() const { return strIssueRestrictedAssetBurnAddress; }
    const std::string& AddNullQualifierTagBurnAddress() const { return strAddNullQualifierTagBurnAddress; }
    const std::string& IssueMineableAssetBurnAddress() const { return strIssueMineableAssetBurnAddress; }
    const std::string& GlobalBurnAddress() const { return strGlobalBurnAddress; }
    const std::string& BurnMintAddress() const { return strBurnMintAddress; }
    const std::string& ConsumeAddress() const { return strConsumeAddress; }
    //! assets_v3 RN, RI: grace period of expired uniques, in blocks
    int UniqueGraceBlocks() const { return nUniqueGraceBlocks; }

    //  Indicates whether or not the provided address is a burn address
    bool IsBurnAddress(const std::string & p_address) const
    {
        if (
            p_address == strIssueAssetBurnAddress
            || p_address == strReissueAssetBurnAddress
            || p_address == strIssueSubAssetBurnAddress
            || p_address == strIssueUniqueAssetBurnAddress
            || p_address == strIssueMsgChannelAssetBurnAddress
            || p_address == strIssueQualifierAssetBurnAddress
            || p_address == strIssueSubQualifierAssetBurnAddress
            || p_address == strIssueRestrictedAssetBurnAddress
            || p_address == strAddNullQualifierTagBurnAddress
            || p_address == strIssueMineableAssetBurnAddress
            || p_address == strGlobalBurnAddress
            || p_address == strBurnMintAddress
            || (!strConsumeAddress.empty() && p_address == strConsumeAddress)
        ) {
            return true;
        }

        return false;
    }

    unsigned int DGWActivationBlock() const { return nDGWActivationBlock; }
    unsigned int MessagingActivationBlock() const { return nMessagingActivationBlock; }
    unsigned int RestrictedActivationBlock() const { return nRestrictedActivationBlock; }

    int MaxReorganizationDepth() const { return nMaxReorganizationDepth; }
    int MinReorganizationPeers() const { return nMinReorganizationPeers; }
    int MinReorganizationAge() const { return nMinReorganizationAge; }

    int GetAssetActivationHeight() const { return nAssetActivationHeight; }

    /** Default value for -maxtipage */
    int64_t DefaultMaxTipAge() const { return nDefaultMaxTipAge; }
    /** RVN End **/

protected:
    CChainParams() {}

    Consensus::Params consensus;
    CMessageHeader::MessageStartChars pchMessageStart;
    int nDefaultPort;
    uint64_t nPruneAfterHeight;
    std::vector<CDNSSeedData> vSeeds;
    std::vector<unsigned char> base58Prefixes[MAX_BASE58_TYPES];
    int nExtCoinType;
    std::string strNetworkID;
    CBlock genesis;
    std::vector<SeedSpec6> vFixedSeeds;
    bool fDefaultConsistencyChecks;
    bool fRequireStandard;
    bool fMineBlocksOnDemand;
    bool fMiningRequiresPeers;
    CCheckpointData checkpointData;
    ChainTxData chainTxData;

    /** RVN Start **/
    // Burn Amounts
    CAmount nIssueAssetBurnAmount;
    CAmount nReissueAssetBurnAmount;
    CAmount nIssueSubAssetBurnAmount;
    CAmount nIssueUniqueAssetBurnAmount;
    CAmount nIssueMsgChannelAssetBurnAmount;
    CAmount nIssueQualifierAssetBurnAmount;
    CAmount nIssueSubQualifierAssetBurnAmount;
    CAmount nIssueRestrictedAssetBurnAmount;
    CAmount nAddNullQualifierTagBurnAmount;
    CAmount nUpdateMetadataBurnAmount = 1 * COIN;
    CAmount nRemintAssetBurnAmount = COIN / 10;

    // Burn Addresses
    std::string strIssueAssetBurnAddress;
    std::string strReissueAssetBurnAddress;
    std::string strIssueSubAssetBurnAddress;
    std::string strIssueUniqueAssetBurnAddress;
    std::string strIssueMsgChannelAssetBurnAddress;
    std::string strIssueQualifierAssetBurnAddress;
    std::string strIssueSubQualifierAssetBurnAddress;
    std::string strIssueRestrictedAssetBurnAddress;
    std::string strAddNullQualifierTagBurnAddress;
    std::string strIssueMineableAssetBurnAddress;

    // Global Burn Address
    std::string strGlobalBurnAddress;

    // Burn-mint address (assets_v2): assets sent here can be minted again by the holder of the owner token
    std::string strBurnMintAddress;

    // Consume address (assets_v3): units of consumable assets sent here are consumed for good
    std::string strConsumeAddress;
    // Grace period of expired uniques (assets_v3 RN-2, RI-1): the holder may still renew; the name stays taken
    int nUniqueGraceBlocks = 43200;

    unsigned int nDGWActivationBlock;
    unsigned int nMessagingActivationBlock;
    unsigned int nRestrictedActivationBlock;

    int nMaxReorganizationDepth;
    int nMinReorganizationPeers;
    int nMinReorganizationAge;

    int nAssetActivationHeight;

    uint32_t nKAAAWWWPOWActivationTime;

    int64_t nDefaultMaxTipAge = 24 * 60 * 60;
    /** RVN End **/
};

/**
 * Creates and returns a std::unique_ptr<CChainParams> of the chosen chain.
 * @returns a CChainParams* of the chosen chain.
 * @throws a std::runtime_error if the chain is not supported.
 */
std::unique_ptr<CChainParams> CreateChainParams(const std::string& chain);

/**
 * Return the currently selected parameters. This won't change after app
 * startup, except for unit tests.
 */
const CChainParams &GetParams();

/**
 * Sets the params returned by Params() to those for the given BIP70 chain name.
 * @throws std::runtime_error when the chain is not supported.
 */
void SelectParams(const std::string& chain, bool fForceBlockNetwork = false);

/**
 * Allows modifying the Version Bits regtest parameters.
 */
void UpdateVersionBitsParameters(Consensus::DeploymentPos d, int64_t nStartTime, int64_t nTimeout, uint32_t nLockedInPeriods = 1);

/** For tests on regtest: Consensus::Params::fAssetAuthEarlyCoins */
void UpdateAssetAuthEarlyCoins(bool fEarlyCoins);

void TurnOffSegwit();

void TurnOffBIP34();

void TurnOffBIP65();

void TurnOffBIP66();

void TurnOffCSV();

#endif // RAVEN_CHAINPARAMS_H
