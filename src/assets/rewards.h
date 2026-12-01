// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVENCOIN_REWARDS_H
#define RAVENCOIN_REWARDS_H

#include "amount.h"
#include "tinyformat.h"
#include "assettypes.h"

#include <string>
#include <set>
#include <map>
#include <unordered_map>
#include <list>
#include <utility>
#include <vector>


class CRewardSnapshot;
class CWallet;
class CRewardSnapshot;

extern std::map<uint256, CRewardSnapshot> mapRewardSnapshots;

//  Addresses are delimited by commas
static const std::string ADDRESS_COMMA_DELIMITER = ",";
const int MAX_PAYMENTS_PER_TRANSACTION = 1000;

//  Individual payment record
struct OwnerAndAmount
{
    std::string address;
    CAmount amount;

    OwnerAndAmount(
            const std::string & p_address,
            CAmount p_rewardAmt
    )
    {
        address = p_address;
        amount = p_rewardAmt;
    }

    bool operator<(const OwnerAndAmount &rhs) const
    {
        return address < rhs.address;
    }
};

class CRewardTransaction {
    uint256 txid;
    int nHeight;

    CRewardTransaction() {
        SetNull();
    }

    CRewardTransaction(const uint256& p_txid, const int& p_nBatch) {
        SetNull();
        txid = p_txid;

    }

    void SetNull() {
        txid.SetNull();
        nHeight = 0;
    }

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nHeight);
        READWRITE(txid);
    }


};

class CRewardSnapshot {
public:
    enum {
        REWARD_ERROR = 0,
        PROCESSING = 1,
        COMPLETE = 2,
        LOW_FUNDS = 3,
        NOT_ENOUGH_FEE = 4,
        LOW_REWARDS = 5,
        STUCK_TX = 6,
        NETWORK_ERROR = 7,
        FAILED_CREATE_TRANSACTION = 8,
        FAILED_COMMIT_TRANSACTION = 9
    };

    std::string strOwnershipAsset;
    std::string strDistributionAsset;
    std::string strExceptionAddresses;
    CAmount nDistributionAmount;
    uint32_t nHeight;
    int nStatus;

    CRewardSnapshot() {
        SetNull();
    }

    CRewardSnapshot(const std::string& p_strOwnershipAsset, const std::string& p_strDistributionAsset, const std::string& p_strExceptionAddresses, const CAmount& p_nDistributionAmount, const uint32_t& p_nHeight) {
        SetNull();
        strOwnershipAsset = p_strOwnershipAsset;
        strDistributionAsset = p_strDistributionAsset;
        strExceptionAddresses = p_strExceptionAddresses;
        nDistributionAmount = p_nDistributionAmount;
        nHeight = p_nHeight;
        nStatus = PROCESSING;
    }

    void SetNull() {
        strOwnershipAsset = "";
        strDistributionAsset = "";
        strExceptionAddresses = "";
        nDistributionAmount = 0;
        nHeight = 0;
        nStatus = REWARD_ERROR;
    }

    uint256 GetHash() const;

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(strOwnershipAsset);
        READWRITE(strDistributionAsset);
        READWRITE(strExceptionAddresses);
        READWRITE(nDistributionAmount);
        READWRITE(nHeight);
        // We don't want to add the status when computing the hash because it changes as the distribution is sent out
        if (!(s.GetType() & SER_GETHASH))
            READWRITE(nStatus);
    }
};

//! Who pays a distribution. Stored next to it, distributions made by versions without resuming have none.
class CRewardPayer {
public:
    std::string strWallet;
    std::string strChangeAddress;

    CRewardPayer() {}
    CRewardPayer(const std::string& p_strWallet, const std::string& p_strChangeAddress) : strWallet(p_strWallet), strChangeAddress(p_strChangeAddress) {}

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(strWallet);
        READWRITE(strChangeAddress);
    }
};

enum {
    FAILED_GETTING_DISTRIBUTION_LIST = 1,
    FAILED_
};

bool GenerateDistributionList(const CRewardSnapshot& p_rewardSnapshot, std::vector<OwnerAndAmount>& vecDistributionList);

//! Stores a distribution and starts it. Returns false if it is already under way or complete. One that was
//! cancelled, or that a version without resuming left behind, is started again; the payments that were sent count.
bool AddDistributeRewardSnapshot(CRewardSnapshot& p_rewardSnapshot, const CRewardPayer& p_payer);

//! Stops a distribution. Payments that were sent stay known, so that asking for it again only sends the others.
bool CancelDistributeRewardSnapshot(const uint256& hash);

//! Continues with the distributions that were under way when the node was stopped
void LoadDistributeRewardSnapshots();

//! The height from which on the rewards of a snapshot can be distributed, see -minrewardheight
int GetRewardHeight(int nSnapshotHeight);

/** A snapshot that was requested */
struct CSnapshotInfo
{
    enum State {
        PENDING, //!< the block is still to come
        TAKEN,
        MISSED   //!< the block has come, but nobody held the asset or the snapshot wasn't taken
    };

    std::string strName;
    int nHeight = 0;
    State state = PENDING;
};

/**
 * The functions below are what the RPCs and the GUI share. They take the locks that they need. On failure they return
 * false and set the error, with the code that the RPC returns.
 */
bool RequestSnapshot(const std::string& name, int nHeight, std::pair<int, std::string>& error);
bool CancelSnapshotRequest(const std::string& name, int nHeight, std::pair<int, std::string>& error);
bool ListSnapshots(std::vector<CSnapshotInfo>& vSnapshots, std::pair<int, std::string>& error);
//! The holders of an asset at a snapshot, and what they held
bool GetSnapshotHolders(const std::string& name, int nHeight, std::vector<OwnerAndAmount>& vHolders, std::pair<int, std::string>& error);

/** A distribution that was asked for, and how far it is */
struct CRewardInfo
{
    uint256 hash;
    CRewardSnapshot snapshot;
    CRewardPayer payer;
    bool fActive = false;                 //!< goes on with the next block; not if an older version left it behind
    std::vector<std::pair<uint256, int> > vTransactions; //!< what was sent, and its confirmations (-1 conflicted)
};

bool ListRewardDistributions(std::vector<CRewardInfo>& vDistributions, std::pair<int, std::string>& error);

/** What a distribution would pay */
struct CRewardPreview
{
    std::vector<OwnerAndAmount> vPayments; //!< exactly what is sent, in this order
    std::vector<CAmount> vHoldings;        //!< what each of them holds
    size_t nHolders = 0;                   //!< addresses in the snapshot
    size_t nExcluded = 0;                  //!< excluded or burn addresses
    std::vector<std::string> vUnknown;     //!< exceptions that hold nothing
    CAmount nTotal = 0;                    //!< sum of the payments
    CAmount nRemainder = 0;                //!< what stays, because shares are rounded down
    int nTransactions = 0;
};

bool PreviewRewardDistribution(const CRewardSnapshot& snapshot, CRewardPreview& preview, std::pair<int, std::string>& error);

#ifdef ENABLE_WALLET
//! Whether this distribution may be started with this wallet
bool CheckRewardDistribution(CWallet* pwallet, const CRewardSnapshot& snapshot, const std::string& strChangeAddress, std::pair<int, std::string>& error);
//! Creates, but doesn't send, the first transaction. The fee of the others is estimated from it. The wallet must be unlocked.
bool EstimateRewardFee(CWallet* pwallet, const CRewardSnapshot& snapshot, const std::string& strChangeAddress, CAmount& nFee, std::pair<int, std::string>& error);
//! Starts a distribution and sends what can be sent. The wallet must be unlocked.
bool StartRewardDistribution(CWallet* pwallet, CRewardSnapshot& snapshot, const std::string& strChangeAddress, std::pair<int, std::string>& error);

void DistributeRewardSnapshot(CWallet * p_wallet, const CRewardSnapshot& p_rewardSnapshot);

bool BuildTransaction(
        CWallet * const p_walletPtr, const CRewardSnapshot& p_rewardSnapshot,
        const std::vector<OwnerAndAmount> & p_pendingPayments, const int& start,
        std::string& change_address, uint256& retTxid);

void CheckRewardDistributions();
#endif //ENABLE_WALLET








#endif //RAVENCOIN_REWARDS_H
