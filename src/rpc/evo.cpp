// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// RPCs of native masternodes: bls (operator keys) and protx (provider transactions and the masternode list).

#include "base58.h"
#include "bls/bls.h"
#include "chainparams.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "evo/deterministicmns.h"
#include "evo/providertx.h"
#include "evo/specialtx.h"
#include "net.h"
#include "netbase.h"
#include "rpc/server.h"
#include "script/standard.h"
#include "txmempool.h"
#include "utilmoneystr.h"
#include "utilstrencodings.h"
#include "validation.h"

#ifdef ENABLE_WALLET
#include "wallet/coincontrol.h"
#include "wallet/fees.h"
#include "wallet/rpcwallet.h"
#include "wallet/wallet.h"
#endif

#include <univalue.h>

namespace {
UniValue BlsKeyJson(const CBLSSecretKey& sk)
{
    UniValue ret(UniValue::VOBJ);
    ret.push_back(Pair("secret", sk.ToString()));
    ret.push_back(Pair("public", sk.GetPublicKey().ToString()));
    ret.push_back(Pair("pop", sk.ProvePossession().ToString()));
    return ret;
}

CBLSSecretKey ParseBlsSecret(const UniValue& v, const std::string& name)
{
    CBLSSecretKey sk;
    if (!sk.SetHex(v.get_str())) throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be a valid BLS secret key", name));
    return sk;
}

CBLSPublicKey ParseBlsPublic(const UniValue& v, const std::string& name)
{
    CBLSPublicKey pk;
    if (!pk.SetHex(v.get_str())) throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be a valid BLS public key", name));
    return pk;
}

CBLSSignature ParseBlsSig(const UniValue& v, const std::string& name)
{
    CBLSSignature sig;
    if (!sig.SetHex(v.get_str())) throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be a valid BLS signature", name));
    return sig;
}

CKeyID ParseKeyIDAddress(const UniValue& v, const std::string& name)
{
    CTxDestination dest = DecodeDestination(v.get_str());
    const CKeyID* keyID = boost::get<CKeyID>(&dest);
    if (!keyID) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, strprintf("%s must be a P2PKH address, not %s", name, v.get_str()));
    return *keyID;
}

CScript ParsePayoutAddress(const UniValue& v, const std::string& name)
{
    CTxDestination dest = DecodeDestination(v.get_str());
    if (!IsValidDestination(dest)) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, strprintf("invalid %s: %s", name, v.get_str()));
    return GetScriptForDestination(dest);
}

CService ParseService(const UniValue& v)
{
    CService addr;
    if (!Lookup(v.get_str().c_str(), addr, 0, false) || addr.GetPort() == 0) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("invalid network address %s (ip:port)", v.get_str()));
    }
    return addr;
}

uint16_t ParseOperatorReward(const UniValue& v)
{
    double d = v.isNum() ? v.get_real() : atof(v.get_str().c_str());
    if (d < 0 || d > 100) throw JSONRPCError(RPC_INVALID_PARAMETER, "operatorReward must be between 0 and 100 (percent)");
    return (uint16_t)(d * 100 + 0.5);
}

uint256 ParseHash(const UniValue& v, const std::string& name)
{
    std::string s = v.get_str();
    if (s.size() != 64 || !IsHex(s)) throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("%s must be a 64 character hex string", name));
    return uint256S(s);
}

std::string SendSpecialTx(const CMutableTransaction& mtx)
{
    CTransactionRef tx = MakeTransactionRef(mtx);
    CValidationState state;
    bool fMissingInputs = false;
    {
        LOCK(cs_main);
        if (!AcceptToMemoryPool(mempool, state, tx, &fMissingInputs, nullptr, false, maxTxFee)) {
            if (fMissingInputs) throw JSONRPCError(RPC_TRANSACTION_ERROR, "Missing inputs");
            throw JSONRPCError(RPC_TRANSACTION_REJECTED, strprintf("%i: %s", state.GetRejectCode(), state.GetRejectReason()));
        }
    }
    if (g_connman) {
        CInv inv(MSG_TX, tx->GetHash());
        g_connman->ForEachNode([&inv](CNode* pnode) { pnode->PushInventory(inv); });
    }
    return tx->GetHash().GetHex();
}

#ifdef ENABLE_WALLET
/**
 * Fund a special transaction from the wallet. A transaction without outputs gets a small output to a new wallet
 * address. The payload output must already be there with its final size (inputsHash is a fixed-size field); the
 * change goes after it. Inputs are not signed.
 */
void FundSpecialTx(CWallet* pwallet, CMutableTransaction& tx, const COutPoint* pLockedCollateral = nullptr)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    int nSelf = -1;
    if (tx.vout.empty()) {
        CPubKey key;
        if (!pwallet->GetKeyFromPool(key)) throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, "Error: Keypool ran out, please call keypoolrefill first");
        tx.vout.emplace_back(COIN / 100, GetScriptForDestination(key.GetID()));
        nSelf = 0;
    }
    bool fLocked = false;
    if (pLockedCollateral && !pwallet->IsLockedCoin(pLockedCollateral->hash, pLockedCollateral->n)) {
        pwallet->LockCoin(*pLockedCollateral);
        fLocked = true;
    }
    CAmount nFee;
    int nChangePos = tx.vout.size();
    std::string strFailReason;
    CCoinControl coinControl;
    bool ok = pwallet->FundTransaction(tx, nFee, nChangePos, strFailReason, false, {}, coinControl);
    if (fLocked) pwallet->UnlockCoin(*pLockedCollateral);
    if (!ok) throw JSONRPCError(RPC_WALLET_INSUFFICIENT_FUNDS, strFailReason);
    // The payload output is an ordinary output here, so the fee already pays for it.
    (void)nSelf;
}

void SignSpecialTx(CWallet* pwallet, CMutableTransaction& tx)
{
    AssertLockHeld(pwallet->cs_wallet);
    if (!pwallet->SignTransaction(tx)) throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign the transaction's inputs");
}

CWallet* EnsureWallet(const JSONRPCRequest& request)
{
    CWallet* const pwallet = GetWalletForJSONRPCRequest(request);
    if (!EnsureWalletIsAvailable(pwallet, false)) throw JSONRPCError(RPC_METHOD_NOT_FOUND, "Method not found (wallet disabled)");
    EnsureWalletIsUnlocked(pwallet);
    return pwallet;
}

CProRegTx MakeProRegTx(const JSONRPCRequest& request, int nFirst)
{
    // ipAndPort ownerAddress operatorPubKey operatorPoP votingAddress operatorReward payoutAddress
    const UniValue& p = request.params;
    CProRegTx ptx;
    ptx.addr = ParseService(p[nFirst]);
    ptx.keyIDOwner = ParseKeyIDAddress(p[nFirst + 1], "ownerAddress");
    ptx.pubKeyOperator = ParseBlsPublic(p[nFirst + 2], "operatorPubKey");
    ptx.sigPoP = ParseBlsSig(p[nFirst + 3], "operatorPoP");
    if (!ptx.sigPoP.VerifyPossession(ptx.pubKeyOperator)) throw JSONRPCError(RPC_INVALID_PARAMETER, "operatorPoP is not the proof of possession of operatorPubKey");
    ptx.keyIDVoting = p[nFirst + 4].get_str().empty() ? ptx.keyIDOwner : ParseKeyIDAddress(p[nFirst + 4], "votingAddress");
    ptx.nOperatorReward = ParseOperatorReward(p[nFirst + 5]);
    ptx.scriptPayout = ParsePayoutAddress(p[nFirst + 6], "payoutAddress");
    return ptx;
}

UniValue protx_register_fund(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 9) {
        throw std::runtime_error(
            "protx register_fund \"collateralAddress\" \"ipAndPort\" \"ownerAddress\" \"operatorPubKey\" \"operatorPoP\" \"votingAddress\" operatorReward \"payoutAddress\"\n"
            "\nRegister a masternode with a new collateral output in the same transaction, funded by this wallet.\n"
            "\nArguments:\n"
            "1. \"collateralAddress\"  (string, required) P2PKH address that receives the collateral\n"
            "2. \"ipAndPort\"          (string, required) the masternode's address, ip:port\n"
            "3. \"ownerAddress\"       (string, required) P2PKH address of the owner key (keep it in this wallet)\n"
            "4. \"operatorPubKey\"     (string, required) BLS public key of the operator (bls generate)\n"
            "5. \"operatorPoP\"        (string, required) proof of possession of the operator key (bls generate)\n"
            "6. \"votingAddress\"      (string, required) P2PKH address of the voting key, \"\" for the owner address\n"
            "7. operatorReward         (numeric, required) the operator's share in percent, 0 to 100\n"
            "8. \"payoutAddress\"      (string, required) address that receives the masternode's payouts\n"
            "\nResult:\n"
            "\"txid\"                  (string) the ProRegTx hash, which is the masternode's proTxHash\n"
            + HelpExampleCli("protx", "register_fund \"<collateral>\" \"1.2.3.4:8767\" \"<owner>\" \"<blspub>\" \"<pop>\" \"\" 0 \"<payout>\""));
    }
    CWallet* pwallet = EnsureWallet(request);
    const Consensus::Params& params = GetParams().GetConsensus();
    CProRegTx ptx = MakeProRegTx(request, 2);
    CTxDestination collateralDest = DecodeDestination(request.params[1].get_str());
    if (!boost::get<CKeyID>(&collateralDest)) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "collateralAddress must be a P2PKH address");
    ptx.collateralOutpoint = COutPoint(uint256(), 0);

    LOCK2(cs_main, pwallet->cs_wallet);
    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_REGISTER);
    tx.vout.emplace_back(params.nMasternodeCollateral, GetScriptForDestination(collateralDest));
    SetTxPayload(tx, ptx); // final size: inputsHash is a fixed-size field
    FundSpecialTx(pwallet, tx);
    for (uint32_t i = 0; i < tx.vout.size(); i++) {
        if (tx.vout[i].nValue == params.nMasternodeCollateral && tx.vout[i].scriptPubKey == GetScriptForDestination(collateralDest)) {
            ptx.collateralOutpoint.n = i;
            break;
        }
    }
    ptx.inputsHash = CalcTxInputsHash(tx);
    SetTxPayload(tx, ptx);
    SignSpecialTx(pwallet, tx);
    return SendSpecialTx(tx);
}

UniValue protx_register_prepare(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 10) {
        throw std::runtime_error(
            "protx register_prepare \"collateralHash\" collateralIndex \"ipAndPort\" \"ownerAddress\" \"operatorPubKey\" \"operatorPoP\" \"votingAddress\" operatorReward \"payoutAddress\"\n"
            "\nPrepare a ProRegTx that uses an existing collateral output. Sign the returned message with the collateral\n"
            "address (signmessage) and pass the transaction and the signature to protx register_submit.\n"
            "\nArguments: 1. collateralHash, 2. collateralIndex, then as protx register_fund from ipAndPort on.\n"
            "\nResult:\n"
            "{ \"tx\": hex, \"collateralAddress\": address, \"signMessage\": message to sign }\n");
    }
    CWallet* pwallet = EnsureWallet(request);
    const Consensus::Params& params = GetParams().GetConsensus();
    CProRegTx ptx = MakeProRegTx(request, 3);
    int nIndex = request.params[2].isNum() ? request.params[2].get_int() : atoi(request.params[2].get_str());
    if (nIndex < 0) throw JSONRPCError(RPC_INVALID_PARAMETER, "invalid collateralIndex");
    ptx.collateralOutpoint = COutPoint(ParseHash(request.params[1], "collateralHash"), (uint32_t)nIndex);

    LOCK2(cs_main, pwallet->cs_wallet);
    Coin coin;
    if (!pcoinsTip->GetCoin(ptx.collateralOutpoint, coin) || coin.IsSpent()) throw JSONRPCError(RPC_INVALID_PARAMETER, "collateral not found or spent");
    if (coin.out.nValue != params.nMasternodeCollateral) throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("collateral must be exactly %s", FormatMoney(params.nMasternodeCollateral)));
    CTxDestination collateralDest;
    if (!ExtractDestination(coin.out.scriptPubKey, collateralDest) || !boost::get<CKeyID>(&collateralDest)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, "collateral must be a P2PKH output");
    }
    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_REGISTER);
    ptx.vchSig.assign(65, 0); // a compact signature has 65 bytes
    SetTxPayload(tx, ptx);
    FundSpecialTx(pwallet, tx, &ptx.collateralOutpoint);
    ptx.inputsHash = CalcTxInputsHash(tx);
    ptx.vchSig.clear();
    SetTxPayload(tx, ptx);

    UniValue ret(UniValue::VOBJ);
    ret.push_back(Pair("tx", EncodeHexTx(tx)));
    ret.push_back(Pair("collateralAddress", EncodeDestination(collateralDest)));
    ret.push_back(Pair("signMessage", ptx.MakeSignString()));
    return ret;
}

UniValue protx_register_submit(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 3) {
        throw std::runtime_error(
            "protx register_submit \"tx\" \"sig\"\n"
            "\nSign the inputs of a transaction from protx register_prepare, add the collateral signature and send it.\n"
            "\nArguments:\n"
            "1. \"tx\"   (string, required) the transaction from protx register_prepare\n"
            "2. \"sig\"  (string, required) signmessage's base64 signature of signMessage by the collateral address\n"
            "\nResult:\n"
            "\"txid\"    (string) the proTxHash\n");
    }
    CWallet* pwallet = EnsureWallet(request);
    CMutableTransaction tx;
    if (!DecodeHexTx(tx, request.params[1].get_str())) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "TX decode failed");
    if (tx.GetSpecialType() != TRANSACTION_PROVIDER_REGISTER) throw JSONRPCError(RPC_INVALID_PARAMETER, "not a ProRegTx");
    CProRegTx ptx;
    if (!GetTxPayload(tx, ptx)) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "invalid ProRegTx payload");
    if (!ptx.vchSig.empty()) throw JSONRPCError(RPC_INVALID_PARAMETER, "the payload is already signed");
    bool fInvalid = false;
    ptx.vchSig = DecodeBase64(request.params[2].get_str().c_str(), &fInvalid);
    if (fInvalid || ptx.vchSig.size() != 65) throw JSONRPCError(RPC_INVALID_PARAMETER, "malformed signature");
    SetTxPayload(tx, ptx);
    LOCK2(cs_main, pwallet->cs_wallet);
    SignSpecialTx(pwallet, tx);
    return SendSpecialTx(tx);
}

UniValue protx_update_service(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 4 || request.params.size() > 5) {
        throw std::runtime_error(
            "protx update_service \"proTxHash\" \"ipAndPort\" \"operatorKey\" ( \"operatorPayoutAddress\" )\n"
            "\nUpdate a masternode's address (and the operator payout); also revives a masternode that dropped out of the\n"
            "signing sets. The fee is paid by this wallet.\n"
            "\nArguments:\n"
            "1. \"proTxHash\"              (string, required) the masternode\n"
            "2. \"ipAndPort\"              (string, required) the new address, ip:port\n"
            "3. \"operatorKey\"            (string, required) the operator's BLS secret key\n"
            "4. \"operatorPayoutAddress\"  (string, optional) payout address of the operator's share\n"
            "\nResult:\n"
            "\"txid\"                      (string)\n");
    }
    CWallet* pwallet = EnsureWallet(request);
    CProUpServTx ptx;
    ptx.proTxHash = ParseHash(request.params[1], "proTxHash");
    ptx.addr = ParseService(request.params[2]);
    CBLSSecretKey sk = ParseBlsSecret(request.params[3], "operatorKey");
    if (request.params.size() > 4 && !request.params[4].get_str().empty()) ptx.scriptOperatorPayout = ParsePayoutAddress(request.params[4], "operatorPayoutAddress");

    LOCK2(cs_main, pwallet->cs_wallet);
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    const CDeterministicMN* mn = list.Get(ptx.proTxHash);
    if (!mn) throw JSONRPCError(RPC_INVALID_PARAMETER, "masternode not found");
    if (mn->state.pubKeyOperator != sk.GetPublicKey()) throw JSONRPCError(RPC_INVALID_PARAMETER, "operatorKey is not the masternode's operator key");
    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_UPDATE_SERVICE);
    SetTxPayload(tx, ptx);
    FundSpecialTx(pwallet, tx);
    ptx.inputsHash = CalcTxInputsHash(tx);
    ptx.sig = sk.Sign(GetPayloadSignHash(ptx), BLSDomain::OPERATOR);
    SetTxPayload(tx, ptx);
    SignSpecialTx(pwallet, tx);
    return SendSpecialTx(tx);
}

UniValue protx_update_registrar(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 6) {
        throw std::runtime_error(
            "protx update_registrar \"proTxHash\" \"operatorPubKey\" \"operatorPoP\" \"votingAddress\" \"payoutAddress\"\n"
            "\nThe owner changes the operator key, the voting address or the payout address. \"\" keeps a value (for the\n"
            "operator key: give both operatorPubKey and operatorPoP or neither). The owner key must be in this wallet.\n"
            "A new operator key takes the masternode out of the signing sets until the operator sends protx update_service.\n"
            "\nResult:\n"
            "\"txid\"   (string)\n");
    }
    CWallet* pwallet = EnsureWallet(request);
    uint256 proTxHash = ParseHash(request.params[1], "proTxHash");

    LOCK2(cs_main, pwallet->cs_wallet);
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    const CDeterministicMN* mn = list.Get(proTxHash);
    if (!mn) throw JSONRPCError(RPC_INVALID_PARAMETER, "masternode not found");
    CProUpRegTx ptx;
    ptx.proTxHash = proTxHash;
    ptx.pubKeyOperator = mn->state.pubKeyOperator;
    ptx.keyIDVoting = mn->state.keyIDVoting;
    ptx.scriptPayout = mn->state.scriptPayout;
    if (!request.params[2].get_str().empty()) {
        ptx.pubKeyOperator = ParseBlsPublic(request.params[2], "operatorPubKey");
        ptx.sigPoP = ParseBlsSig(request.params[3], "operatorPoP");
        if (!ptx.sigPoP.VerifyPossession(ptx.pubKeyOperator)) throw JSONRPCError(RPC_INVALID_PARAMETER, "operatorPoP is not the proof of possession of operatorPubKey");
    }
    if (!request.params[4].get_str().empty()) ptx.keyIDVoting = ParseKeyIDAddress(request.params[4], "votingAddress");
    if (!request.params[5].get_str().empty()) ptx.scriptPayout = ParsePayoutAddress(request.params[5], "payoutAddress");
    CKey ownerKey;
    if (!pwallet->GetKey(mn->state.keyIDOwner, ownerKey)) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "the owner key is not in this wallet");

    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_UPDATE_REGISTRAR);
    ptx.vchSig.assign(65, 0);
    SetTxPayload(tx, ptx);
    FundSpecialTx(pwallet, tx);
    ptx.inputsHash = CalcTxInputsHash(tx);
    if (!ownerKey.SignCompact(GetPayloadSignHash(ptx), ptx.vchSig)) throw JSONRPCError(RPC_WALLET_ERROR, "failed to sign with the owner key");
    SetTxPayload(tx, ptx);
    SignSpecialTx(pwallet, tx);
    return SendSpecialTx(tx);
}

UniValue protx_revoke(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() < 3 || request.params.size() > 4) {
        throw std::runtime_error(
            "protx revoke \"proTxHash\" \"operatorKey\" ( reason )\n"
            "\nThe operator revokes its key: the masternode stops signing until the owner sets a new operator key.\n"
            "\nArguments:\n"
            "1. \"proTxHash\"    (string, required)\n"
            "2. \"operatorKey\"  (string, required) the operator's BLS secret key\n"
            "3. reason           (numeric, optional) 0 not specified, 1 end of service, 2 compromised keys, 3 change of keys\n"
            "\nResult:\n"
            "\"txid\"            (string)\n");
    }
    CWallet* pwallet = EnsureWallet(request);
    CProUpRevTx ptx;
    ptx.proTxHash = ParseHash(request.params[1], "proTxHash");
    CBLSSecretKey sk = ParseBlsSecret(request.params[2], "operatorKey");
    if (request.params.size() > 3) {
        int r = request.params[3].isNum() ? request.params[3].get_int() : atoi(request.params[3].get_str());
        if (r < 0 || r > CProUpRevTx::REASON_LAST) throw JSONRPCError(RPC_INVALID_PARAMETER, "invalid reason");
        ptx.nReason = (uint16_t)r;
    }
    LOCK2(cs_main, pwallet->cs_wallet);
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    const CDeterministicMN* mn = list.Get(ptx.proTxHash);
    if (!mn) throw JSONRPCError(RPC_INVALID_PARAMETER, "masternode not found");
    if (mn->state.pubKeyOperator != sk.GetPublicKey()) throw JSONRPCError(RPC_INVALID_PARAMETER, "operatorKey is not the masternode's operator key");
    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_UPDATE_REVOKE);
    SetTxPayload(tx, ptx);
    FundSpecialTx(pwallet, tx);
    ptx.inputsHash = CalcTxInputsHash(tx);
    ptx.sig = sk.Sign(GetPayloadSignHash(ptx), BLSDomain::OPERATOR);
    SetTxPayload(tx, ptx);
    SignSpecialTx(pwallet, tx);
    return SendSpecialTx(tx);
}
#endif // ENABLE_WALLET

UniValue protx_list(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() > 2) {
        throw std::runtime_error(
            "protx list ( detailed )\n"
            "\nThe masternode list at the tip.\n"
            "\nArguments:\n"
            "1. detailed  (boolean, optional, default false) full entries instead of proTxHashes\n");
    }
    bool fDetailed = request.params.size() > 1 && (request.params[1].isBool() ? request.params[1].get_bool() : request.params[1].get_str() == "true");
    LOCK(cs_main);
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    UniValue ret(UniValue::VARR);
    for (const auto& p : list.mnMap) {
        if (fDetailed) {
            UniValue o;
            p.second.ToJson(o);
            ret.push_back(o);
        } else {
            ret.push_back(p.first.ToString());
        }
    }
    return ret;
}

UniValue protx_info(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 2) {
        throw std::runtime_error(
            "protx info \"proTxHash\"\n"
            "\nOne masternode list entry at the tip.\n");
    }
    uint256 proTxHash = ParseHash(request.params[1], "proTxHash");
    LOCK(cs_main);
    CDeterministicMNList list = deterministicMNManager->GetListAtTip();
    const CDeterministicMN* mn = list.Get(proTxHash);
    if (!mn) throw JSONRPCError(RPC_INVALID_PARAMETER, "masternode not found");
    UniValue o;
    mn->ToJson(o);
    return o;
}

/**
 * Sign the operator payload of a funded ProUpServTx or ProUpRevTx built outside the wallet (a template: the payload
 * output holds the payload with a zero inputsHash and a zero signature, then fundrawtransaction adds the inputs and
 * the change). The inputs must be final: inputsHash commits to them. Sign the inputs afterwards.
 */
UniValue protx_sign_operator(const JSONRPCRequest& request)
{
    if (request.fHelp || request.params.size() != 3) {
        throw std::runtime_error(
            "protx sign_operator \"hexstring\" \"operatorKey\"\n"
            "\nSet inputsHash and the operator signature in the payload of a funded ProUpServTx or ProUpRevTx.\n"
            "The payload output keeps its size, so the fee from fundrawtransaction still holds. Sign the inputs afterwards\n"
            "with signrawtransaction.\n"
            "\nArguments:\n"
            "1. \"hexstring\"    (string, required) the funded transaction\n"
            "2. \"operatorKey\"  (string, required) the operator's BLS secret key\n"
            "\nResult:\n"
            "\"hex\"             (string) the transaction with the signed payload\n");
    }
    CMutableTransaction tx;
    if (!DecodeHexTx(tx, request.params[1].get_str())) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "TX decode failed");
    if (tx.vin.empty()) throw JSONRPCError(RPC_INVALID_PARAMETER, "the transaction has no inputs: fund it first");
    CBLSSecretKey sk = ParseBlsSecret(request.params[2], "operatorKey");
    uint256 inputsHash = CalcTxInputsHash(tx);
    if (tx.GetSpecialType() == TRANSACTION_PROVIDER_UPDATE_SERVICE) {
        CProUpServTx ptx;
        if (!GetTxPayload(tx, ptx)) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "invalid ProUpServTx payload");
        ptx.inputsHash = inputsHash;
        ptx.sig = sk.Sign(GetPayloadSignHash(ptx), BLSDomain::OPERATOR);
        SetTxPayload(tx, ptx);
    } else if (tx.GetSpecialType() == TRANSACTION_PROVIDER_UPDATE_REVOKE) {
        CProUpRevTx ptx;
        if (!GetTxPayload(tx, ptx)) throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "invalid ProUpRevTx payload");
        ptx.inputsHash = inputsHash;
        ptx.sig = sk.Sign(GetPayloadSignHash(ptx), BLSDomain::OPERATOR);
        SetTxPayload(tx, ptx);
    } else {
        throw JSONRPCError(RPC_INVALID_PARAMETER, "not a ProUpServTx or ProUpRevTx");
    }
    return EncodeHexTx(tx);
}

UniValue protx(const JSONRPCRequest& request)
{
    std::string command = request.params.size() > 0 ? request.params[0].get_str() : "";
#ifdef ENABLE_WALLET
    if (command == "register_fund") return protx_register_fund(request);
    if (command == "register_prepare") return protx_register_prepare(request);
    if (command == "register_submit") return protx_register_submit(request);
    if (command == "update_service") return protx_update_service(request);
    if (command == "update_registrar") return protx_update_registrar(request);
    if (command == "revoke") return protx_revoke(request);
#endif
    if (command == "sign_operator") return protx_sign_operator(request);
    if (command == "list") return protx_list(request);
    if (command == "info") return protx_info(request);
    throw std::runtime_error(
        "protx \"command\" ...\n"
        "\nNative masternodes: provider transactions and the masternode list.\n"
        "\nCommands:\n"
#ifdef ENABLE_WALLET
        "  register_fund     register with a new collateral output funded by this wallet\n"
        "  register_prepare  prepare a registration with an existing collateral output\n"
        "  register_submit   sign and send a prepared registration\n"
        "  update_service    the operator updates the address (and revives a dropped masternode)\n"
        "  update_registrar  the owner changes the operator key, the voting key or the payout\n"
        "  revoke            the operator revokes its key\n"
#endif
        "  sign_operator     sign the operator payload of a funded ProUpServTx or ProUpRevTx template\n"
        "  list              the masternode list\n"
        "  info              one masternode\n");
}

UniValue bls_rpc(const JSONRPCRequest& request)
{
    std::string command = request.params.size() > 0 ? request.params[0].get_str() : "";
    if (command == "generate" && !request.fHelp && request.params.size() == 1) {
        return BlsKeyJson(CBLSSecretKey::MakeNew());
    }
    if (command == "fromsecret" && !request.fHelp && request.params.size() == 2) {
        return BlsKeyJson(ParseBlsSecret(request.params[1], "secret"));
    }
    throw std::runtime_error(
        "bls \"command\" ...\n"
        "\nBLS12-381 operator keys of native masternodes.\n"
        "\nCommands:\n"
        "  generate               a new key: { \"secret\", \"public\", \"pop\" } (pop: the proof of possession a registration needs)\n"
        "  fromsecret \"secret\"    the public key and the proof of possession of a secret key\n");
}
} // namespace

static const CRPCCommand commands[] =
{ //  category              name                      actor (function)         argNames
  //  --------------------- ------------------------  -----------------------  ----------
    { "evo",                "protx",                  &protx,                  {"command","arg1","arg2","arg3","arg4","arg5","arg6","arg7","arg8","arg9"} },
    { "evo",                "bls",                    &bls_rpc,                  {"command","arg1"} },
};

void RegisterEvoRPCCommands(CRPCTable& t)
{
    for (unsigned int vcidx = 0; vcidx < ARRAYLEN(commands); vcidx++) t.appendCommand(commands[vcidx].name, &commands[vcidx]);
}
