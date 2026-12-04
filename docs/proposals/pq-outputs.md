# Post-quantum outputs (pq_v2): prototype

Status: prototype on regtest and the devnet. Not scheduled on main net or testnet.
Decisions D-1 to D-14 (section 12): the recommended defaults, approved by the owner on 2026-12-04.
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
  release yet (decision D-3: move the pin to its first release before any testnet).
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
   (`PQ_HASHTYPE`, `PQ_SIG_SIZE`). Where assets_v2's SIGHASH_ALL rule applies
   (`SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL`: a transaction with a P2AH input, P-6,
   or with a vote token output, VC-8), `0x83` is refused like any ECDSA
   hashtype other than ALL (`SIG_HASHTYPE`);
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
| ECDSA (P2PKH) | 4 (1 × scale 4) | 131–166 µs | libsecp256k1 as built by depends |
| ML-DSA-44 leaf | 2 | 276–288 µs (1.7–2.2× ECDSA) | #1330 also counts 2 |
| SLH-DSA-SHA2-128s leaf | 40 | 2.19–2.55 ms (15–17× ECDSA) | |

Measured on the test machine (Xeon E5-2660, 2.2 GHz, 2012; one thread, -O2,
nice 19 under a load of 85–98 on 32 threads, so the numbers are pessimistic),
through the same wrappers the node calls; median of 2,000 (ML-DSA), 200
(SLH-DSA) and 5,000 (ECDSA) verifications. Program: `pq_timing.cpp` in the job
scratch directory; section 10 has the full table.

Worst case per block (8 MWU, 80,000 sigop cost):
- ECDSA: 20,000 checks × ~140 µs ≈ 2.8 s;
- ML-DSA: the weight limit allows about 2,000 inputs (≈ 3,935 WU each), the sigop
  limit 40,000: ≈ 2,000 × 280 µs ≈ 0.6 s;
- SLH-DSA: the sigop limit allows 2,000, the weight limit about 990
  (≈ 8,090 WU each): ≈ 990 × 2.3 ms ≈ 2.3 s.

Per unit of sigop cost ML-DSA is the most expensive (~140 µs per unit
against ~35 for ECDSA and ~57 for SLH-DSA), but weight, not sigops, bounds
it, so a block of PQ spends never needs more verification time than a block
of ECDSA spends does today.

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
| Main net, testnet | configured, start `DEPLOYMENT_START_TBD` (2100-01-01) until a release sets the date; 1814/2016, one-year timeout, 22 windows locked in (30.8 days) | same |
| Regtest | start 0, window 144, threshold 108 (active at height 432) | same |
| Devnet | active from genesis (`ALWAYS_ACTIVE`, like every deployment on devnet) | same |

The state comes from the parent block (`IsPQV2Active(pindex->pprev)`), never
from the tip, so script flags of a block, of the mempool and of a reorg all
follow the chain they are on. Every deployment is configured the same way on
main net and testnet (doc/deployments.md): only the start time is left to the
release, testnet's at least six months before main net's.

The main-net values are decision D-1 (approved 2026-12-04): 90% (1814/2016), a one-year
window after at least six months on testnet, at least 30 days from lock-in to
activation (22 windows of 2016 blocks). Until a release sets the start, it is the
far-future placeholder `DEPLOYMENT_START_TBD`.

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
- Change of a spend that has a PQ input goes to a fresh native PQ address once
  `pq_v2` is active (D-6, the recommended default; `-pqchange=0` turns it off,
  and a change address from coin control wins). The change program is only
  peeked when the transaction is built: it counts as handed out once the wallet
  sees the transaction, so funded but unsent transactions leave no gap in the
  lookahead. Asset change keeps its own address (assets cannot sit on a native
  v2 output). Spends with only legacy inputs keep legacy change.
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

From the wallet slice (`feat/pq-wallet`, no consensus): `listexposedaddresses`
(with `exposed_by` and `received`), `importexposedhashes`,
`dumpexposedhashes`, `moveexposed ( dryrun )` (all exposed coin to one fresh
legacy address, exact size and fee in the dry run), the exposure fields of
`listunspent`, `validateaddress` and `getwalletinfo`.

`migrateexposed` and `moveexposed` share `CWallet::MoveExposedCoins`; their
dry runs build the transaction with dummy signatures, so `fee`, `size` and
`vsize` are exact (real signatures differ by at most a byte or two per input).

## 8a. GUI (both chains)

File > Quantum safety, also reached from the link in the overview's exposure
warning. One dialog, talking to the wallet only through `QuantumBackend`
(`qt/quantumbackend.h`; `CoreQuantumBackend` implements it, the tests use a
fake):
- **Exposed addresses** (wallet slice, every network): address, label, coin,
  outputs, assets, why exposed (spent from, signed a message, sister chain),
  payments received ("reused" above one); **Move to a fresh address** shows the
  exact size, fee and what arrives, says that assets stay and that the move links
  the addresses, and asks before sending.
- Receive asks before reusing an address that already received or whose key
  is known; Sign Message warns before signing (earlier commit).
- **Post-quantum** tab, only while `pq_v2` is active (regtest and devnet; it
  disappears again after a reorg below activation): a new PQ address, native
  or P2SH-wrapped for assets, with copy; the size and fee explanation (output
  43 bytes; spending 3,773 witness bytes, about 985 vbytes against 148); the
  migration helper, which lists the assets, gives the exact size and fee of
  the coin transaction and the later spending cost before anything is sent.
- Send accepts bech32m addresses (the entry validator allowed only base58
  characters), refuses a PQ address while `pq_v2` is not active, and its
  confirmation says what a PQ receiver pays later.
- Tests: `QuantumTests` (fake backend; hidden until active, new addresses,
  move and migration flows, mnemonics and accessible names); screenshots of
  the fake and of the real wallet window on Xvfb in the notes repository.

`tools/compare_rpc_pq.py` (notes repository) runs the same calls on a Ravencoin
and an Evrmore regtest node and compares help, arguments, results and errors.

## 8b. PSBT (both chains)

On `feat/pq-psbt` (this branch with `feat/psbt-assets-v2`). A `pq_v2` spend has one signer and its witness is complete or
absent, so a PSBT carries the witness in three proprietary input fields until the input is finalized. Type `0xFC`,
identifier `PQ`, no key data:

| Subtype | Value |
|---|---|
| `00` | public key of the leaf that signs |
| `01` | control (scheme byte, sibling leaf hash) |
| `02` | signature, with the hash type byte `83` behind it for SINGLE\|ANYONECANPAY |

- **Updater:** the redeem script `OP_2 <root>` of a wrapped program, and the spent transaction (an asset on a wrapped
  holder is in the spent script, which the signature commits to).
- **Signer:** `walletprocesspsbt` writes the three fields; hash types ALL and SINGLE|ANYONECANPAY only (D-5), and ALL only
  next to a P2AH input, as for every signature.
- **Checks:** the fields are verified against the transaction wherever a PSBT is read (`walletprocesspsbt`, `combinepsbt`,
  `finalizepsbt`); `decodepsbt` shows them under `pq` and `analyzepsbt` names a missing or invalid PQ signature.
- **Combiner:** the three fields are taken from one PSBT as a whole.
- **Finalizer:** any node, without keys: witness `[signature, public key, control]`, fields removed.

Not done: `analyzepsbt` gives no size estimate while a PQ input is unsigned (it does not know which leaf will sign); no
PQ key paths in the PSBT, so a signer finds its key by the program; offers (O-1) still take key-hash makers only.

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

Signature times (µs; median; three runs, lowest and highest shown; machine and
load as in section 4):

| | key generation | sign | verify |
|---|---|---|---|
| ML-DSA-44 (mldsa-native v2.1.0, C backend) | 261–288 | 827–1,552 | 276–288 |
| SLH-DSA-SHA2-128s (slhdsa-c dbfe42e) | 270,570–451,369 | 2,479,892–3,412,643 | 2,191–2,547 |
| secp256k1 ECDSA | — | 73–125 | 131–166 |

SLH-DSA-SHA2-128s key generation and signing take 0.3–0.45 s and 2.5–3.4 s:
the price of its small public key and signatures. Every new output needs the
SLH-DSA public key for its root, so deriving the 20 lookahead programs costs
5–9 s of key generation on this machine (when the wallet first hands out a PQ
address, and in `recoverpqkeys`). Signing with the ML-DSA leaf skips the
SLH-DSA key.

Transaction sizes measured in `feature_pq_outputs.py` (regtest):

| Transaction | size | vsize |
|---|---|---|
| 1 PQ input (ML-DSA leaf) → 2 outputs (PQ change) | 3,903 | 1,072 |
| 1 ECDSA input + 2 PQ inputs (ML-DSA leaf) → 2 outputs (PQ change) | 7,865 | 2,204 |
| 1 PQ input (SLH-DSA leaf, `-pqsignscheme=slhdsa`) → 2 outputs (PQ change) | 8,057 | 2,111 |

With change to a legacy key hash (`-pqchange=0`, or before D-6) each is 9 bytes
smaller: 3,894 / 1,063 for the first (measured before the change default moved).

Limits:
- the PQ output is 43 bytes (P2PKH: 34); spending one takes 3,773 witness bytes
  (ML-DSA leaf) or 7,927 bytes (SLH-DSA leaf), about 985 or 2,023 vbytes per
  input. At the same fee rate a PQ spend costs about 6.7× (ML-DSA) or 13.7×
  (SLH-DSA) a P2PKH spend;
- a block holds at most about 2,000 ML-DSA or 990 SLH-DSA spends;
- what is not covered is listed in section 13.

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

## 12. Decisions (recommended defaults, approved by the owner 2026-12-04)

| # | Question | Decision (the recommended default) | Status |
|---|---|---|---|
| D-1 | Main-net and testnet parameters of `pq_v2` | bit 15 on both chains; 90% (1814/2016); testnet first for at least six months (BIP9, not a flag day as #1330's testnet); main-net window one year; at least 30 days from lock-in to activation (plan 4.6). Configured on main net and testnet with the start `DEPLOYMENT_START_TBD` until a release sets it (owner, 2026-12-04) | approved 2026-12-04 |
| D-2 | Domain separation: FIPS 204/205 context `"PQSig/v1/" + genesis hex`, or the plan's hash wrapper `SHA256("PQSig/v1" \|\| genesis \|\| preimage)` | the context string (as here): the standard's own separator, the same for both schemes, and the form #1330 uses (#1330's prefix `RVN/ML-DSA-44/v1/` would name one scheme and one chain; ours names neither) | approved 2026-12-04 |
| D-3 | SLH-DSA implementation: slhdsa-c pinned at an unreleased commit | keep slhdsa-c (FIPS 205, ACVP-clean, the code liboqs ships) and move the pin to its first release before any testnet; the SPHINCS+ reference is round 3.1, not FIPS 205. Checked 2026-12-04: still no release or tag, `main` is still dbfe42e6, so the pin is unchanged. `contrib/pq/check_slhdsa_release.py` flags a release (exit code 10) | approved 2026-12-04 |
| D-4 | Unknown schemes (0x00, 0x03..0xff) | invalid, as here; a new scheme comes with a new witness version or a new program length. The alternative (unknown = success, as taproot's leaf versions) makes a mistyped scheme byte anyone-can-spend | approved 2026-12-04 |
| D-5 | Hashtypes | implicit ALL and explicit SINGLE\|ANYONECANPAY only (plan 4.2); explicit 0x01 refused so a signature has one encoding; 0x83 obeys the SIGHASH_ALL rule of assets_v2 like ECDSA (owner approved 2026-12-04). Version 1 asset offers take key-hash makers only, so a PQ holder can't make an offer yet: 0x83 serves hand-built swaps until offers accept PQ makers | approved 2026-12-04 |
| D-6 | Change of a PQ spend | a fresh PQ address once `pq_v2` is active (plan section 7). Implemented as the default in the wallet (`-pqchange`, default 1; wallet only, no consensus or policy change, so it is easy to revert) | approved 2026-12-04 |
| D-7 | Key derivation purpose | keep #1330's `m/25'/...` for ML-DSA (the same mnemonic gives the same key in both implementations) and `m/25'/coin'/1'/...` for SLH-DSA; the plan named 360' "if Bitcoin settles on it", which has not happened | approved 2026-12-04 |
| D-8 | Coin type: Evrmore and Ravencoin both use 175 on main net, so one mnemonic gives the same PQ programs on both chains | keep: signatures cannot cross (context), and the airdrop already ties the two key sets together; wallets should warn that one seed on both chains links the addresses | approved 2026-12-04 |
| D-9 | Wallet storage: leaf hashes only (as here) or #1330's encrypted full secret keys | leaf hashes only: nothing new to encrypt, smaller wallet; the cost is that signing needs the unlocked seed | approved 2026-12-04 |
| D-10 | Native asset form on v2 outputs | not in `pq_v2` and not in `assets_v2` (O-14); P2SH-wrapped until a later release defines it together with `pq_v2` already active | approved 2026-12-04 |
| D-11 | Service bit for PQ-aware peers (#1330: `NODE_PQ_HYBRID`) | none: witness relay already exists, and unupgraded nodes simply do not relay v2 spends | approved 2026-12-04 |
| D-12 | Address index type for PQ outputs (type 4 in the plan) | type 4, key HASH160(program) (the index keys are 20 bytes), a stored map back to the program; P2SH-wrapped holders stay indexed as P2SH (type 2). Done 2026-12-04 | approved 2026-12-04 |
| D-13 | sigop cost of SLH-DSA (40) | keep 40 until measured on slower hardware; the measurement here is in section 10 | approved 2026-12-04 |
| D-14 | `getnewpqaddress` (#1330's name) as an alias | no alias; `getnewaddress` with `address_type` (plan section 8); add the alias only if wallets already call it | approved 2026-12-04 |

## 13. Not done

- **Main net and testnet dates:** `pq_v2` is configured (D-1) with the placeholder start; a release sets the dates.
- **Native asset form on v2 outputs** (D-10).
  On Ravencoin, assets to P2SH-wrapped PQ holders also need `assets_v2`, because
  the current rules refuse assets on P2SH addresses; the functional test checks
  that and goes on. On Evrmore the P2SH-wrapped path runs end to end.
- **Coverage-guided fuzzing:** the targets exist (`PQ_WITNESS_VERIFY`,
  `PQ_CONTROL_TREE`, `PQ_BECH32M_ADDRESS` in the fuzz binary, doc/fuzzing.md) and
  pass a smoke run of seeds and random mutations
  (`contrib/fuzz/pq_fuzz_smoke.py`); no AFL or libFuzzer campaign has run.
- **Hardware:** measured on one shared x86-64 server only (section 4); no ARM, no
  slow hardware, so the SLH-DSA sigop cost (D-13) is not settled.
- **Hardware wallets and other wallets:** none of them know the v2 program yet.
- **Pinned SLH-DSA release:** slhdsa-c is pinned at an unreleased commit (D-3).
- **Review:** none outside this prototype; this is not a release candidate.

## 14. Change log

| Date | Change |
|---|---|
| 2026-12-04 | Prototype on both chains (`feat/pq-outputs`): output, witness, sighash, wallet, RPCs, migration helper, Qt, vectors, docs. |
| 2026-12-04 | D-6 implemented as the wallet default (`-pqchange`); fuzz targets; vector cross-check script; slhdsa-c checked, still no release (pin kept). |
| 2026-12-04 | Independent cross-check: `contrib/pq/pq_vectors_crosscheck.py --openssl` with OpenSSL 4.1.1 (its own ML-DSA and SLH-DSA, built in a scratch directory, not linked into the node) derives every key from the vector seeds and reproduces every deterministic ML-DSA-44 and SLH-DSA-SHA2-128s signature under both chains' contexts; 143 checks pass on both chains' vectors (120 of them need no signature code). |
| 2026-12-04 | The owner approved the recommended defaults D-1 to D-14 (section 12). Nothing is scheduled: `pq_v2` stays `NEVER_ACTIVE` on main net and testnet, and D-1 gives the parameters for when it is deployed. |
| 2026-12-04 | Activation configured on main net and testnet as every deployment (owner's ruling): start `DEPLOYMENT_START_TBD` (2100-01-01) until a release sets it, D-1 values, from the deployments branch; regtest and devnet unchanged. |
| 2026-12-04 | D-3: `contrib/pq/check_slhdsa_release.py` flags a slhdsa-c release. D-12: address index type 4 (key HASH160(program); getaddress* RPCs and the spent index name the PQ address). |
| 2026-12-04 | Merged feat/assets-v2. `SCRIPT_VERIFY_PQ_V2` moved from bit 16 (assets_v2's `SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL`) to bit 18. PQ signatures obey the SIGHASH_ALL rule (D-5, owner approved 2026-12-04): `0x83` is refused next to a P2AH input or a vote token output. |
