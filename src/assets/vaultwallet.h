// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_ASSETS_VAULTWALLET_H
#define RAVEN_ASSETS_VAULTWALLET_H

// Wallet side of vault assets (vault_assets): building, checking and sending vault operations, binding proposals and
// ballots. Used by the RPCs (rpc/vaults.cpp) and by the Qt pages.

#if defined(HAVE_CONFIG_H)
#include <config/raven-config.h>
#endif

#ifdef ENABLE_WALLET

#include <amount.h>
#include <assets/vault.h>
#include <script/script.h>
#include <pubkey.h>
#include <script/standard.h>

#include <string>
#include <vector>

class CWallet;

/** What one vault transaction needs; CreateVaultTransaction adds the coins, fee and change */
struct CVaultTxRequest {
    std::string strOwnerToken;   //!< owner token to spend and send back to where it is ("" if none)
    CScript dataScript;          //!< the OP_RETURN output (payload, AV proposal or ballot)
    CAmount nDataValue = 0;      //!< its value: the deposit
    std::string strVault;        //!< the vault whose units this transaction moves
    CAmount nCreated = 0;        //!< units created, sent to createdTo
    CScript createdTo;
    CAmount nMelted = 0;         //!< units taken from the wallet and destroyed
    CAmount nRelease = 0;        //!< coin taken out of escrow
    std::vector<CTxOut> vOutputs;//!< burns and payouts
    int nPayoutOutput = -1;      //!< index in vOutputs of the payout that pays the fee (fee_from "payout")
    bool fBallot = false;        //!< spend one vault coin of every holder in the wallet and send it back (votevault)
    CTxDestination changeDest;   //!< coin change; a new key if not valid
};

/** Builds and signs the transaction, then runs the node's own vault checks on it. Error codes as RPCErrorCode. */
bool CreateVaultTransaction(CWallet* pwallet, const CVaultTxRequest& req, CMutableTransaction& mtx, CAmount& nFee,
                            int& nErrorCode, std::string& strError);
/** The node's vault checks of a transaction against the state of the next block (signatures aren't checked) */
bool CheckVaultTransaction(const CTransaction& tx, int& nCode, std::string& strError);
/** Creates, checks and broadcasts. txid on success. */
bool SendVaultTransaction(CWallet* pwallet, const CVaultTxRequest& req, std::string& txid, CAmount& nFee, int& nErrorCode,
                          std::string& strError);

/** Broadcasts a complete transaction and keeps it in the wallet. txid on success. */
bool CommitVaultTransaction(CWallet* pwallet, CMutableTransaction&& mtx, std::string& txid, int& nCode, std::string& strError);

//! The state of a vault settled to the next block (what a transaction in the mempool is checked against)
bool GetVaultForNextBlock(const std::string& strName, CVaultState& state);
//! The vault operation of this vault in the mempool, if there is one (one at a time, VL-2)
bool GetPendingVaultOperation(const std::string& strName, uint256& txid);
//! A new address of the wallet as a script
bool VaultNewWalletScript(CWallet* pwallet, CScript& script, std::string& strError);
//! The AV proposal payload for a binding proposal (9.2)
CScript VaultProposalScript(const std::string& strName, uint32_t nSnapshot, uint32_t nEnd, uint16_t nQuorum, uint16_t nThreshold, const uint256& actionHash);
//! The AV ballot payload (9.3); choice 0 yes, 1 no, 0xffff abstain
CScript VaultBallotScript(const uint256& proposal, const uint256& snapshotBlock, uint16_t nChoice);

#endif // ENABLE_WALLET
#endif // RAVEN_ASSETS_VAULTWALLET_H
