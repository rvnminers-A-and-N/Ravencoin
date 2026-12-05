// Copyright (c) 2024 The Evrmore Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVENCOIN_ASSETS_TOLLS_H
#define RAVENCOIN_ASSETS_TOLLS_H

#include "amount.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

class CAssetsCache;
class CCoinsViewCache;
class CMutableTransaction;
class CNewAsset;
class CScript;
class CTransaction;
class CTxOut;

/**
 * Tolls (asset royalties), docs/proposals/tolls.md and appendix A of the joint text. An asset issued with version 3
 * data carries a toll amount (coin per whole unit), a holder (a base script) and two one-way flags. Every transfer
 * output of the asset pays CalculateToll() of what it doesn't get back as credit, in coin, to the holder.
 *
 * Tolls were first written by Evrmore's developers (2.0.0test: the fields, CalculateToll's limits, the change rule).
 * The formats and rules here are those of the joint text, which corrects that code (credit per script and used up,
 * holders as scripts, a bound on the sum, state from the block's parent).
 *
 * Nothing here looks at a deployment. The callers do, with the state of the parent of the block.
 */

//! The version of Q and R data with a toll section
static const unsigned char ASSET_TOLL_VERSION = 3;

//! Bits of the toll flags byte. Bits 2 to 7 must be zero (2 and 3 are kept for a percentage mode)
static const unsigned char TOLL_AMOUNT_MUTABLE = 1;
static const unsigned char TOLL_HOLDER_MUTABLE = 2;

//! CalculateToll is clamped to these, per output
static const CAmount MIN_TOLL_AMOUNT = 5000;                  // 0.00005 coins
static const CAmount MAX_TOLL_AMOUNT = 1000000000LL * COIN;   // one billion coins

//! The toll terms of an asset
struct CAssetToll
{
    CAmount nAmount = 0;      //!< coin per whole unit (COIN base units of the asset); 0: no toll, for good
    std::string holder;       //!< base script (K, S or A), raw bytes
    bool fAmountMutable = false;
    bool fHolderMutable = false;
    uint16_t nBps = 0;        //!< assets_v3 PT: percentage of the seller's receipt, basis points; 0: fixed only
    bool fBpsMutable = false;
    CAmount nMin = 0;         //!< assets_v3 PT-10: flat minimum of a percentage toll per transaction; 0: none
    bool fConsumable = false; //!< assets_v3 CS-8: outputs to the consume address owe nothing

    bool IsActive() const { return nAmount > 0; }
    bool operator==(const CAssetToll& o) const { return nAmount == o.nAmount && holder == o.holder && fAmountMutable == o.fAmountMutable && fHolderMutable == o.fHolderMutable && nBps == o.nBps && fBpsMutable == o.fBpsMutable && nMin == o.nMin && fConsumable == o.fConsumable; }
    bool operator!=(const CAssetToll& o) const { return !(*this == o); }
};

/**
 * T-5: floor(tollable * tollAmount / COIN), clamped to MIN_TOLL_AMOUNT and MAX_TOLL_AMOUNT. Both arguments from 1 to
 * MAX_MONEY (others give 0). Exact, without overflow and without 128 bit integers (32 bit builds).
 */
CAmount CalculateToll(CAmount tollable, CAmount tollAmount);

//! T-2: is it exactly a P2PKH, P2SH or P2AH base script (raw bytes)?
bool IsTollHolderScript(const std::string& script);

//! The holder as text: the address for K and S, the P2AH address for A, else hex
std::string TollHolderToString(const std::string& holder);
//! An address (or a script in hex) as a holder, "" if it is no valid holder
std::string TollHolderFromString(const std::string& text);

//! Only root, sub, unique and restricted assets can have a toll (T-1)
bool IsTollableAssetName(const std::string& name);

//! An asset amount that a transaction spends or creates, with the base script of its holder
struct CTollAssetAmount
{
    std::string name;
    CAmount nAmount = 0;
    std::string base;
    bool fAnyBase = false; //!< an input spent out of a known HTLC (G4): its credit counts for any script
};

//! What one transfer output owes (for RPC and wallet display)
struct CTollLine
{
    unsigned int nOutput = 0; //!< index among the transfer outputs given
    std::string name;
    CAmount nTollable = 0;
    CAmount nToll = 0;
    std::string holder;
};

typedef std::function<bool(const std::string& name, CAssetToll& toll)> TollLookup;

//! The terms of an asset record; false if it has no toll data
bool GetAssetTollTerms(const CNewAsset& asset, CAssetToll& toll);
//! Terms as the cache has them (nullptr: none)
TollLookup MakeTollLookup(CAssetsCache* cache);

/**
 * T-4 and T-6: the coin each holder must get. vInputs: the asset amounts spent, vTransfers: the transfer outputs in
 * output order. Credit: per (asset, base script), what that script spent, used up output by output; then what inputs
 * spent out of a known HTLC brought (fAnyBase, G4), for any script. Owner tokens, outputs to a base in setTollFree (the
 * burn addresses, G9) and assets without an active toll owe nothing. False with bad-txns-toll-out-of-range if a sum
 * exceeds MAX_MONEY.
 */
bool GetRequiredTolls(const std::vector<CTollAssetAmount>& vInputs, const std::vector<CTollAssetAmount>& vTransfers,
                      const TollLookup& lookup, const std::set<std::string>& setTollFree, std::map<std::string, CAmount>& mapRequired,
                      std::string& strReject, std::vector<CTollLine>* pLines = nullptr, const std::map<std::string, CAmount>* pNet = nullptr);

/**
 * assets_v3 PT-4: per script, the values of the outputs to it minus the values of the coin inputs (no asset) from it.
 * vPrevouts by input; GetRequiredTolls takes the result as pNet for percentage tolls.
 */
std::map<std::string, CAmount> GetNetCoinByScript(const std::vector<CTxOut>& vout, const std::vector<CTxOut>& vPrevouts);

//! assets_v3 PT-5: floor(paid x bps / 10000), clamped to MAX_TOLL_AMOUNT, exact in 64 bits
CAmount PercentToll(CAmount paid, uint16_t bps);

//! T-7: coin paid to the holder: the values of the outputs whose script is exactly the holder
CAmount GetTollPaid(const std::vector<CTxOut>& vout, const std::string& holder);

//! A script from raw bytes
CScript ScriptFromBytes(const std::string& bytes);

//! The base script of an asset script (empty if it has none)
std::string GetAssetBaseScript(const CScript& script);

//! G9: the scripts of the chain's global burn address and burn-mint address (a burn is not a sale: toll-free)
std::set<std::string> GetTollFreeBurnBases();

/**
 * G4: is it, byte for byte, the redeem script of one of the two known HTLC templates (asset-offers.md 2.1 `evrlight`,
 * 2.2 `sisyphus`): direct pushes of exactly 1 (the 32 size), 32 (the hash) and 33 bytes (the keys), a locktime of
 * OP_1..OP_16 or a minimal positive number of 1 to 5 bytes. Keys and hash are not looked at.
 */
bool IsHTLCTemplateScript(const CScript& script);

/**
 * G4: does scriptSig spend the P2SH base script `base` with an HTLC template redeem script (its last push, which hashes
 * to the base)? A claim or a refund out of an HTLC pays no toll: the toll was paid when the asset was locked in it.
 */
bool IsHTLCSpend(const std::string& base, const CScript& scriptSig);

/**
 * The asset amounts of a transaction: inputs from the coins (each read by its own height), transfer outputs.
 * nAssetsV2Height: see GetAssetsV2Height.
 */
void GetTollAssetAmounts(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height,
                         std::vector<CTollAssetAmount>& vInputs, std::vector<CTollAssetAmount>& vTransfers);

/**
 * The whole toll rule for a transaction (tolls active): bad-txns-toll-out-of-range, bad-txns-toll-insufficient.
 * lookup gives the terms of the block's parent.
 */
bool CheckTxTolls(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, const TollLookup& lookup,
                  std::string& strReject, std::map<std::string, CAmount>* pRequired = nullptr);

/**
 * G3, the helper every wallet transaction builder uses: the tolls the transfer outputs of mtx owe, by the terms of
 * lookup, with vPrevouts the coin each input spends (by input; an empty script: a coin input of no asset).
 * vRedeemScripts (optional, by input) tells which P2SH inputs will be HTLC spends before they are signed; signed inputs
 * are read from their scriptSig. Adds one coin output per holder for what the outputs to it don't pay yet and returns
 * the sum added in nAdded (0: nothing owed or all paid). False with strError if the tolls are out of range.
 */
bool AddTollOutputs(CMutableTransaction& mtx, const std::vector<CTxOut>& vPrevouts, const TollLookup& lookup, CAmount& nAdded,
                    std::string& strError, const std::vector<CScript>* pRedeemScripts = nullptr, std::vector<CTollLine>* pLines = nullptr);

//! Does an output carry version 3 issue or update data (only valid with tolls)?
bool OutputNeedsTolls(const CTxOut& out);
bool TransactionNeedsTolls(const CTransaction& tx);

#endif // RAVENCOIN_ASSETS_TOLLS_H
