// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_BLS_BLS_H
#define RAVEN_BLS_BLS_H

// BLS12-381 signatures for native masternodes (operator keys and ChainLocks), on top of blst.
//
// Scheme: public keys in G1 (48 bytes compressed), signatures in G2 (96 bytes compressed), the IETF
// "proof of possession" ciphersuite. Rogue-key attacks on aggregate signatures are closed by a proof of
// possession that every operator key carries in its registration (consensus checks it there).
//
// Every use has its own domain separation tag (BLSDomain), so a signature made for one use never verifies
// for another. Messages are 32-byte hashes made by the caller.

#include "serialize.h"
#include "uint256.h"

#include <array>
#include <string>
#include <vector>

namespace bls {
static const size_t SECRET_KEY_SIZE = 32;
static const size_t PUBLIC_KEY_SIZE = 48;
static const size_t SIGNATURE_SIZE = 96;
} // namespace bls

/** What a signature is for: each value has its own domain separation tag. */
enum class BLSDomain {
    CHAINLOCK,  //!< ChainLock signatures and signature shares
    OPERATOR,   //!< operator signatures in special transactions (ProUpServTx, ProUpRevTx)
    POP,        //!< proof of possession of an operator key
};

/** The domain separation tag of a use. */
std::string BLSDomainTag(BLSDomain domain);

class CBLSSignature;

/** A BLS12-381 public key (G1 point, 48 bytes compressed). Default-constructed keys are invalid. */
class CBLSPublicKey
{
    std::array<unsigned char, bls::PUBLIC_KEY_SIZE> data;
    bool fValid;

public:
    CBLSPublicKey();

    /** Set from 48 compressed bytes; valid only for a point on the curve, in G1 and not the identity. */
    bool SetBytes(const unsigned char* p, size_t len);
    bool SetBytes(const std::vector<unsigned char>& v) { return SetBytes(v.data(), v.size()); }
    bool SetHex(const std::string& hex);
    std::vector<unsigned char> ToBytes() const { return std::vector<unsigned char>(data.begin(), data.end()); }
    std::string ToString() const;
    bool IsValid() const { return fValid; }
    const unsigned char* begin() const { return data.data(); }
    const unsigned char* end() const { return data.data() + data.size(); }
    uint256 GetHash() const;

    /** Sum of the keys. Invalid if the list is empty or a key is invalid. */
    static CBLSPublicKey Aggregate(const std::vector<CBLSPublicKey>& keys);

    friend bool operator==(const CBLSPublicKey& a, const CBLSPublicKey& b) { return a.data == b.data; }
    friend bool operator!=(const CBLSPublicKey& a, const CBLSPublicKey& b) { return a.data != b.data; }
    friend bool operator<(const CBLSPublicKey& a, const CBLSPublicKey& b) { return a.data < b.data; }

    template <typename Stream>
    void Serialize(Stream& s) const { s.write((const char*)data.data(), data.size()); }
    template <typename Stream>
    void Unserialize(Stream& s)
    {
        std::array<unsigned char, bls::PUBLIC_KEY_SIZE> buf;
        s.read((char*)buf.data(), buf.size());
        SetBytes(buf.data(), buf.size());
        data = buf; // keep the bytes even when invalid, so the object re-serialises unchanged
    }
};

/** A BLS12-381 signature (G2 point, 96 bytes compressed). Default-constructed signatures are invalid. */
class CBLSSignature
{
    std::array<unsigned char, bls::SIGNATURE_SIZE> data;
    bool fValid;

public:
    CBLSSignature();

    /** Set from 96 compressed bytes; valid only for a point on the curve, in G2 and not the identity. */
    bool SetBytes(const unsigned char* p, size_t len);
    bool SetBytes(const std::vector<unsigned char>& v) { return SetBytes(v.data(), v.size()); }
    bool SetHex(const std::string& hex);
    std::vector<unsigned char> ToBytes() const { return std::vector<unsigned char>(data.begin(), data.end()); }
    std::string ToString() const;
    bool IsValid() const { return fValid; }
    /** The all-zero placeholder, used before a payload is signed. */
    bool IsNull() const;

    /** Check this signature on msgHash under key and domain. */
    bool Verify(const CBLSPublicKey& key, const uint256& msgHash, BLSDomain domain) const;
    /** Check a signature of all keys on the same message: one pairing check against the sum of the keys. */
    bool VerifySameMessage(const std::vector<CBLSPublicKey>& keys, const uint256& msgHash, BLSDomain domain) const;
    /** Check that this is the proof of possession of key. */
    bool VerifyPossession(const CBLSPublicKey& key) const;

    /** Sum of the signatures. Invalid if the list is empty or a signature is invalid. */
    static CBLSSignature Aggregate(const std::vector<CBLSSignature>& sigs);

    friend bool operator==(const CBLSSignature& a, const CBLSSignature& b) { return a.data == b.data; }
    friend bool operator!=(const CBLSSignature& a, const CBLSSignature& b) { return a.data != b.data; }

    template <typename Stream>
    void Serialize(Stream& s) const { s.write((const char*)data.data(), data.size()); }
    template <typename Stream>
    void Unserialize(Stream& s)
    {
        std::array<unsigned char, bls::SIGNATURE_SIZE> buf;
        s.read((char*)buf.data(), buf.size());
        SetBytes(buf.data(), buf.size());
        data = buf;
    }
};

/** A BLS12-381 secret key (32-byte big-endian scalar). The memory is wiped on destruction. */
class CBLSSecretKey
{
    std::array<unsigned char, bls::SECRET_KEY_SIZE> data;
    bool fValid;

public:
    CBLSSecretKey();
    ~CBLSSecretKey();
    CBLSSecretKey(const CBLSSecretKey&) = default;
    CBLSSecretKey& operator=(const CBLSSecretKey&) = default;

    /** Derive a key from at least 32 bytes of seed material (the IETF KeyGen). */
    static CBLSSecretKey FromSeed(const unsigned char* ikm, size_t len);
    /** A new random key. */
    static CBLSSecretKey MakeNew();

    /** Set from a 32-byte big-endian scalar; valid only for 0 < key < r. */
    bool SetBytes(const unsigned char* p, size_t len);
    bool SetBytes(const std::vector<unsigned char>& v) { return SetBytes(v.data(), v.size()); }
    bool SetHex(const std::string& hex);
    std::string ToString() const;
    bool IsValid() const { return fValid; }

    CBLSPublicKey GetPublicKey() const;
    CBLSSignature Sign(const uint256& msgHash, BLSDomain domain) const;
    /** The proof of possession: this key's signature on its own public key, in the POP domain. */
    CBLSSignature ProvePossession() const;
};

#endif // RAVEN_BLS_BLS_H
