// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_RPC_MISC_H
#define RAVEN_RPC_MISC_H

#include "amount.h"
#include "arith_uint256.h"

class UniValue;

/** Add an address-index delta to a running total of received satoshis; negative deltas are ignored.
 *  The total counts change again every time it comes back, so it can grow past 64 bits. */
void AddToReceivedAmount(arith_uint256& received, CAmount delta);

/** A total of received satoshis as an exact JSON number. */
UniValue ReceivedAmountToUniv(const arith_uint256& received);

#endif // RAVEN_RPC_MISC_H
