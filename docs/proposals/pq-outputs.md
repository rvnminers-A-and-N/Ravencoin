# Post-quantum outputs (pq_v2): prototype

Status: prototype on regtest and the devnet. Not scheduled on main net or testnet.
Branch `feat/pq-outputs` on both chains (Ravencoin and Evrmore), same code and
same vectors; only chain parameters differ (section 9).

This is the implementation of "PQ outputs v1" from `quantum-both-chains.md`
(branch `docs/asset-parity-and-pq`), sections 4 to 9. It builds on RIP-25 and
RavenProject/Ravencoin PR #1330 by ALENOC: the ML-DSA-44 wrapper, the PQ key
classes, Bech32m, the witness v2 destination type and the HD derivation of
ML-DSA keys are #1330's code, kept with its author in git; the rest follows the
plan. Section 11 lists what was taken from #1330, what was changed and why.

## 1. What it is

A soft fork, deployment `pq_v2` on version bit 15, that gives witness version 2
programs of 32 bytes a meaning: the program is the root of a small tree of
post-quantum public keys, and the output is spent by a signature of one leaf.

- Default leaf: **ML-DSA-44** (FIPS 204). Backup leaf: **SLH-DSA-SHA2-128s**
  (FIPS 205), a hash-only scheme, used only if ML-DSA is ever broken.
- Addresses: Bech32m (BIP350), witness version 2 ("z"): `rvn1z…`, `evr1z…`.
- Weight: the standard witness discount (factor 4). No block-weight change and
  no PQ scale factor, so old nodes accept every block a new node accepts.
- Assets: moved to PQ holders through **P2SH-wrapped** programs (a P2SH
  output whose redeem script is the v2 program), as `assets-v2-spec.md` O-14
  decides. A native asset form on v2 outputs is not part of `pq_v2` or
  `assets_v2`.

## 2. Algorithms and implementations

| | ML-DSA-44 | SLH-DSA-SHA2-128s |
|---|---|---|
| Standard | FIPS 204 (final) | FIPS 205 (final) |
| Public key | 1,312 B | 32 B |
| Signature | 2,420 B | 7,856 B |
| Security basis | module lattices | hash functions only |
| Implementation | mldsa-native v2.1.0 (pq-code-package), tag v2.1.0, c9999d77 | slhdsa-c (pq-code-package), commit dbfe42e6 (no release yet) |
| Licence | Apache-2.0 OR ISC OR MIT | Apache-2.0 OR ISC OR MIT |
| Assurance | CBMC memory-safety proofs of the C code; HOL Light proofs of the assembly (not used here); the ML-DSA code liboqs uses | the SLH-DSA code liboqs uses; NIST ACVP vectors pass |
| Used for | default spending leaf, wallet signing | backup leaf |

Why these:
- The plan's choice (section 4.1): ML-DSA-44 verifies about as fast as ECDSA
  and needs no floating point; SLH-DSA rests on hashes alone, the most
  conservative assumption, so a break of lattices does not strand coins.
- mldsa-native rather than liboqs: liboqs describes itself as a research
  project, and its ML-DSA is mldsa-native anyway. #1330 used liboqs 0.16.0;
  the switch changes no key or signature (the self-test key hash #1330 recorded
  with liboqs still matches).
- slhdsa-c rather than the SPHINCS+ reference named in the plan: the SPHINCS+
  reference implements round-3.1 SPHINCS+, which differs from FIPS 205.
  slhdsa-c implements FIPS 205 and passes NIST's ACVP vectors; it has no
  release yet (open decision D-3).
- Falcon/FN-DSA is left out until FIPS 206 is final (plan section 4.1).

Both libraries are vendored unchanged under `src/crypto/pq/` with their
licences (`src/crypto/pq/README.md` has the pins and hashes), built from
portable C only (no assembly, no CPU dispatch), so every node runs the same
code path. Nothing is GPL or LGPL.

Known-answer tests: the upstream suites ran on the pinned commits and passed
(mldsa-native: KAT hash, functional, unit, 1,335 ACVP cases, Wycheproof;
slhdsa-c: 1,248 ACVP cases). A subset of the NIST ACVP vectors runs in the
node's unit tests (`src/test/pq_kat_tests.cpp`).

## 3. Output, witness, signature

```
scriptPubKey  OP_2 <32-byte root>                               (34 bytes)
leaf          TaggedHash("PQLeaf/v1",   scheme || pubkey)
root          TaggedHash("PQBranch/v1", min(a,b) || max(a,b))   (two leaves)
              or the leaf itself                                 (one leaf)
witness       [signature (|| hashtype), pubkey, control]
control       scheme (1 byte) || sibling leaf hash (0 or 32 bytes)
TaggedHash(t, x) = SHA256(SHA256(t) || SHA256(t) || x)          (BIP340 style)
```

Schemes: `0x01` ML-DSA-44, `0x02` SLH-DSA-SHA2-128s; every other value fails.

Rules when `pq_v2` is active (`SCRIPT_VERIFY_PQ_V2`), in this order; the
script error is in brackets:
1. exactly three witness items (`PQ_WITNESS_STACK`);
2. control is 1 or 33 bytes (`PQ_CONTROL`); its first byte is a known scheme (`PQ_SCHEME`);
3. the public key has the scheme's exact size (`PQ_PUBKEY_SIZE`);
4. the signature has the scheme's exact size, meaning `SIGHASH_ALL`, or one
   more byte which must be `0x83` (`SIGHASH_SINGLE|SIGHASH_ANYONECANPAY`, for
   swap offers); an explicit `0x01` is refused so a signature has one encoding
   (`PQ_HASHTYPE`, `PQ_SIG_SIZE`);
5. the leaf, with the sibling if present, hashes to the program (`PQ_PROGRAM_MISMATCH`);
6. the signature verifies (`PQ_SIG`).

Message signed: the BIP143 digest (`SIGVERSION_WITNESS_V2_PQ`) with the
**full scriptPubKey of the spent output** as script code, so the signature
commits to the amount and to the output script, including the P2SH script and
any asset data of a wrapped output. The signature uses the FIPS 204/205
context string `"PQSig/v1/" + hex(genesis block hash)`: a signature made for
one chain never verifies on the other, even for a key used on both.

Other witness version 2 lengths, and every witness version above 2, stay
unconstrained (anyone can spend) for later soft forks; the mempool refuses
them (`DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`).

Before activation a v2 program is anyone-can-spend, as on old nodes. The
mempool refuses outputs to v2 programs until the next block is under `pq_v2`
(`pq-v2-not-active`, on every network, `-acceptnonstdtxn` or not), and the
wallet gives no PQ address before then.

## 4. Verification cost

| | sigop cost | verify on this machine | note |
|---|---|---|---|
| ECDSA (P2PKH) | 4 (1 × scale 4) | see section 10 | |
| ML-DSA-44 leaf | 2 | see section 10 | #1330 also counts 2 |
| SLH-DSA-SHA2-128s leaf | 40 | see section 10 | about 20× ML-DSA in the plan's sources |

The block limit of 80,000 sigop cost then bounds the verification work of a
block of SLH-DSA spends (2,000 of them) to the same order as today's ECDSA
worst case; the weight limit already bounds ML-DSA spends to about 2,000 per
block.

## 5. Weight and fees

Standard witness discount: base bytes count 4 weight units, witness bytes 1.

| Input | witness | weight | vbytes | × P2PKH input |
|---|---|---|---|---|
| P2PKH | 0 | ~592 | ~148 | 1.0 |
| PQ, ML-DSA leaf (two-leaf output) | 2,420 + 1,312 + 33 + 4 = 3,769 | ~3,933 | ~983 | ~6.6 |
| PQ, SLH-DSA leaf | 7,856 + 32 + 33 + 4 = 7,925 | ~8,089 | ~2,022 | ~13.7 |
| PQ output | — | 43 bytes × 4 | 43 | vs 34 for P2PKH |

Measured sizes of real transactions are in section 10. The dust threshold of a
PQ output is computed from the size of an ML-DSA spend. The wallet estimates
fees from a size-only witness of an ML-DSA spend.

## 6. Activation

| | Ravencoin | Evrmore |
|---|---|---|
| Deployment | `pq_v2`, bit 15 | `pq_v2`, bit 15 |
| Main net, testnet | `NEVER_ACTIVE` (not scheduled) | `NEVER_ACTIVE` |
| Regtest | start 0, window 144, threshold 108 (active at height 432) | same |
| Devnet | start 0, window 144, threshold 108 | same |

The state comes from the parent block (`IsPQV2Active(pindex->pprev)`), never
from the tip, so script flags of a block, of the mempool and of a reorg all
follow the chain they are on. `NEVER_ACTIVE` is a new start-time value (the
deployment reads `failed` at once).

The plan's main-net values are open decision D-1: 90% (1814/2016), a one-year
window after at least six months on testnet, at least 30 days from lock-in to
activation.

## 7. Wallet

- Keys come from the HD seed (BIP39 or legacy HD). ML-DSA-44:
  `m/25'/coin_type'/0'/0'/i'`, seed `SHA256("RVN/ML-DSA-44/keygen/v1" || leaf
  private key)` — #1330's derivation, unchanged, so the same mnemonic gives the
  same ML-DSA key in both implementations. SLH-DSA backup:
  `m/25'/coin_type'/1'/0'/i'`, seed = first 48 bytes of
  `SHA512("PQ/SLH-DSA-SHA2-128s/keygen/v1" || leaf private key)`.
- The wallet stores per output only the index and the two leaf hashes
  (`pqkey` records). It derives the keys again to sign, so the wallet must be
  unlocked to spend; nothing new needs encrypting.
- It keeps 20 unused PQ programs derived ahead, marks programs used when they
  appear on chain, and `recoverpqkeys` derives more for a restored wallet.
- Every program is also known as its P2SH-wrapped form (the redeem script is
  stored), so assets sent to the wrapped address are recognised.
- Change of a PQ spend goes to the normal change address (a legacy key hash).
  Open decision D-6 asks whether change should default to a fresh PQ address
  once `pq_v2` is active.
- `-pqsignscheme=slhdsa` spends through the backup leaf.
- Backups: `backupwallet` copies the `pqkey` records; restoring from the
  mnemonic needs `recoverpqkeys` and a rescan.

## 8. RPCs (identical on both chains)

| RPC | What |
|---|---|
| `getnewaddress ( "account" "address_type" )` | `address_type`: `legacy` (default), `pq`, `pq-p2sh`; PQ types only once `pq_v2` is active |
| `getpqaddressinfo "address"` | program, native and P2SH addresses, leaves, key paths, used |
| `recoverpqkeys ( count )` | derive more PQ keys (restore), then `rescanblockchain` |
| `migrateexposed ( dryrun )` | the migration helper of plan section 6: assets on exposed addresses (ownership tokens first) to new P2SH-wrapped PQ addresses, then all exposed coin to one new PQ address; dry run by default |
| `validateaddress` | also describes PQ addresses (`witness_version`, `witness_program`) |
| `getblockchaininfo` | `bip9_softforks.pq_v2` |

From the wallet slice (`feat/pq-wallet`, no consensus): `listexposedaddresses`,
`importexposedhashes`, `dumpexposedhashes`, the exposure fields of
`listunspent`, `validateaddress` and `getwalletinfo`.

`tools/compare_rpc_pq.py` (notes repository) runs the same calls on a Ravencoin
and an Evrmore regtest node and compares help, arguments, results and errors.

## 9. One spec for both chains

Only these differ:

| Parameter | Ravencoin | Evrmore |
|---|---|---|
| Bech32m HRP | `rvn` / `trvn` / `rcrt` / `rdev` (devnet) | `evr` / `tevr` / `ecrt` / `edev` |
| Genesis hash in the signature context | Ravencoin's | Evrmore's |
| Deployment times | own | own |

Shared: schemes, sizes, tags, control block, hashtypes, sigop costs, the
vendored libraries at the same commits, RPCs, and the vectors
`src/test/data/pq_vectors.json` (the same file on both chains; it carries the
HRPs and contexts of both).

## 10. Measurements and limits

(Filled from the runs on the R620 test machine; see the job report.)

## 11. Relation to RIP-25 and PR #1330

Taken from #1330 (ALENOC is the git author of those commits):
- `src/crypto/mldsa.{h,cpp}` (wrapper API, the self-test), `src/pqkey.{h,cpp}`,
  `src/bech32.{h,cpp}`, `src/wallet/pqderivation.{h,cpp}` and their unit tests;
- the `WitnessV2PQDestination` type, `TX_WITNESS_V2_PQ_KEYHASH`, Bech32m in
  `base58.cpp` and the HRPs `rvn` / `trvn` / `rcrt`;
- ideas: a FIPS 204 context string that names the chain (here with the genesis
  hash, plan section 4.2), a size-only witness for fee estimation, 2 sigops per
  ML-DSA verification, `recoverpqkeys`.

Changed, with the reason:

| #1330 | Here | Why |
|---|---|---|
| liboqs 0.16.0 in consensus | vendored mldsa-native v2.1.0 | plan section 5: liboqs is a research project; same ML-DSA code |
| Program = SHA256(ML-DSA public key), one key | two-leaf tree with an SLH-DSA backup | plan section 4.1: a fallback if lattices fail |
| Sighash with an empty script code | the spent scriptPubKey as script code | the signature must commit to the output script and asset data (plan 4.2) |
| Bit 12 (PQ), bit 13 (PQ assets) | bit 15 | 12 has three claimants, 13 is #1330's assets rule (plan 4.6) |
| Block weight 8 → 12 → 16 MWU, PQ witness scale 8 | no change | both are hard forks (plan section 3) |
| Asset "anchor" model | assets on P2SH-wrapped programs | one rule set; no anchor to fund and select (plan 4.5, O-14) |
| Encrypted full PQ secret keys in the wallet | leaf hashes only, keys derived again | plan section 7: smaller wallet, nothing new to encrypt |
| `getnewpqaddress`, `getnewpqassetaddress` | `getnewaddress` with `address_type` | plan section 8 names |
| 302 files mixing security fixes, KAWPOW, PQ | PQ only, in reviewable commits | release plan; the other fixes are for the maintainers |

## 12. Open decisions (recommended default first)

See the list at the end of this file; each has a recommended default.

## 13. Not done

See the job report; listed again here once the prototype is reviewed.
