// Copyright (c) 2024 The Evrmore Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assets/tolls.h"
#include "assets/assetsv3.h"

#include "assets/assets.h"
#include "assets/assetsv2.h"
#include "base58.h"
#include "chainparams.h"
#include "coins.h"
#include "hash.h"
#include "primitives/transaction.h"
#include "script/script.h"
#include "script/standard.h"
#include "utilstrencodings.h"
#include "wallet/wallet.h" // CAssetOutputEntry

CAmount CalculateToll(CAmount tollable, CAmount tollAmount)
{
    if (tollable < 1 || tollable > MAX_MONEY || tollAmount < 1 || tollAmount > MAX_MONEY)
        return 0;

    // t = tq * COIN + tr, a = aq * COIN + ar; t * a / COIN = tq * aq * COIN + tq * ar + aq * tr + tr * ar / COIN
    const CAmount tq = tollable / COIN, tr = tollable % COIN;
    const CAmount aq = tollAmount / COIN, ar = tollAmount % COIN;

    // tq * aq * COIN alone is above the maximum
    if (aq != 0 && tq > (MAX_TOLL_AMOUNT / COIN) / aq)
        return MAX_TOLL_AMOUNT;

    // tq * aq <= 10^9, tq and aq <= 2.1 * 10^10, tr and ar < 10^8: every term and the sum stay below 4.4 * 10^18
    const CAmount toll = tq * aq * COIN + tq * ar + aq * tr + (tr * ar) / COIN;
    if (toll > MAX_TOLL_AMOUNT)
        return MAX_TOLL_AMOUNT;
    if (toll < MIN_TOLL_AMOUNT)
        return MIN_TOLL_AMOUNT;
    return toll;
}

bool IsTollHolderScript(const std::string& s)
{
    const auto b = [&s](size_t i) { return (unsigned char)s[i]; };
    if (s.size() == 25 && b(0) == OP_DUP && b(1) == OP_HASH160 && b(2) == 0x14)
        return (b(23) == OP_EQUALVERIFY && b(24) == OP_CHECKSIG) || (b(23) == OP_EQUAL && b(24) == OP_NIP);
    return s.size() == 23 && b(0) == OP_HASH160 && b(1) == 0x14 && b(22) == OP_EQUAL;
}

std::string TollHolderToString(const std::string& holder)
{
    if (!IsTollHolderScript(holder))
        return HexStr(holder);
    const uint160 hash(std::vector<unsigned char>(holder.begin() + (holder.size() == 23 ? 2 : 3), holder.begin() + (holder.size() == 23 ? 22 : 23)));
    if (holder.size() == 23)
        return EncodeDestination(CScriptID(hash));
    if ((unsigned char)holder[24] == OP_NIP)
        return EncodeDestination(CAssetAuthID(hash));
    return EncodeDestination(CKeyID(hash));
}

std::string TollHolderFromString(const std::string& text)
{
    const CTxDestination dest = DecodeDestination(text);
    if (IsValidDestination(dest)) {
        const CScript script = GetScriptForDestination(dest);
        const std::string s(script.begin(), script.end());
        return IsTollHolderScript(s) ? s : "";
    }
    if (!IsHex(text))
        return "";
    const std::vector<unsigned char> bytes = ParseHex(text);
    const std::string s(bytes.begin(), bytes.end());
    return IsTollHolderScript(s) ? s : "";
}

bool GetAssetTollTerms(const CNewAsset& asset, CAssetToll& toll)
{
    if (!asset.HasTollData())
        return false;
    toll.nAmount = asset.nTollAmount;
    toll.holder = asset.strTollHolder;
    toll.fAmountMutable = asset.nTollAmountMutable != 0;
    toll.fHolderMutable = asset.nTollHolderMutable != 0;
    toll.nBps = asset.nTollBps;
    toll.fBpsMutable = asset.nTollBpsMutable != 0;
    toll.nMin = asset.nTollMin;
    toll.fConsumable = asset.nConsumable != 0;
    return true;
}

TollLookup MakeTollLookup(CAssetsCache* cache)
{
    return [cache](const std::string& name, CAssetToll& toll) {
        CNewAsset asset;
        return cache && cache->GetAssetMetaDataIfExists(name, asset) && GetAssetTollTerms(asset, toll);
    };
}

bool IsTollableAssetName(const std::string& name)
{
    AssetType type;
    return IsAssetNameValid(name, type) &&
           (type == AssetType::ROOT || type == AssetType::SUB || type == AssetType::UNIQUE || type == AssetType::RESTRICTED);
}

bool GetRequiredTolls(const std::vector<CTollAssetAmount>& vInputs, const std::vector<CTollAssetAmount>& vTransfers,
                      const TollLookup& lookup, const std::set<std::string>& setTollFree, std::map<std::string, CAmount>& mapRequired,
                      std::string& strReject, std::vector<CTollLine>* pLines, const std::map<std::string, CAmount>* pNet)
{
    mapRequired.clear();
    if (pLines)
        pLines->clear();

    // Credit per asset and script. Amounts are in range (CheckTxAssets): the sums fit
    std::map<std::pair<std::string, std::string>, CAmount> mapCredit;
    // G4: out of an HTLC, per asset, for any script
    std::map<std::string, CAmount> mapCreditAny;
    for (const CTollAssetAmount& in : vInputs) {
        if (in.fAnyBase)
            mapCreditAny[in.name] += in.nAmount;
        else if (!in.base.empty())
            mapCredit[std::make_pair(in.name, in.base)] += in.nAmount;
    }

    std::map<std::string, CAssetToll> mapTerms;
    std::map<std::string, CAmount> mapPercentFixed;    // PT: the floor of each percentage asset, summed
    std::map<std::string, unsigned int> mapPercentLast; // its last transfer output, for the lines
    for (unsigned int i = 0; i < vTransfers.size(); i++) {
        const CTollAssetAmount& out = vTransfers[i];
        if (IsAssetNameAnOwner(out.name) || setTollFree.count(out.base))
            continue;
        auto terms = mapTerms.find(out.name);
        if (terms == mapTerms.end()) {
            CAssetToll toll;
            if (!IsTollableAssetName(out.name) || !lookup(out.name, toll))
                toll = CAssetToll();
            terms = mapTerms.emplace(out.name, toll).first;
        }
        if (!terms->second.IsActive())
            continue;
        // CS-8: a consumption of a consumable asset is no sale
        if (terms->second.fConsumable && out.base == GetConsumeHolder())
            continue;

        CAmount nCredit = 0;
        auto credit = mapCredit.find(std::make_pair(out.name, out.base));
        if (credit != mapCredit.end()) {
            nCredit = std::min(out.nAmount, credit->second);
            credit->second -= nCredit;
        }
        auto any = mapCreditAny.find(out.name);
        if (nCredit < out.nAmount && any != mapCreditAny.end()) {
            const CAmount nAny = std::min(out.nAmount - nCredit, any->second);
            any->second -= nAny;
            nCredit += nAny;
        }
        const CAmount nTollable = out.nAmount - nCredit;
        if (nTollable <= 0)
            continue;

        const CAmount nToll = CalculateToll(nTollable, terms->second.nAmount);
        if (terms->second.nBps > 0) {
            // PT-6: percentage assets are owed max(fixed, percent) as a whole, after the walk
            CAmount& nFixed = mapPercentFixed[out.name];
            nFixed = std::min<CAmount>(nFixed + nToll, MAX_MONEY + 1); // above MAX_MONEY is out of range anyway
            mapPercentLast[out.name] = i;
            if (pLines) {
                CTollLine line;
                line.nOutput = i;
                line.name = out.name;
                line.nTollable = nTollable;
                line.nToll = nToll;
                line.holder = terms->second.holder;
                pLines->push_back(line);
            }
            continue;
        }
        CAmount& nSum = mapRequired[terms->second.holder];
        // Each toll is at most MAX_TOLL_AMOUNT and the sum at most MAX_MONEY before the addition: no overflow
        nSum += nToll;
        if (nSum > MAX_MONEY) {
            strReject = "bad-txns-toll-out-of-range";
            return false;
        }
        if (pLines) {
            CTollLine line;
            line.nOutput = i;
            line.name = out.name;
            line.nTollable = nTollable;
            line.nToll = nToll;
            line.holder = terms->second.holder;
            pLines->push_back(line);
        }
    }

    // PT-4 to PT-6: percentage of the seller's net receipt on the scripts the asset came from (not out of an HTLC)
    for (const auto& fixed : mapPercentFixed) {
        const CAssetToll& terms = mapTerms.at(fixed.first);
        CAmount nPaid = 0;
        if (pNet) {
            std::set<std::string> setSources;
            for (const CTollAssetAmount& in : vInputs)
                if (in.name == fixed.first && !in.fAnyBase && !in.base.empty())
                    setSources.insert(in.base);
            for (const std::string& source : setSources) {
                auto net = pNet->find(source);
                if (net != pNet->end())
                    nPaid += net->second; // each between -MAX_MONEY and MAX_MONEY, few sources
            }
        }
        const CAmount nPercent = PercentToll(std::max<CAmount>(0, nPaid), terms.nBps);
        // PT-10: the flat minimum, once per asset and transaction
        const CAmount nPercentOrMin = std::max(nPercent, std::min(terms.nMin, MAX_TOLL_AMOUNT));
        const CAmount nToll = std::max(fixed.second, nPercentOrMin);
        CAmount& nSum = mapRequired[terms.holder];
        // fixed.second may exceed MAX_MONEY only as a sum of tolls of at most MAX_TOLL_AMOUNT each: test before adding
        if (fixed.second > MAX_MONEY || nSum + nToll > MAX_MONEY) {
            strReject = "bad-txns-toll-out-of-range";
            return false;
        }
        nSum += nToll;
        if (pLines && nPercentOrMin > fixed.second) {
            CTollLine line;
            line.nOutput = mapPercentLast[fixed.first];
            line.name = fixed.first;
            line.nTollable = 0;
            line.nToll = nPercentOrMin - fixed.second; // what the percentage or the minimum adds to the floor
            line.holder = terms.holder;
            pLines->push_back(line);
        }
    }
    strReject.clear();
    return true;
}

CAmount PercentToll(CAmount paid, uint16_t bps)
{
    if (paid <= 0 || bps == 0)
        return 0;
    const CAmount nToll = (paid / 10000) * bps + ((paid % 10000) * bps) / 10000;
    return std::min(nToll, MAX_TOLL_AMOUNT);
}

std::map<std::string, CAmount> GetNetCoinByScript(const std::vector<CTxOut>& vout, const std::vector<CTxOut>& vPrevouts)
{
    std::map<std::string, CAmount> mapNet;
    for (const CTxOut& out : vout)
        if (out.nValue > 0)
            mapNet[std::string(out.scriptPubKey.begin(), out.scriptPubKey.end())] += out.nValue;
    for (const CTxOut& prev : vPrevouts)
        if (prev.nValue > 0 && !prev.scriptPubKey.IsAssetScript())
            mapNet[std::string(prev.scriptPubKey.begin(), prev.scriptPubKey.end())] -= prev.nValue;
    return mapNet;
}

CAmount GetTollPaid(const std::vector<CTxOut>& vout, const std::string& holder)
{
    CAmount nPaid = 0;
    for (const CTxOut& out : vout)
        if (out.scriptPubKey.size() == holder.size() && std::equal(out.scriptPubKey.begin(), out.scriptPubKey.end(), (const unsigned char*)holder.data()))
            nPaid += out.nValue; // outputs are in range (CheckTransaction)
    return nPaid;
}

CScript ScriptFromBytes(const std::string& bytes)
{
    const unsigned char* p = (const unsigned char*)bytes.data();
    return CScript(p, p + bytes.size());
}

std::string GetAssetBaseScript(const CScript& script)
{
    int nBaseType;
    size_t nBaseSize;
    if (!script.GetAssetBase(nBaseType, nBaseSize))
        return "";
    return std::string(script.begin(), script.begin() + nBaseSize);
}

std::set<std::string> GetTollFreeBurnBases()
{
    std::set<std::string> bases;
    for (const std::string& address : {GetParams().GlobalBurnAddress(), GetParams().BurnMintAddress()}) {
        const CTxDestination dest = DecodeDestination(address);
        if (!IsValidDestination(dest))
            continue;
        const CScript script = GetScriptForDestination(dest);
        bases.emplace(script.begin(), script.end());
    }
    return bases;
}

bool IsHTLCTemplateScript(const CScript& script)
{
    std::vector<std::pair<opcodetype, std::vector<unsigned char>>> ops;
    CScript::const_iterator pc = script.begin();
    while (pc < script.end()) {
        opcodetype op;
        std::vector<unsigned char> data;
        if (!script.GetOp(pc, op, data))
            return false;
        ops.emplace_back(op, data);
    }
    if (ops.size() != 15)
        return false;
    // OP_INVALIDOPCODE marks the locktime
    static const opcodetype SISYPHUS[] = {OP_IF, OP_SIZE, (opcodetype)1, OP_EQUALVERIFY, OP_SHA256, (opcodetype)32, OP_EQUALVERIFY,
                                          (opcodetype)33, OP_ELSE, OP_INVALIDOPCODE, OP_CHECKLOCKTIMEVERIFY, OP_DROP, (opcodetype)33,
                                          OP_ENDIF, OP_CHECKSIG};
    static const opcodetype EVRLIGHT[] = {OP_SIZE, (opcodetype)1, OP_EQUALVERIFY, OP_SHA256, (opcodetype)32, OP_EQUAL, OP_IF,
                                          (opcodetype)33, OP_ELSE, OP_INVALIDOPCODE, OP_CHECKLOCKTIMEVERIFY, OP_DROP, (opcodetype)33,
                                          OP_ENDIF, OP_CHECKSIG};
    const opcodetype* want = ops[0].first == OP_IF ? SISYPHUS : EVRLIGHT;
    for (size_t i = 0; i < ops.size(); i++)
        if (i != 9 && ops[i].first != want[i])
            return false;
    if (ops[want == SISYPHUS ? 2 : 1].second != std::vector<unsigned char>(1, 32))
        return false;
    const opcodetype opLock = ops[9].first;
    if (opLock >= OP_1 && opLock <= OP_16)
        return true;
    if (opLock < 1 || opLock > 5)
        return false;
    try {
        return CScriptNum(ops[9].second, true, 5) > 0;
    } catch (const scriptnum_error&) {
        return false; // not minimal
    }
}

bool IsHTLCSpend(const std::string& base, const CScript& scriptSig)
{
    // P2SH base: OP_HASH160 <20> OP_EQUAL
    if (base.size() != 23 || (unsigned char)base[0] != OP_HASH160 || (unsigned char)base[1] != 0x14 || (unsigned char)base[22] != OP_EQUAL)
        return false;
    std::vector<unsigned char> last;
    CScript::const_iterator pc = scriptSig.begin();
    while (pc < scriptSig.end()) {
        opcodetype op;
        std::vector<unsigned char> data;
        if (!scriptSig.GetOp(pc, op, data) || op > OP_16)
            return false; // P2SH spends are push only
        last = data;
    }
    const CScript redeem(last.begin(), last.end());
    const uint160 hash = Hash160(last);
    return std::equal(hash.begin(), hash.end(), (const unsigned char*)base.data() + 2) && IsHTLCTemplateScript(redeem);
}

void GetTollAssetAmounts(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height,
                         std::vector<CTollAssetAmount>& vInputs, std::vector<CTollAssetAmount>& vTransfers)
{
    vInputs.clear();
    vTransfers.clear();
    for (const CTxIn& txin : tx.vin) {
        const Coin& coin = inputs.AccessCoin(txin.prevout);
        const bool fCoinAssetsV2 = IsAssetsV2Coin(coin.nHeight, nAssetsV2Height);
        CAssetOutputEntry data;
        if (coin.IsSpent() || !coin.IsAsset(fCoinAssetsV2) || !GetAssetData(coin.out.scriptPubKey, data, fCoinAssetsV2))
            continue;
        CTollAssetAmount in;
        in.name = data.assetName;
        in.nAmount = data.nAmount;
        in.base = GetAssetBaseScript(coin.out.scriptPubKey);
        in.fAnyBase = IsHTLCSpend(in.base, txin.scriptSig);
        vInputs.push_back(in);
    }
    const bool fAssetsV2 = nAssetsV2Height >= 0;
    for (const CTxOut& txout : tx.vout) {
        CAssetOutputEntry data;
        if (!GetAssetData(txout.scriptPubKey, data, fAssetsV2) || data.type != TX_TRANSFER_ASSET)
            continue;
        CTollAssetAmount out;
        out.name = data.assetName;
        out.nAmount = data.nAmount;
        out.base = GetAssetBaseScript(txout.scriptPubKey);
        vTransfers.push_back(out);
    }
}

bool CheckTxTolls(const CTransaction& tx, const CCoinsViewCache& inputs, int nAssetsV2Height, const TollLookup& lookup,
                  std::string& strReject, std::map<std::string, CAmount>* pRequired)
{
    std::vector<CTollAssetAmount> vInputs, vTransfers;
    GetTollAssetAmounts(tx, inputs, nAssetsV2Height, vInputs, vTransfers);
    std::map<std::string, CAmount> mapRequired;
    std::vector<CTxOut> vPrevouts;
    for (const CTxIn& txin : tx.vin)
        vPrevouts.push_back(inputs.AccessCoin(txin.prevout).out);
    const std::map<std::string, CAmount> mapNet = GetNetCoinByScript(tx.vout, vPrevouts);
    if (!GetRequiredTolls(vInputs, vTransfers, lookup, GetTollFreeBurnBases(), mapRequired, strReject, nullptr, &mapNet))
        return false;
    for (const auto& required : mapRequired) {
        if (GetTollPaid(tx.vout, required.first) < required.second) {
            strReject = "bad-txns-toll-insufficient";
            return false;
        }
    }
    if (pRequired)
        *pRequired = mapRequired;
    strReject.clear();
    return true;
}

bool AddTollOutputs(CMutableTransaction& mtx, const std::vector<CTxOut>& vPrevouts, const TollLookup& lookup, CAmount& nAdded,
                    std::string& strError, const std::vector<CScript>* pRedeemScripts, std::vector<CTollLine>* pLines)
{
    nAdded = 0;
    std::vector<CTollAssetAmount> vInputs, vTransfers;
    for (unsigned int i = 0; i < mtx.vin.size() && i < vPrevouts.size(); i++) {
        CAssetOutputEntry data;
        if (!GetAssetData(vPrevouts[i].scriptPubKey, data, true))
            continue;
        CTollAssetAmount in;
        in.name = data.assetName;
        in.nAmount = data.nAmount;
        in.base = GetAssetBaseScript(vPrevouts[i].scriptPubKey);
        if (pRedeemScripts && i < pRedeemScripts->size() && !(*pRedeemScripts)[i].empty()) {
            const CScript& redeem = (*pRedeemScripts)[i];
            in.fAnyBase = IsHTLCSpend(in.base, CScript() << std::vector<unsigned char>(redeem.begin(), redeem.end()));
        } else {
            in.fAnyBase = IsHTLCSpend(in.base, mtx.vin[i].scriptSig);
        }
        vInputs.push_back(in);
    }
    std::vector<unsigned int> vIndex;
    for (unsigned int i = 0; i < mtx.vout.size(); i++) {
        CAssetOutputEntry data;
        if (!GetAssetData(mtx.vout[i].scriptPubKey, data, true) || data.type != TX_TRANSFER_ASSET)
            continue;
        vTransfers.push_back({data.assetName, data.nAmount, GetAssetBaseScript(mtx.vout[i].scriptPubKey)});
        vIndex.push_back(i);
    }
    std::map<std::string, CAmount> mapRequired;
    const std::map<std::string, CAmount> mapNet = GetNetCoinByScript(mtx.vout, vPrevouts);
    if (!GetRequiredTolls(vInputs, vTransfers, lookup, GetTollFreeBurnBases(), mapRequired, strError, pLines, &mapNet)) {
        strError = "The tolls of this transaction are out of range";
        return false;
    }
    if (pLines)
        for (CTollLine& line : *pLines)
            line.nOutput = vIndex[line.nOutput]; // the index in the transaction
    for (const auto& required : mapRequired) {
        const CAmount nPaid = GetTollPaid(mtx.vout, required.first);
        if (nPaid >= required.second)
            continue;
        mtx.vout.emplace_back(required.second - nPaid, ScriptFromBytes(required.first));
        nAdded += required.second - nPaid;
    }
    strError.clear();
    return true;
}

bool OutputNeedsTolls(const CTxOut& out)
{
    int nBaseType, nLetter;
    if (!out.scriptPubKey.IsStrictAssetEnvelope(nBaseType, nLetter))
        return false;
    const unsigned char letter = out.scriptPubKey[nLetter];
    return (letter == 'Q' || letter == 'R') && (size_t)nLetter + 1 < out.scriptPubKey.size() &&
           out.scriptPubKey[nLetter + 1] == ASSET_TOLL_VERSION;
}

bool TransactionNeedsTolls(const CTransaction& tx)
{
    for (const CTxOut& out : tx.vout)
        if (OutputNeedsTolls(out))
            return true;
    return false;
}
