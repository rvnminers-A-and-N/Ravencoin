// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_RPC_RAWTRANSACTION_H
#define RAVEN_RPC_RAWTRANSACTION_H

#include "primitives/transaction.h"

#include <univalue.h>

/**
 * Create a transaction from the inputs, outputs and lock time of createrawtransaction. The outputs may also be an array
 * of such objects, to fix their order and to use an address more than once. rbf (bool, or null): BIP 125 opt-in of every
 * input; when given, it is an error if an explicit sequence number contradicts it.
 */
CMutableTransaction ConstructTransaction(const UniValue& inputs, const UniValue& outputs, const UniValue& locktime, const UniValue& rbf = NullUniValue);

#endif // RAVEN_RPC_RAWTRANSACTION_H
