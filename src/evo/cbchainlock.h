// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_EVO_CBCHAINLOCK_H
#define RAVEN_EVO_CBCHAINLOCK_H

// The optional ChainLock in the coinbase (design 6.5 step 5): a miner may put the best ChainLock it knows into
// an OP_RETURN output of the coinbase, so the lock lives in the chain. Nodes that start, sync or missed the P2P
// message learn the lock from there, and the list counts which masternodes did not sign.

#include "script/script.h"

#include <vector>

class CBlock;
class CBlockIndex;
class CChainLockSig;
class CDeterministicMNList;
class CValidationState;
namespace Consensus { struct Params; }

/** Magic at the start of the OP_RETURN push */
static const unsigned char CBCHAINLOCK_MAGIC[4] = {'c', 'l', 's', 'g'};
/** A coinbase ChainLock must lock a block at most this many blocks below the block that carries it */
static const int CBCHAINLOCK_MAX_DEPTH = 576;
/** A masternode that is in the signing set of this many locked periods in a row without signing is dropped */
static const int MAX_MISSED_LOCKED_PERIODS = 8;

/** The coinbase output that carries clsig */
CScript MakeCoinbaseChainLockScript(const CChainLockSig& clsig);
/**
 * Find coinbase ChainLock outputs. Returns 0 if there is none, 1 if there is one (clsig filled), -1 if there
 * are several or one does not decode.
 */
int FindCoinbaseChainLock(const CBlock& block, CChainLockSig& clsig);
/**
 * Check (fCheck) and apply the coinbase ChainLock of block at pindex to list: the list's last coinbase lock, the
 * last locked period, and every set member's missed periods (dropped after MAX_MISSED_LOCKED_PERIODS). With
 * fCheck false the block was validated before (replay at startup). cs_main.
 */
bool ProcessCoinbaseChainLock(const CBlock& block, const CBlockIndex* pindex, const Consensus::Params& params,
                              CDeterministicMNList& list, CValidationState& state, bool fCheck);
/** Can clsig go into the coinbase of a block at nHeight on top of pindexPrev with this list? cs_main. */
bool CoinbaseChainLockFits(const CChainLockSig& clsig, const CBlockIndex* pindexPrev, const CDeterministicMNList& list);

#endif // RAVEN_EVO_CBCHAINLOCK_H
