// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "chainparams.h"
#include "coins.h"
#include "consensus/validation.h"
#include "evo/deterministicmns.h"
#include "evo/providertx.h"
#include "evo/specialtx.h"
#include "key.h"
#include "netbase.h"
#include "script/standard.h"
#include "streams.h"
#include "test/test_raven.h"
#include "validation.h"

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(evo_tests, BasicTestingSetup)

namespace {
struct MNKeys {
    CKey owner;
    CBLSSecretKey op;
    CKey collateral;
};

MNKeys NewKeys()
{
    MNKeys k;
    k.owner.MakeNewKey(true);
    k.collateral.MakeNewKey(true);
    k.op = CBLSSecretKey::MakeNew();
    return k;
}

CService Addr(int port)
{
    CService a;
    Lookup("127.0.0.1", a, port, false);
    return a;
}

/** A ProRegTx with an internal collateral output (index 0) spending a made-up input. */
CMutableTransaction MakeProRegTx(const MNKeys& k, const Consensus::Params& params, int port, unsigned char inputSeed)
{
    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_REGISTER);
    uint256 prev;
    memset(prev.begin(), inputSeed, 32);
    tx.vin.emplace_back(COutPoint(prev, 0));
    tx.vout.emplace_back(params.nMasternodeCollateral, GetScriptForDestination(k.collateral.GetPubKey().GetID()));
    CProRegTx ptx;
    ptx.collateralOutpoint = COutPoint(uint256(), 0);
    ptx.addr = Addr(port);
    ptx.keyIDOwner = k.owner.GetPubKey().GetID();
    ptx.pubKeyOperator = k.op.GetPublicKey();
    ptx.keyIDVoting = ptx.keyIDOwner;
    ptx.scriptPayout = GetScriptForDestination(k.owner.GetPubKey().GetID());
    ptx.sigPoP = k.op.ProvePossession();
    ptx.inputsHash = CalcTxInputsHash(tx);
    SetTxPayload(tx, ptx);
    return tx;
}

CMutableTransaction MakeProUpServTx(const uint256& proTxHash, const CBLSSecretKey& op, int port, unsigned char inputSeed)
{
    CMutableTransaction tx;
    tx.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_UPDATE_SERVICE);
    uint256 prev;
    memset(prev.begin(), inputSeed, 32);
    tx.vin.emplace_back(COutPoint(prev, 1));
    CProUpServTx ptx;
    ptx.proTxHash = proTxHash;
    ptx.addr = Addr(port);
    ptx.inputsHash = CalcTxInputsHash(tx);
    ptx.sig = op.Sign(GetPayloadSignHash(ptx), BLSDomain::OPERATOR);
    SetTxPayload(tx, ptx);
    return tx;
}

std::string Reject(const CMutableTransaction& tx, const CCoinsViewCache& view, const Consensus::Params& params, CDeterministicMNList& list)
{
    CValidationState state;
    if (CheckAndApplySpecialTx(CTransaction(tx), 100, &view, params, list, state)) return "";
    return state.GetRejectReason();
}
} // namespace

BOOST_AUTO_TEST_CASE(special_tx_serialization)
{
    BOOST_CHECK_EQUAL(GetSpecialTxType(MakeSpecialTxVersion(TRANSACTION_PROVIDER_REGISTER)), TRANSACTION_PROVIDER_REGISTER);
    BOOST_CHECK_EQUAL(GetSpecialTxType(3), TRANSACTION_NORMAL);
    BOOST_CHECK_EQUAL(GetSpecialTxType(2), TRANSACTION_NORMAL);
    BOOST_CHECK_EQUAL(GetSpecialTxType(MakeSpecialTxVersion(4) - 1), TRANSACTION_NORMAL); // low half 2
    const auto chainParams = CreateChainParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = chainParams->GetConsensus();
    MNKeys k = NewKeys();
    CMutableTransaction mtx = MakeProRegTx(k, params, 18444, 1);
    CTransaction tx(mtx);
    BOOST_CHECK(!tx.vExtraPayload.empty());

    // round trip: the payload is the data of an OP_RETURN output, so it is part of the txid
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << tx;
    CMutableTransaction back;
    ss >> back;
    BOOST_CHECK(ss.empty());
    BOOST_CHECK(CTransaction(back).vExtraPayload == tx.vExtraPayload);
    BOOST_CHECK_EQUAL(CountSpecialTxPayloadOutputs(tx.vout), 1);
    // the ordinary serialization: nothing follows nLockTime (nodes without the deployment parse it)
    CMutableTransaction asNormal = mtx;
    asNormal.nVersion = 2;
    BOOST_CHECK_EQUAL(::GetSerializeSize(CTransaction(asNormal), SER_NETWORK, PROTOCOL_VERSION), ::GetSerializeSize(tx, SER_NETWORK, PROTOCOL_VERSION));
    BOOST_CHECK(CTransaction(asNormal).vExtraPayload.empty());
    BOOST_CHECK(CTransaction(back).GetHash() == tx.GetHash());
    CMutableTransaction other = mtx;
    std::vector<unsigned char> changed = GetTxPayloadBytes(other);
    changed.back() ^= 1;
    SetTxPayloadBytes(other, changed);
    BOOST_CHECK_EQUAL(other.vout.size(), mtx.vout.size());
    BOOST_CHECK(CTransaction(other).GetHash() != tx.GetHash());

    // a normal version 3 transaction carries no payload
    CMutableTransaction plain = mtx;
    plain.nVersion = 3;
    CDataStream ss2(SER_NETWORK, PROTOCOL_VERSION);
    ss2 << plain;
    CMutableTransaction plainBack;
    ss2 >> plainBack;
    BOOST_CHECK(CTransaction(plainBack).vExtraPayload.empty());

    // payload round trip
    CProRegTx ptx;
    BOOST_CHECK(GetTxPayload(tx, ptx));
    BOOST_CHECK(ptx.pubKeyOperator == k.op.GetPublicKey());
    BOOST_CHECK(ptx.sigPoP.VerifyPossession(ptx.pubKeyOperator));
    CProUpServTx wrong;
    BOOST_CHECK(!GetTxPayload(tx, wrong)); // trailing or missing bytes are refused

    // the sign hash leaves the signature out
    CProUpServTx up;
    up.proTxHash = tx.GetHash();
    uint256 h1 = GetPayloadSignHash(up);
    up.sig = k.op.Sign(h1, BLSDomain::OPERATOR);
    BOOST_CHECK(GetPayloadSignHash(up) == h1);
    up.addr = Addr(1);
    BOOST_CHECK(GetPayloadSignHash(up) != h1);
}

BOOST_AUTO_TEST_CASE(special_tx_rules)
{
    const auto chainParams = CreateChainParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = chainParams->GetConsensus();
    CCoinsView base;
    CCoinsViewCache view(&base);
    CDeterministicMNList list;

    MNKeys a = NewKeys(), b = NewKeys();
    CMutableTransaction regA = MakeProRegTx(a, params, 20001, 1);
    BOOST_CHECK_EQUAL(Reject(regA, view, params, list), "");
    BOOST_CHECK_EQUAL(list.size(), 1U);
    const CDeterministicMN* mnA = list.Get(CTransaction(regA).GetHash());
    BOOST_REQUIRE(mnA);
    BOOST_CHECK(mnA->collateralOutpoint == COutPoint(CTransaction(regA).GetHash(), 0));
    BOOST_CHECK(mnA->IsValidForSigning());

    // duplicates of owner key, operator key and address are refused
    CMutableTransaction dupAddr = MakeProRegTx(b, params, 20001, 2);
    BOOST_CHECK_EQUAL(Reject(dupAddr, view, params, list), "bad-protx-dup-addr");
    MNKeys c = b;
    c.op = a.op;
    BOOST_CHECK_EQUAL(Reject(MakeProRegTx(c, params, 20002, 3), view, params, list), "bad-protx-dup-operator-key");
    c = b;
    c.owner = a.owner;
    BOOST_CHECK_EQUAL(Reject(MakeProRegTx(c, params, 20003, 4), view, params, list), "bad-protx-dup-owner-key");

    // wrong collateral, wrong proof of possession, wrong inputs hash
    CMutableTransaction bad = MakeProRegTx(b, params, 20004, 5);
    bad.vout[0].nValue -= 1;
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-protx-collateral-amount");
    bad = MakeProRegTx(b, params, 20004, 5);
    {
        CProRegTx p;
        GetTxPayload(CTransaction(bad), p);
        p.sigPoP = a.op.ProvePossession();
        SetTxPayload(bad, p);
    }
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-protx-pop");
    bad = MakeProRegTx(b, params, 20004, 5);
    bad.vin[0].prevout.n = 7;
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-protx-inputs-hash");
    bad = MakeProRegTx(b, params, 20004, 5);
    {
        std::vector<unsigned char> longer = GetTxPayloadBytes(bad);
        longer.push_back(0);
        SetTxPayloadBytes(bad, longer);
    }
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-protx-payload");
    // the payload output: exactly one, value 0
    bad = MakeProRegTx(b, params, 20004, 5);
    bad.vout.push_back(bad.vout.back());
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-txns-payload-multiple");
    bad = MakeProRegTx(b, params, 20004, 5);
    bad.vout.back().nValue = 1;
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-txns-payload-value");
    bad = MakeProRegTx(b, params, 20004, 5);
    bad.vout.pop_back();
    BOOST_CHECK_EQUAL(Reject(bad, view, params, list), "bad-txns-payload-missing");

    CMutableTransaction regB = MakeProRegTx(b, params, 20004, 5);
    BOOST_CHECK_EQUAL(Reject(regB, view, params, list), "");
    BOOST_CHECK_EQUAL(list.size(), 2U);

    // service update: operator signature, address uniqueness
    uint256 hashA = CTransaction(regA).GetHash();
    BOOST_CHECK_EQUAL(Reject(MakeProUpServTx(hashA, b.op, 20010, 9), view, params, list), "bad-protx-sig");
    BOOST_CHECK_EQUAL(Reject(MakeProUpServTx(hashA, a.op, 20004, 9), view, params, list), "bad-protx-dup-addr");
    BOOST_CHECK_EQUAL(Reject(MakeProUpServTx(uint256S("01"), a.op, 20010, 9), view, params, list), "bad-protx-hash");
    BOOST_CHECK_EQUAL(Reject(MakeProUpServTx(hashA, a.op, 20010, 9), view, params, list), "");
    BOOST_CHECK(list.Get(hashA)->state.addr == Addr(20010));
    BOOST_CHECK_EQUAL(list.Get(hashA)->state.nLastServiceHeight, 100);

    // revocation by the operator, then no further service updates
    CMutableTransaction rev;
    rev.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_UPDATE_REVOKE);
    rev.vin.emplace_back(COutPoint(uint256S("02"), 0));
    CProUpRevTx prev;
    prev.proTxHash = hashA;
    prev.nReason = CProUpRevTx::REASON_TERMINATION_OF_SERVICE;
    prev.inputsHash = CalcTxInputsHash(rev);
    prev.sig = a.op.Sign(GetPayloadSignHash(prev), BLSDomain::OPERATOR);
    SetTxPayload(rev, prev);
    BOOST_CHECK_EQUAL(Reject(rev, view, params, list), "");
    BOOST_CHECK(!list.Get(hashA)->IsValidForSigning());
    BOOST_CHECK_EQUAL(Reject(rev, view, params, list), "bad-protx-already-revoked");
    BOOST_CHECK_EQUAL(Reject(MakeProUpServTx(hashA, a.op, 20011, 10), view, params, list), "bad-protx-revoked");

    // the owner sets a new operator key: revocation is cleared, and the masternode waits for a service update
    CMutableTransaction upreg;
    upreg.nVersion = MakeSpecialTxVersion(TRANSACTION_PROVIDER_UPDATE_REGISTRAR);
    upreg.vin.emplace_back(COutPoint(uint256S("03"), 0));
    CBLSSecretKey newOp = CBLSSecretKey::MakeNew();
    CProUpRegTx pur;
    pur.proTxHash = hashA;
    pur.pubKeyOperator = newOp.GetPublicKey();
    pur.sigPoP = newOp.ProvePossession();
    pur.keyIDVoting = a.owner.GetPubKey().GetID();
    pur.scriptPayout = GetScriptForDestination(a.owner.GetPubKey().GetID());
    pur.inputsHash = CalcTxInputsHash(upreg);
    CMutableTransaction upregBad = upreg;
    BOOST_CHECK(b.owner.SignCompact(GetPayloadSignHash(pur), pur.vchSig));
    SetTxPayload(upregBad, pur);
    BOOST_CHECK_EQUAL(Reject(upregBad, view, params, list), "bad-protx-sig");
    BOOST_CHECK(a.owner.SignCompact(GetPayloadSignHash(pur), pur.vchSig));
    SetTxPayload(upreg, pur);
    BOOST_CHECK_EQUAL(Reject(upreg, view, params, list), "");
    BOOST_CHECK(list.Get(hashA)->state.pubKeyOperator == newOp.GetPublicKey());
    BOOST_CHECK_EQUAL(list.Get(hashA)->state.nRevokedHeight, -1);
    BOOST_CHECK(!list.Get(hashA)->IsValidForSigning());
    BOOST_CHECK_EQUAL(Reject(MakeProUpServTx(hashA, newOp, 20012, 11), view, params, list), "");
    BOOST_CHECK(list.Get(hashA)->IsValidForSigning());

    // unknown types are refused
    CMutableTransaction unknown = regB;
    unknown.nVersion = MakeSpecialTxVersion(9);
    BOOST_CHECK_EQUAL(Reject(unknown, view, params, list), "bad-txns-type");
}

BOOST_AUTO_TEST_CASE(external_collateral)
{
    const auto chainParams = CreateChainParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = chainParams->GetConsensus();
    CCoinsView base;
    CCoinsViewCache view(&base);
    CDeterministicMNList list;
    MNKeys k = NewKeys();
    COutPoint collateral(uint256S("aa"), 1);
    view.AddCoin(collateral, Coin(CTxOut(params.nMasternodeCollateral, GetScriptForDestination(k.collateral.GetPubKey().GetID())), 1, false), false);

    CMutableTransaction tx = MakeProRegTx(k, params, 20100, 20);
    CProRegTx ptx;
    BOOST_CHECK(GetTxPayload(CTransaction(tx), ptx));
    tx.vout.clear(); // drop the internal collateral; SetTxPayload adds the payload output back
    ptx.collateralOutpoint = collateral;
    SetTxPayload(tx, ptx);
    BOOST_CHECK_EQUAL(Reject(tx, view, params, list), "bad-protx-sig");

    CHashWriter ss(SER_GETHASH, 0);
    ss << strMessageMagic << ptx.MakeSignString();
    BOOST_CHECK(k.collateral.SignCompact(ss.GetHash(), ptx.vchSig));
    SetTxPayload(tx, ptx);
    BOOST_CHECK_EQUAL(Reject(tx, view, params, list), "");
    BOOST_CHECK(list.GetByCollateral(collateral));
    // the same collateral cannot register twice
    MNKeys k2 = NewKeys();
    CMutableTransaction tx2 = MakeProRegTx(k2, params, 20101, 21);
    CProRegTx ptx2;
    GetTxPayload(CTransaction(tx2), ptx2);
    tx2.vout.clear();
    ptx2.collateralOutpoint = collateral;
    CHashWriter ss2(SER_GETHASH, 0);
    ss2 << strMessageMagic << ptx2.MakeSignString();
    k.collateral.SignCompact(ss2.GetHash(), ptx2.vchSig);
    SetTxPayload(tx2, ptx2);
    BOOST_CHECK_EQUAL(Reject(tx2, view, params, list), "bad-protx-collateral-reuse");
}

BOOST_AUTO_TEST_CASE(list_undo)
{
    const auto chainParams = CreateChainParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = chainParams->GetConsensus();
    CCoinsView base;
    CCoinsViewCache view(&base);
    CDeterministicMNList l0;
    l0.blockHash = uint256S("10");
    l0.nHeight = 10;
    std::vector<MNKeys> keys;
    for (int i = 0; i < 3; i++) {
        keys.push_back(NewKeys());
        CValidationState st;
        BOOST_CHECK(CheckAndApplySpecialTx(CTransaction(MakeProRegTx(keys[i], params, 21000 + i, 30 + i)), 10, &view, params, l0, st));
    }
    CDeterministicMNList l1 = l0;
    l1.blockHash = uint256S("11");
    l1.nHeight = 11;
    MNKeys extra = NewKeys();
    CValidationState st;
    BOOST_CHECK(CheckAndApplySpecialTx(CTransaction(MakeProRegTx(extra, params, 21010, 40)), 11, &view, params, l1, st));
    // a spent collateral and a revocation, both of entries that exist in l0
    auto it0 = l0.mnMap.begin();
    l1.mnMap.erase(it0->first);
    l1.mnMap[std::next(it0)->first].state.nRevokedHeight = 11;

    CDeterministicMNListUndo undo = MakeListUndo(l0, l1);
    BOOST_CHECK_EQUAL(undo.vAdded.size(), 1U);
    BOOST_CHECK_EQUAL(undo.vChanged.size(), 2U);
    CDataStream ss(SER_DISK, CLIENT_VERSION);
    ss << undo;
    CDeterministicMNListUndo undo2;
    ss >> undo2;
    CDeterministicMNList back = l1;
    ApplyListUndo(back, undo2);
    BOOST_CHECK(back.blockHash == l0.blockHash);
    BOOST_CHECK_EQUAL(back.nHeight, 10);
    BOOST_CHECK(::SerializeHash(back) == ::SerializeHash(l0));
    BOOST_CHECK(MakeListUndo(l0, l0).IsEmpty());
}

BOOST_AUTO_TEST_CASE(signing_set)
{
    const auto chainParams = CreateChainParams(CBaseChainParams::REGTEST);
    const Consensus::Params& params = chainParams->GetConsensus();
    CCoinsView base;
    CCoinsViewCache view(&base);
    CDeterministicMNList list;
    for (int i = 0; i < 12; i++) {
        CValidationState st;
        CTransaction tx(MakeProRegTx(NewKeys(), params, 22000 + i, 50 + i));
        bool ok = CheckAndApplySpecialTx(tx, 1, &view, params, list, st);
        std::string why = st.GetRejectReason();
        BOOST_CHECK_MESSAGE(ok, why);
    }
    uint256 base1 = uint256S("1234"), base2 = uint256S("5678");
    std::vector<CDeterministicMN> s1 = ComputeSigningSet(list, base1), s1b = ComputeSigningSet(list, base1), s2 = ComputeSigningSet(list, base2);
    BOOST_CHECK_EQUAL(s1.size(), 12U);
    bool same = true, sameOrder = true;
    for (size_t i = 0; i < s1.size(); i++) {
        same &= s1[i].proTxHash == s1b[i].proTxHash;
        sameOrder &= s1[i].proTxHash == s2[i].proTxHash;
    }
    BOOST_CHECK(same);       // deterministic
    BOOST_CHECK(!sameOrder); // another base block shuffles the order
    // revoked and dropped masternodes do not sign
    list.mnMap.begin()->second.state.nRevokedHeight = 5;
    std::next(list.mnMap.begin())->second.state.nDroppedHeight = 5;
    BOOST_CHECK_EQUAL(ComputeSigningSet(list, base1).size(), 10U);

    // periods and base heights
    BOOST_CHECK_EQUAL(ChainLockBaseHeight(23), -1);
    BOOST_CHECK_EQUAL(ChainLockBaseHeight(24), 16);
    BOOST_CHECK_EQUAL(ChainLockBaseHeight(47), 16);
    BOOST_CHECK_EQUAL(ChainLockBaseHeight(48), 40);
    BOOST_CHECK(IsChainLockBaseHeight(16));
    BOOST_CHECK(IsChainLockBaseHeight(40));
    BOOST_CHECK(!IsChainLockBaseHeight(24));
    BOOST_CHECK(!IsChainLockBaseHeight(0));
}

BOOST_AUTO_TEST_SUITE_END()
