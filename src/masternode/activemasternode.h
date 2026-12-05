// Copyright (c) 2014-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_MASTERNODE_ACTIVEMASTERNODE_H
#define RAVEN_MASTERNODE_ACTIVEMASTERNODE_H

#include "bls/bls.h"
#include "uint256.h"

#include <memory>
#include <string>

class CDeterministicMNList;

/** This node as a masternode: the operator key from -masternodeblsprivkey. */
class CActiveMasternode
{
public:
    /** Read -masternodeblsprivkey; false with an error if it is set but invalid. Without it the node is no masternode. */
    bool Init(std::string& strError);
    bool IsConfigured() const { return operatorKey.IsValid(); }
    const CBLSSecretKey& GetOperatorKey() const { return operatorKey; }
    const CBLSPublicKey& GetOperatorPublicKey() const { return operatorPubKey; }
    /** proTxHash of the list entry with our operator key, or null. */
    uint256 FindProTxHash(const CDeterministicMNList& list) const;

private:
    CBLSSecretKey operatorKey;
    CBLSPublicKey operatorPubKey;
};

extern std::unique_ptr<CActiveMasternode> activeMasternode;

#endif // RAVEN_MASTERNODE_ACTIVEMASTERNODE_H
