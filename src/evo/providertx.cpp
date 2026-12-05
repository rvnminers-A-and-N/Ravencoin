// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "evo/providertx.h"

#include "base58.h"
#include "script/standard.h"
#include "tinyformat.h"
#include "univalue.h"
#include "utilstrencodings.h"

namespace {
std::string PayoutString(const CScript& script)
{
    CTxDestination dest;
    if (ExtractDestination(script, dest)) return EncodeDestination(dest);
    return HexStr(script.begin(), script.end());
}
} // namespace

std::string CProRegTx::MakeSignString() const
{
    // The collateral key signs the hash of the whole payload (without vchSig), in signmessage format.
    return GetPayloadSignHash(*this).ToString();
}

std::string CProRegTx::ToString() const
{
    return strprintf("CProRegTx(nVersion=%d, collateralOutpoint=%s, addr=%s, nOperatorReward=%f, ownerAddress=%s, pubKeyOperator=%s, votingAddress=%s, scriptPayout=%s)",
        nVersion, collateralOutpoint.ToString(), addr.ToString(), (double)nOperatorReward / 100,
        EncodeDestination(keyIDOwner), pubKeyOperator.ToString(), EncodeDestination(keyIDVoting), PayoutString(scriptPayout));
}

void CProRegTx::ToJson(UniValue& obj) const
{
    obj.clear();
    obj.setObject();
    obj.push_back(Pair("version", nVersion));
    obj.push_back(Pair("collateralHash", collateralOutpoint.hash.ToString()));
    obj.push_back(Pair("collateralIndex", (int)collateralOutpoint.n));
    obj.push_back(Pair("service", addr.ToString()));
    obj.push_back(Pair("ownerAddress", EncodeDestination(keyIDOwner)));
    obj.push_back(Pair("votingAddress", EncodeDestination(keyIDVoting)));
    obj.push_back(Pair("payoutAddress", PayoutString(scriptPayout)));
    obj.push_back(Pair("pubKeyOperator", pubKeyOperator.ToString()));
    obj.push_back(Pair("operatorReward", (double)nOperatorReward / 100));
    obj.push_back(Pair("inputsHash", inputsHash.ToString()));
}

std::string CProUpServTx::ToString() const
{
    return strprintf("CProUpServTx(nVersion=%d, proTxHash=%s, addr=%s, operatorPayout=%s)",
        nVersion, proTxHash.ToString(), addr.ToString(), PayoutString(scriptOperatorPayout));
}

void CProUpServTx::ToJson(UniValue& obj) const
{
    obj.clear();
    obj.setObject();
    obj.push_back(Pair("version", nVersion));
    obj.push_back(Pair("proTxHash", proTxHash.ToString()));
    obj.push_back(Pair("service", addr.ToString()));
    if (!scriptOperatorPayout.empty()) obj.push_back(Pair("operatorPayoutAddress", PayoutString(scriptOperatorPayout)));
    obj.push_back(Pair("inputsHash", inputsHash.ToString()));
}

std::string CProUpRegTx::ToString() const
{
    return strprintf("CProUpRegTx(nVersion=%d, proTxHash=%s, pubKeyOperator=%s, votingAddress=%s, payoutAddress=%s)",
        nVersion, proTxHash.ToString(), pubKeyOperator.ToString(), EncodeDestination(keyIDVoting), PayoutString(scriptPayout));
}

void CProUpRegTx::ToJson(UniValue& obj) const
{
    obj.clear();
    obj.setObject();
    obj.push_back(Pair("version", nVersion));
    obj.push_back(Pair("proTxHash", proTxHash.ToString()));
    obj.push_back(Pair("votingAddress", EncodeDestination(keyIDVoting)));
    obj.push_back(Pair("payoutAddress", PayoutString(scriptPayout)));
    obj.push_back(Pair("pubKeyOperator", pubKeyOperator.ToString()));
    obj.push_back(Pair("inputsHash", inputsHash.ToString()));
}

std::string CProUpRevTx::ToString() const
{
    return strprintf("CProUpRevTx(nVersion=%d, proTxHash=%s, nReason=%d)", nVersion, proTxHash.ToString(), nReason);
}

void CProUpRevTx::ToJson(UniValue& obj) const
{
    obj.clear();
    obj.setObject();
    obj.push_back(Pair("version", nVersion));
    obj.push_back(Pair("proTxHash", proTxHash.ToString()));
    obj.push_back(Pair("reason", (int)nReason));
    obj.push_back(Pair("inputsHash", inputsHash.ToString()));
}
