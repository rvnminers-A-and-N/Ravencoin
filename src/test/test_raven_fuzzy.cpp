// Copyright (c) 2009-2016 The Bitcoin Core developers
// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include "config/raven-config.h"
#endif

#include "consensus/merkle.h"
#include "primitives/block.h"
#include "script/script.h"
#include "addrman.h"
#include "chain.h"
#include "coins.h"
#include "compressor.h"
#include "net.h"
#include "protocol.h"
#include "psbt.h"
#include "streams.h"
#include "undo.h"
#include "version.h"
#include "pubkey.h"
#include "base58.h"
#include "bech32.h"
#include "chainparams.h"
#include "primitives/transaction.h"
#include "script/interpreter.h"
#include "script/pq.h"
#include "script/standard.h"

#include <stdint.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

enum TEST_ID
{
    CBLOCK_DESERIALIZE = 0,
    CTRANSACTION_DESERIALIZE,
    CBLOCKLOCATOR_DESERIALIZE,
    CBLOCKMERKLEROOT,
    CADDRMAN_DESERIALIZE,
    CBLOCKHEADER_DESERIALIZE,
    CBANENTRY_DESERIALIZE,
    CTXUNDO_DESERIALIZE,
    CBLOCKUNDO_DESERIALIZE,
    CCOINS_DESERIALIZE,
    CNETADDR_DESERIALIZE,
    CSERVICE_DESERIALIZE,
    CMESSAGEHEADER_DESERIALIZE,
    CADDRESS_DESERIALIZE,
    CINV_DESERIALIZE,
    CBLOOMFILTER_DESERIALIZE,
    CDISKBLOCKINDEX_DESERIALIZE,
    CTXOUTCOMPRESSOR_DESERIALIZE,
    CPSBT_DESERIALIZE,
    PQ_WITNESS_VERIFY,     // pq_v2 witness: [mode][32-byte program][serialized witness stack]
    PQ_CONTROL_TREE,       // pq_v2 leaf/branch/control byte: [scheme][sibling 32][pubkey...]
    PQ_BECH32M_ADDRESS,    // Bech32m and PQ address strings: [network][string]
    TEST_ID_END
};

bool read_stdin(std::vector<uint8_t> &data)
{
    uint8_t buffer[1024];
    ssize_t length = 0;
    while ((length = read(STDIN_FILENO, buffer, 1024)) > 0)
    {
        data.insert(data.end(), buffer, buffer + length);

        if (data.size() > (1 << 20)) return false;
    }
    return length == 0;
}

// pq_v2 fuzz targets. None of them may find a spend that verifies (that would be a forgery), and decoding
// must round-trip.
static const unsigned int PQ_FUZZ_FLAGS = SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_PQ_V2;

static bool PQVerify(const CScriptWitness& witness, const uint256& program, bool fWrapped, ScriptError& err)
{
    CScript inner = CScript() << OP_2 << std::vector<unsigned char>(program.begin(), program.end());
    CScript scriptPubKey = fWrapped ? GetScriptForDestination(CScriptID(inner)) : inner;
    CScript scriptSig = fWrapped ? CScript() << std::vector<unsigned char>(inner.begin(), inner.end()) : CScript();
    CMutableTransaction spend;
    spend.nVersion = 2;
    spend.vin.resize(1);
    spend.vin[0].prevout = COutPoint(uint256S("01"), 0);
    spend.vin[0].scriptSig = scriptSig;
    spend.vin[0].scriptWitness = witness;
    spend.vout.resize(1);
    spend.vout[0].nValue = 1;
    const CTransaction tx(spend);
    PrecomputedTransactionData txdata(tx);
    return VerifyScript(scriptSig, scriptPubKey, &witness, PQ_FUZZ_FLAGS, TransactionSignatureChecker(&tx, 0, 100000, txdata), &err);
}

// The program the interpreter would accept for this stack, if the sizes are valid
static bool PQProgramOf(const CScriptWitness& witness, uint256& program)
{
    if (witness.stack.size() != pq::WITNESS_ITEMS) return false;
    const std::vector<unsigned char>& control = witness.stack[2];
    if (control.size() != pq::CONTROL_SIZE_LEAF && control.size() != pq::CONTROL_SIZE_BRANCH) return false;
    size_t pubSize, sigSize;
    if (!pq::SchemeSizes(control[0], pubSize, sigSize) || witness.stack[1].size() != pubSize) return false;
    program = pq::LeafHash(control[0], witness.stack[1]);
    if (control.size() == pq::CONTROL_SIZE_BRANCH) {
        uint256 sibling;
        memcpy(sibling.begin(), control.data() + 1, 32);
        program = pq::BranchHash(program, sibling);
    }
    return true;
}

static std::string PQLower(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    return s;
}

static int PQFuzz(uint32_t test_id, const std::vector<uint8_t>& buffer)
{
    switch (test_id)
    {
        case PQ_WITNESS_VERIFY:
        {
            if (buffer.size() < 33) return 0;
            const uint8_t mode = buffer[0];
            uint256 program;
            memcpy(program.begin(), buffer.data() + 1, 32);
            CScriptWitness witness;
            try {
                CDataStream ds(std::vector<uint8_t>(buffer.begin() + 33, buffer.end()), SER_NETWORK, PROTOCOL_VERSION);
                ds >> witness.stack;
            } catch (const std::ios_base::failure&) {
                return 0;
            }
            // mode bit 0: commit to the stack's own leaf and sibling, so the signature check is reached
            if ((mode & 1) && !PQProgramOf(witness, program)) return 0;
            ScriptError err;
            const bool ok = PQVerify(witness, program, mode & 2, err);
            assert(!ok);
            if (mode & 1) assert(err != SCRIPT_ERR_PQ_PROGRAM_MISMATCH);
            break;
        }
        case PQ_CONTROL_TREE:
        {
            if (buffer.size() < 33) return 0;
            const uint8_t scheme = buffer[0];
            uint256 sibling;
            memcpy(sibling.begin(), buffer.data() + 1, 32);
            const std::vector<unsigned char> pubkey(buffer.begin() + 33, buffer.end());
            const uint256 leaf = pq::LeafHash(scheme, pubkey);
            // the branch hash does not depend on the order of its two children, and differs from both
            assert(pq::BranchHash(leaf, sibling) == pq::BranchHash(sibling, leaf));
            assert(pq::BranchHash(leaf, sibling) != leaf && pq::BranchHash(leaf, sibling) != sibling);
            // the leaf commits to the scheme byte
            assert(pq::LeafHash(scheme ^ 1, pubkey) != leaf);
            size_t pubSize, sigSize;
            const bool known = pq::SchemeSizes(scheme, pubSize, sigSize);
            assert(known == (scheme == pq::SCHEME_MLDSA44 || scheme == pq::SCHEME_SLHDSA_SHA2_128S));
            // through the interpreter: with the program built from this leaf, the outcome is decided by sizes
            // and the signature, never by the tree; unknown schemes are refused
            std::vector<unsigned char> control(1, scheme);
            if (buffer.size() % 2) control.insert(control.end(), sibling.begin(), sibling.end());
            CScriptWitness witness;
            witness.stack = {std::vector<unsigned char>(known ? sigSize : 1, 0x5a), pubkey, control};
            const uint256 program = control.size() == pq::CONTROL_SIZE_BRANCH ? pq::BranchHash(leaf, sibling) : leaf;
            ScriptError err;
            assert(!PQVerify(witness, program, false, err));
            if (!known) assert(err == SCRIPT_ERR_PQ_SCHEME);
            else if (pubkey.size() != pubSize) assert(err == SCRIPT_ERR_PQ_PUBKEY_SIZE);
            else assert(err == SCRIPT_ERR_PQ_SIG);
            break;
        }
        case PQ_BECH32M_ADDRESS:
        {
            if (buffer.empty()) return 0;
            static const std::string networks[] = {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST};
            SelectParams(networks[buffer[0] % 3]);
            const std::string str(buffer.begin() + 1, buffer.end());
            const bech32::DecodeResult dec = bech32::Decode(str);
            if (dec.encoding != bech32::INVALID) {
                // a valid string is all one case and re-encodes to its lower-case form
                assert(bech32::Encode(dec.encoding, dec.hrp, dec.data) == PQLower(str));
            }
            const CTxDestination dest = DecodeDestination(str);
            if (const WitnessV2PQDestination* pqdest = boost::get<WitnessV2PQDestination>(&dest)) {
                assert(dec.encoding == bech32::BECH32M);
                assert(EncodeDestination(dest) == PQLower(str));
                const CScript spk = GetScriptForDestination(dest);
                assert(spk.size() == 34 && spk[0] == OP_2 && spk[1] == 32);
                assert(memcmp(spk.data() + 2, pqdest->witnessProgram.begin(), 32) == 0);
            }
            break;
        }
        default:
            return 0;
    }
    return 0;
}

int test_one_input(std::vector<uint8_t> buffer)
{
    if (buffer.size() < sizeof(uint32_t)) return 0;

    uint32_t test_id = 0xffffffff;
    memcpy(&test_id, buffer.data(), sizeof(uint32_t));
    buffer.erase(buffer.begin(), buffer.begin() + sizeof(uint32_t));

    if (test_id >= TEST_ID_END) return 0;
    if (test_id >= PQ_WITNESS_VERIFY) return PQFuzz(test_id, buffer);

    CDataStream ds(buffer, SER_NETWORK, INIT_PROTO_VERSION);
    try
    {
        int nVersion;
        ds >> nVersion;
        ds.SetVersion(nVersion);
    } catch (const std::ios_base::failure &e)
    {
        return 0;
    }

    switch (test_id)
    {
        case CBLOCK_DESERIALIZE:
        {
            try
            {
                CBlock block;
                ds >> block;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CTRANSACTION_DESERIALIZE:
        {
            try
            {
                CTransaction tx(deserialize, ds);
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CBLOCKLOCATOR_DESERIALIZE:
        {
            try
            {
                CBlockLocator bl;
                ds >> bl;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CBLOCKMERKLEROOT:
        {
            try
            {
                CBlock block;
                ds >> block;
                bool mutated;
                BlockMerkleRoot(block, &mutated);
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CADDRMAN_DESERIALIZE:
        {
            try
            {
                CAddrMan am;
                ds >> am;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CBLOCKHEADER_DESERIALIZE:
        {
            try
            {
                CBlockHeader bh;
                ds >> bh;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CBANENTRY_DESERIALIZE:
        {
            try
            {
                CBanEntry be;
                ds >> be;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CTXUNDO_DESERIALIZE:
        {
            try
            {
                CTxUndo tu;
                ds >> tu;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CBLOCKUNDO_DESERIALIZE:
        {
            try
            {
                CBlockUndo bu;
                ds >> bu;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CCOINS_DESERIALIZE:
        {
            try
            {
                Coin coin;
                ds >> coin;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CNETADDR_DESERIALIZE:
        {
            try
            {
                CNetAddr na;
                ds >> na;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CSERVICE_DESERIALIZE:
        {
            try
            {
                CService s;
                ds >> s;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CMESSAGEHEADER_DESERIALIZE:
        {
            CMessageHeader::MessageStartChars pchMessageStart = {0x00, 0x00, 0x00, 0x00};
            try
            {
                CMessageHeader mh(pchMessageStart);
                ds >> mh;
                if (!mh.IsValid(pchMessageStart))
                { return 0; }
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CADDRESS_DESERIALIZE:
        {
            try
            {
                CAddress a;
                ds >> a;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CINV_DESERIALIZE:
        {
            try
            {
                CInv i;
                ds >> i;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CBLOOMFILTER_DESERIALIZE:
        {
            try
            {
                CBloomFilter bf;
                ds >> bf;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CDISKBLOCKINDEX_DESERIALIZE:
        {
            try
            {
                CDiskBlockIndex dbi;
                ds >> dbi;
            } catch (const std::ios_base::failure &e)
            { return 0; }
            break;
        }
        case CTXOUTCOMPRESSOR_DESERIALIZE:
        {
            CTxOut to;
            CTxOutCompressor toc(to);
            try
            {
                ds >> toc;
            } catch (const std::ios_base::failure &e)
            { return 0; }

            break;
        }
        case CPSBT_DESERIALIZE:
        {
            PartiallySignedTransaction psbt, again;
            std::string error;
            if (!DecodeRawPSBT(psbt, std::vector<unsigned char>(ds.begin(), ds.end()), error))
                return 0;
            // What is read is written to the same
            const std::string text = EncodeBase64PSBT(psbt);
            if (!DecodeBase64PSBT(again, text, error) || EncodeBase64PSBT(again) != text)
                abort();
            // Finalized or not, nothing that a transaction of it doesn't verify
            CheckPSBTSignatures(psbt, error);
            CMutableTransaction mtx;
            FinalizeAndExtractPSBT(again, mtx);
            for (unsigned int i = 0; i < again.inputs.size(); ++i) {
                if (again.inputs[i].IsFinal() && !psbt.inputs[i].IsFinal() && !VerifyFinalPSBTInput(again, i))
                    abort();
            }
            PartiallySignedTransaction merged(psbt);
            merged.Merge(again, error);
            break;
        }
        default:
            return 0;
    }
    return 0;
}

static std::unique_ptr<ECCVerifyHandle> globalVerifyHandle;

void initialize()
{
    globalVerifyHandle = std::unique_ptr<ECCVerifyHandle>(new ECCVerifyHandle());
    SelectParams(CBaseChainParams::REGTEST);
}

// This function is used by libFuzzer
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    test_one_input(std::vector<uint8_t>(data, data + size));
    return 0;
}

// This function is used by libFuzzer
extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    initialize();
    return 0;
}

// Disabled under WIN32 due to clash with Cygwin's WinMain.
#ifndef WIN32

// Declare main(...) "weak" to allow for libFuzzer linking. libFuzzer provides
// the main(...) function.
__attribute__((weak))
#endif
int main(int argc, char **argv)
{
    initialize();
#ifdef __AFL_INIT
    // Enable AFL deferred forkserver mode. Requires compilation using
    // afl-clang-fast++. See fuzzing.md for details.
    __AFL_INIT();
#endif

#ifdef __AFL_LOOP
    // Enable AFL persistent mode. Requires compilation using afl-clang-fast++.
    // See fuzzing.md for details.
    int ret = 0;
    while (__AFL_LOOP(1000)) {
        std::vector<uint8_t> buffer;
        if (!read_stdin(buffer)) {
            continue;
        }
        ret = test_one_input(buffer);
    }
    return ret;
#else
    std::vector<uint8_t> buffer;
    if (!read_stdin(buffer))
    {
        return 0;
    }
    return test_one_input(buffer);
#endif
}
