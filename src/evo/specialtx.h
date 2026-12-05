// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_EVO_SPECIALTX_H
#define RAVEN_EVO_SPECIALTX_H

// Special transactions: nVersion's low 16 bits are 3 and its high 16 bits the type; the payload is the data of one
// OP_RETURN output (see primitives/transaction.h), so nodes without the deployment see an ordinary transaction.
// The type means something only once the native masternode deployment (bit 21) is active; before that such
// transactions are ordinary ones in blocks, and this build's mempool refuses them.

#include "primitives/transaction.h"
#include "streams.h"
#include "version.h"

class CBlockIndex;
class CCoinsViewCache;
class CDeterministicMNList;
class CTxMemPool;
class CValidationState;
namespace Consensus { struct Params; }

/** Largest payload a special transaction may carry. */
static const size_t MAX_SPECIALTX_PAYLOAD = 10000;

template <typename T>
inline bool GetTxPayload(const std::vector<unsigned char>& payload, T& obj)
{
    CDataStream ds(payload, SER_NETWORK, PROTOCOL_VERSION);
    try {
        ds >> obj;
    } catch (const std::exception&) {
        return false;
    }
    return ds.empty();
}

template <typename T>
inline bool GetTxPayload(const CTransaction& tx, T& obj)
{
    return GetTxPayload(tx.vExtraPayload, obj);
}

/** Put payload bytes into tx's payload output (replaced in place if there is one, else appended with value 0). */
void SetTxPayloadBytes(CMutableTransaction& tx, const std::vector<unsigned char>& payload);
/** The payload bytes of a mutable transaction */
inline std::vector<unsigned char> GetTxPayloadBytes(const CMutableTransaction& tx)
{
    return ExtractSpecialTxPayload(tx.nVersion, tx.vout);
}

template <typename T>
inline bool GetTxPayload(const CMutableTransaction& tx, T& obj)
{
    return GetTxPayload(GetTxPayloadBytes(tx), obj);
}

template <typename T>
inline void SetTxPayload(CMutableTransaction& tx, const T& payload)
{
    CDataStream ds(SER_NETWORK, PROTOCOL_VERSION);
    ds << payload;
    SetTxPayloadBytes(tx, std::vector<unsigned char>(ds.begin(), ds.end()));
}

/** Consensus form of a special transaction's payload output: exactly one, value 0, at most MAX_SPECIALTX_PAYLOAD. */
bool CheckSpecialTxPayloadOutput(const CTransaction& tx, CValidationState& state);

/** Hash of all input outpoints of tx; payloads commit to it so they cannot be replayed in another transaction. */
uint256 CalcTxInputsHash(const CTransaction& tx);

/** Is the native masternode deployment active for the block after pindexPrev? */
bool IsNativeMasternodesActive(const CBlockIndex* pindexPrev, const Consensus::Params& params);

/**
 * Check a special transaction against a masternode list and a coins view (the state just before tx), and apply it to
 * the list if it is valid. Normal transactions are accepted unchanged. Spent collaterals are not handled here.
 * nHeight is the height of the block that holds (or will hold) the transaction. With view null the transaction
 * is applied without checks (replaying blocks that were validated before).
 */
bool CheckAndApplySpecialTx(const CTransaction& tx, int nHeight, const CCoinsViewCache* view, const Consensus::Params& params,
                            CDeterministicMNList& list, CValidationState& state);

/**
 * Refuse a special transaction that conflicts with one already in the mempool: the same masternode, collateral,
 * owner key, operator key or address.
 */
bool CheckSpecialTxMempoolConflicts(const CTransaction& tx, const CTxMemPool& pool, CValidationState& state);

/** After a block is connected: drop mempool special transactions that are no longer valid (cs_main). */
void RemoveInvalidSpecialTxs(CTxMemPool& pool, const Consensus::Params& params);

#endif // RAVEN_EVO_SPECIALTX_H
