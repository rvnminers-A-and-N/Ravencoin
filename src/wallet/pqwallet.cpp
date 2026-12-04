// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// pq_v2 wallet support (docs/proposals/pq-outputs.md section 7): keys derived
// from the HD seed, two-leaf outputs (ML-DSA-44 and the SLH-DSA-SHA2-128s
// backup), only the leaf hashes stored, signing by deriving the key again.

#include "wallet/wallet.h"

#include "chainparams.h"
#include "crypto/mldsa.h"
#include "crypto/slhdsa.h"
#include "pqkey.h"
#include "random.h"
#include "script/pq.h"
#include "support/cleanse.h"
#include "util.h"
#include "utiltime.h"
#include "wallet/pqderivation.h"
#include "wallet/walletdb.h"

namespace {

struct PQLeafKeys {
    CPQKey mldsa;
    std::vector<unsigned char> mldsaPub;
    SecureVector slhSecret;
    std::vector<unsigned char> slhPub;
};

/** Derive both leaf keys of output nIndex; fSlh = false skips the (slower) SLH-DSA key */
bool DeriveLeafKeys(const SecureVector& seed, uint32_t nIndex, bool fMl, bool fSlh, PQLeafKeys& out, std::string& error)
{
    const uint32_t coinType = GetParams().ExtCoinType();
    if (fMl) {
        SecureVector mlSeed;
        if (!pqderivation::DeriveSeed(seed.data(), seed.size(), coinType, nIndex, mlSeed) || !out.mldsa.SetSeed(mlSeed.data())) {
            error = "ML-DSA-44 key derivation failed";
            return false;
        }
        out.mldsaPub = out.mldsa.GetPubKey().GetVch();
    }
    if (fSlh) {
        SecureVector slhSeed;
        out.slhSecret.assign(slhdsa::SECRETKEY_BYTES, 0);
        out.slhPub.assign(slhdsa::PUBLICKEY_BYTES, 0);
        if (!pqderivation::DeriveSlhSeed(seed.data(), seed.size(), coinType, nIndex, slhSeed) ||
            !slhdsa::KeyGen(out.slhPub.data(), out.slhSecret.data(), slhSeed.data())) {
            error = "SLH-DSA-SHA2-128s key derivation failed";
            return false;
        }
    }
    return true;
}

} // namespace

void CWallet::LoadPQKey(const uint256& program, const CPQKeyMetadata& meta)
{
    AssertLockHeld(cs_wallet);
    mapPQKeys[program] = meta;
    // The P2SH-wrapped form of the program (assets to PQ holders) is recognised through the redeem script
    CCryptoKeyStore::AddCScript(PQRedeemScript(program));
}

bool CWallet::HavePQProgram(const uint256& program) const
{
    LOCK(cs_wallet);
    return mapPQKeys.count(program) > 0;
}

CScript CWallet::PQRedeemScript(const uint256& program)
{
    return GetScriptForWitnessV2PQ(program);
}

uint32_t CWallet::PQKeysDerived() const
{
    AssertLockHeld(cs_wallet);
    return (uint32_t)mapPQKeys.size();
}

uint32_t CWallet::PQKeysUsed() const
{
    AssertLockHeld(cs_wallet);
    uint32_t n = 0;
    for (const auto& item : mapPQKeys)
        if (item.second.fUsed)
            n = std::max(n, item.second.nIndex + 1);
    return n;
}

bool CWallet::GetPQWalletSeed(SecureVector& seedOut, std::string& error) const
{
    AssertLockHeld(cs_wallet);
    if (!IsHDEnabled()) {
        error = "Post-quantum keys need an HD wallet (they are derived from its seed)";
        return false;
    }
    if (IsLocked()) {
        error = "Please enter the wallet passphrase with walletpassphrase first (post-quantum keys are derived from the seed).";
        return false;
    }
    if (hdChain.IsBip44()) {
        if (g_vchSeed.empty()) {
            error = "The wallet's BIP39 seed is not available";
            return false;
        }
        seedOut.assign(g_vchSeed.begin(), g_vchSeed.end());
        return true;
    }
    CKey seed;
    if (!GetKey(hdChain.seed_id, seed)) {
        error = "The wallet's HD seed is not available";
        return false;
    }
    seedOut.assign(seed.begin(), seed.end());
    return true;
}

int CWallet::DerivePQKeys(uint32_t nUpTo, std::string& error)
{
    AssertLockHeld(cs_wallet);
    uint32_t nHave = PQKeysDerived();
    if (nUpTo <= nHave)
        return 0;
    SecureVector seed;
    if (!GetPQWalletSeed(seed, error))
        return -1;

    CWalletDB walletdb(*dbw);
    int nAdded = 0;
    for (uint32_t i = nHave; i < nUpTo; i++) {
        PQLeafKeys keys;
        if (!DeriveLeafKeys(seed, i, true, true, keys, error))
            return -1;
        CPQKeyMetadata meta;
        meta.nIndex = i;
        meta.leafMLDSA = pq::LeafHash(pq::SCHEME_MLDSA44, keys.mldsaPub);
        meta.leafSLHDSA = pq::LeafHash(pq::SCHEME_SLHDSA_SHA2_128S, keys.slhPub);
        meta.nCreateTime = GetTime();
        const uint256 program = pq::BranchHash(meta.leafMLDSA, meta.leafSLHDSA);
        if (!walletdb.WritePQKey(program, meta)) {
            error = "Writing the post-quantum key to the wallet file failed";
            return -1;
        }
        if (!walletdb.WriteCScript(Hash160(PQRedeemScript(program)), PQRedeemScript(program))) {
            error = "Writing the post-quantum redeem script to the wallet file failed";
            return -1;
        }
        LoadPQKey(program, meta);
        nAdded++;
    }
    // Rescans must start no later than the first PQ key
    UpdateTimeFirstKey(GetTime());
    return nAdded;
}

bool CWallet::GetNewPQProgram(uint256& programOut, std::string& error)
{
    AssertLockHeld(cs_wallet);
    const uint32_t nNext = PQKeysUsed();
    if (DerivePQKeys(nNext + 1 + PQ_LOOKAHEAD, error) < 0)
        return false;
    for (auto& item : mapPQKeys) {
        if (item.second.nIndex == nNext) {
            item.second.fUsed = true;
            CWalletDB(*dbw).WritePQKey(item.first, item.second);
            programOut = item.first;
            return true;
        }
    }
    error = "Post-quantum key not found";
    return false;
}

bool CWallet::PQRootOfScript(const CScript& scriptPubKey, uint256& root) const
{
    AssertLockHeld(cs_wallet);
    int version;
    std::vector<unsigned char> program;
    CScript script = scriptPubKey;
    if (scriptPubKey.IsPayToScriptHash() || scriptPubKey.IsP2SHAssetScript()) {
        CScript redeem;
        if (!GetCScript(CScriptID(uint160(std::vector<unsigned char>(scriptPubKey.begin() + 2, scriptPubKey.begin() + 22))), redeem))
            return false;
        script = redeem;
    }
    if (!script.IsWitnessProgram(version, program) || version != pq::WITNESS_VERSION || program.size() != pq::PROGRAM_SIZE)
        return false;
    memcpy(root.begin(), program.data(), 32);
    return true;
}

bool CWallet::IsMinePQScript(const CScript& scriptPubKey) const
{
    AssertLockHeld(cs_wallet);
    uint256 root;
    return !mapPQKeys.empty() && PQRootOfScript(scriptPubKey, root) && mapPQKeys.count(root);
}

bool CWallet::PeekNewPQProgram(uint256& programOut, std::string& error)
{
    AssertLockHeld(cs_wallet);
    const uint32_t nNext = PQKeysUsed();
    if (DerivePQKeys(nNext + 1 + PQ_LOOKAHEAD, error) < 0)
        return false;
    for (const auto& item : mapPQKeys) {
        if (item.second.nIndex == nNext) {
            programOut = item.first;
            return true;
        }
    }
    error = "Post-quantum key not found";
    return false;
}

void CWallet::MarkPQOutputUsed(const CScript& scriptPubKey)
{
    AssertLockHeld(cs_wallet);
    if (mapPQKeys.empty())
        return;
    uint256 root;
    if (!PQRootOfScript(scriptPubKey, root))
        return;
    auto it = mapPQKeys.find(root);
    if (it == mapPQKeys.end() || it->second.fUsed)
        return;
    // Everything up to this index counts as handed out, like the keypool
    const uint32_t nIndex = it->second.nIndex;
    CWalletDB walletdb(*dbw);
    for (auto& item : mapPQKeys) {
        if (item.second.nIndex <= nIndex && !item.second.fUsed) {
            item.second.fUsed = true;
            walletdb.WritePQKey(item.first, item.second);
        }
    }
    std::string error;
    if (!IsLocked() && DerivePQKeys(nIndex + 1 + PQ_LOOKAHEAD, error) < 0)
        LogPrintf("%s: could not derive more post-quantum keys: %s\n", __func__, error);
}

bool CWallet::SignPQ(const uint256& program, const uint256& msg, std::vector<std::vector<unsigned char> >& stackOut) const
{
    LOCK(cs_wallet);
    auto it = mapPQKeys.find(program);
    if (it == mapPQKeys.end())
        return false;
    const CPQKeyMetadata& meta = it->second;
    std::string error;
    SecureVector seed;
    if (!GetPQWalletSeed(seed, error))
        return false;

    const std::string& context = pq::SignatureContext();
    if (context.empty())
        return false;
    // -pqsignscheme=slhdsa spends through the backup leaf (normally only if ML-DSA is ever broken)
    const bool fBackup = PQSignsWithBackupLeaf();

    PQLeafKeys keys;
    if (!DeriveLeafKeys(seed, meta.nIndex, !fBackup, fBackup, keys, error)) {
        LogPrintf("%s: %s\n", __func__, error);
        return false;
    }

    std::vector<unsigned char> sig, pub, control;
    if (!fBackup) {
        pub = keys.mldsaPub;
        if (pq::LeafHash(pq::SCHEME_MLDSA44, pub) != meta.leafMLDSA)
            return false;
        if (!keys.mldsa.Sign(msg, sig, (const unsigned char*)context.data(), context.size()))
            return false;
        control.push_back(pq::SCHEME_MLDSA44);
        control.insert(control.end(), meta.leafSLHDSA.begin(), meta.leafSLHDSA.end());
    } else {
        pub = keys.slhPub;
        if (pq::LeafHash(pq::SCHEME_SLHDSA_SHA2_128S, pub) != meta.leafSLHDSA)
            return false;
        sig.assign(slhdsa::SIGNATURE_BYTES, 0);
        unsigned char addrnd[slhdsa::N];
        GetStrongRandBytes(addrnd, sizeof(addrnd));
        bool ok = slhdsa::Sign(sig.data(), msg.begin(), 32, (const unsigned char*)context.data(), context.size(),
                               keys.slhSecret.data(), addrnd);
        if (!ok)
            return false;
        control.push_back(pq::SCHEME_SLHDSA_SHA2_128S);
        control.insert(control.end(), meta.leafMLDSA.begin(), meta.leafMLDSA.end());
    }
    stackOut.clear();
    stackOut.push_back(sig);
    stackOut.push_back(pub);
    stackOut.push_back(control);
    return true;
}

bool CWallet::PQSignsWithBackupLeaf() const
{
    return gArgs.GetArg("-pqsignscheme", "mldsa44") == "slhdsa";
}
