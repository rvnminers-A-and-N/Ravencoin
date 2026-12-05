// Copyright (c) 2018-2026 The Dash Core developers
// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_EVO_PROVIDERTX_H
#define RAVEN_EVO_PROVIDERTX_H

// Masternode provider transactions (the payloads of DIP3), adapted for native masternodes.
// Differences from Dash: ProRegTx and ProUpRegTx carry a proof of possession of the operator key (sigPoP), because
// ChainLocks aggregate plain BLS signatures; operator keys are BLS12-381 G1 keys in the IETF PoP ciphersuite.

#include "bls/bls.h"
#include "netaddress.h"
#include "primitives/transaction.h"
#include "pubkey.h"
#include "script/script.h"
#include "serialize.h"
#include "uint256.h"

#include <string>
#include <vector>

class UniValue;

/** ProRegTx: registers a masternode. */
class CProRegTx
{
public:
    static const uint16_t CURRENT_VERSION = 1;

    uint16_t nVersion{CURRENT_VERSION};
    uint16_t nType{0};                  //!< only 0 (regular masternode)
    uint16_t nMode{0};                  //!< only 0
    COutPoint collateralOutpoint{uint256(), (uint32_t)-1}; //!< a null hash means: output n of this transaction
    CService addr;
    CKeyID keyIDOwner;
    CBLSPublicKey pubKeyOperator;
    CKeyID keyIDVoting;
    uint16_t nOperatorReward{0};        //!< in 1/100 percent, 0..10000
    CScript scriptPayout;
    uint256 inputsHash;                 //!< replay protection: the hash of this transaction's inputs
    CBLSSignature sigPoP;               //!< proof of possession of pubKeyOperator
    std::vector<unsigned char> vchSig;  //!< external collateral only: the collateral key's message signature

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nVersion);
        READWRITE(nType);
        READWRITE(nMode);
        READWRITE(collateralOutpoint);
        READWRITE(addr);
        READWRITE(keyIDOwner);
        READWRITE(pubKeyOperator);
        READWRITE(keyIDVoting);
        READWRITE(nOperatorReward);
        READWRITE(*(CScriptBase*)(&scriptPayout));
        READWRITE(inputsHash);
        READWRITE(sigPoP);
        if (!(s.GetType() & SER_GETHASH)) {
            READWRITE(vchSig);
        }
    }

    /** The message the collateral key signs (signmessage format) when the collateral is outside this transaction. */
    std::string MakeSignString() const;
    std::string ToString() const;
    void ToJson(UniValue& obj) const;
};

/** ProUpServTx: the operator updates the service address and the operator payout; revives a dropped masternode. */
class CProUpServTx
{
public:
    static const uint16_t CURRENT_VERSION = 1;

    uint16_t nVersion{CURRENT_VERSION};
    uint256 proTxHash;
    CService addr;
    CScript scriptOperatorPayout;
    uint256 inputsHash;
    CBLSSignature sig;                  //!< operator key, domain OPERATOR, over the hash of the payload without sig

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nVersion);
        READWRITE(proTxHash);
        READWRITE(addr);
        READWRITE(*(CScriptBase*)(&scriptOperatorPayout));
        READWRITE(inputsHash);
        if (!(s.GetType() & SER_GETHASH)) {
            READWRITE(sig);
        }
    }

    std::string ToString() const;
    void ToJson(UniValue& obj) const;
};

/** ProUpRegTx: the owner changes the operator key, the voting key or the payout. */
class CProUpRegTx
{
public:
    static const uint16_t CURRENT_VERSION = 1;

    uint16_t nVersion{CURRENT_VERSION};
    uint256 proTxHash;
    uint16_t nMode{0};
    CBLSPublicKey pubKeyOperator;
    CKeyID keyIDVoting;
    CScript scriptPayout;
    uint256 inputsHash;
    CBLSSignature sigPoP;               //!< proof of possession of pubKeyOperator
    std::vector<unsigned char> vchSig;  //!< owner key, compact signature over the hash of the payload without vchSig

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nVersion);
        READWRITE(proTxHash);
        READWRITE(nMode);
        READWRITE(pubKeyOperator);
        READWRITE(keyIDVoting);
        READWRITE(*(CScriptBase*)(&scriptPayout));
        READWRITE(inputsHash);
        READWRITE(sigPoP);
        if (!(s.GetType() & SER_GETHASH)) {
            READWRITE(vchSig);
        }
    }

    std::string ToString() const;
    void ToJson(UniValue& obj) const;
};

/** ProUpRevTx: the operator revokes its key (the masternode stops signing until the owner sets a new operator key). */
class CProUpRevTx
{
public:
    static const uint16_t CURRENT_VERSION = 1;

    enum {
        REASON_NOT_SPECIFIED = 0,
        REASON_TERMINATION_OF_SERVICE = 1,
        REASON_COMPROMISED_KEYS = 2,
        REASON_CHANGE_OF_KEYS = 3,
        REASON_LAST = REASON_CHANGE_OF_KEYS
    };

    uint16_t nVersion{CURRENT_VERSION};
    uint256 proTxHash;
    uint16_t nReason{REASON_NOT_SPECIFIED};
    uint256 inputsHash;
    CBLSSignature sig;                  //!< operator key, domain OPERATOR

    ADD_SERIALIZE_METHODS;

    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action)
    {
        READWRITE(nVersion);
        READWRITE(proTxHash);
        READWRITE(nReason);
        READWRITE(inputsHash);
        if (!(s.GetType() & SER_GETHASH)) {
            READWRITE(sig);
        }
    }

    std::string ToString() const;
    void ToJson(UniValue& obj) const;
};

/** The hash a payload's signature covers: the payload serialised without its signature. */
template <typename T>
uint256 GetPayloadSignHash(const T& payload)
{
    CHashWriter hw(SER_GETHASH, 0);
    hw << payload;
    return hw.GetHash();
}

#endif // RAVEN_EVO_PROVIDERTX_H
