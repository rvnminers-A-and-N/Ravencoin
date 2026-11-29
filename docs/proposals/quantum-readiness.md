# Quantum readiness

What a large quantum computer would mean for Ravencoin, what wallets can
do now without a consensus change, what a post-quantum signature soft
fork could look like, and how to migrate. The wallet changes in the
first part are on the `wallet-quantum-readiness` branch; everything else
here is design.

## The threat, briefly

Shor's algorithm on a large enough fault-tolerant quantum computer
recovers an ECDSA private key from its public key. secp256k1 keys are
exposed to that the moment the public key is known. Hash functions are
only weakened (Grover: a square-root speed-up on preimage search; for
collisions the quantum gain over the classical birthday bound is small
in practice).

Nobody can date such a machine. RIP-25 (below) collects estimates that
put it in the 2030s; the RIP-25 thread also cites a 2026 resource
estimate (arXiv:2603.28846) that has not been checked here. What matters
for planning: a migration takes years, and public keys already on chain
stay there.

## Exposure today

Coins and assets behind a **hash** (P2PKH, P2SH) do not reveal a public
key until they are spent. They are exposed when:

1. **The address was spent from and still holds coins or assets** (reuse,
   or a partial spend that left something behind). The spend put the
   public key on chain.
2. **The output is pay-to-pubkey.** The key is in the output itself.
   Before this branch, the wallet's internal miner (`generate`, and the
   wallet's coinbase script for mining) paid coinbases to a bare public
   key (`GetScriptForMining`, src/wallet/wallet.cpp line 4468 at v4.8.0).
   Pools paying through P2PKH are not affected.
3. **A P2SH script was spent.** The redeem script, with every public key
   in it, is revealed; a multisig address that is reused is exposed.
4. **The key signed a message.** `signmessage` signatures are
   recoverable: anyone can compute the public key.
5. **An extended public key (xpub) was shared** with a watch-only
   service or explorer: it reveals every derived public key.
6. **On spend.** Between broadcast and confirmation, a spend's public key
   is public. With one-minute blocks the window is short, but a reorg
   lengthens it.

Assets raise the stakes: an ownership token (`NAME!`) on an exposed
address gives control over reissuance and metadata, and qualifier and
restricted-asset admin tokens control who may hold what.

How much is exposed on main net is **not measured here** (this work ran
on regtest only). Method: scan the UTXO set, and mark every output whose
key hash or script hash also appears in a spent input's revealed public
key or redeem script, plus every P2PK output. Do it separately for RVN
value and for ownership tokens.

## Wallet changes (no consensus change), branch `wallet-quantum-readiness`

1. **No partial spends by default (`-avoidpartialspends`, default on).**
   When the wallet spends a coin, it also spends every other coin it
   holds on the same address, so nothing is left behind the public key
   the spend reveals. Coin control with a fixed input set is left alone,
   and so is an address with more than 10 spendable coins (a mining or
   pool payout address), where a sweep would make the transaction large.
   Cost: slightly larger transactions when an address holds several
   coins. It applies to RVN coin selection; asset coins on the same
   address are selected by the asset code and are not swept along (they
   are reported instead, see 3).
2. **Coinbase to a key hash.** `GetScriptForMining` now pays to P2PKH.
3. **Exposure reporting.**
   - `listunspent`: new field `pubkey_exposed` per output.
   - `validateaddress`: new field `pubkey_exposed` for the wallet's own
     addresses.
   - `getwalletinfo`: `exposed_balance` (RVN on exposed addresses) and
     `exposed_utxos` (RVN and asset outputs there).
   - New RPC `listexposedaddresses ( include_empty )`: every exposed
     wallet address with the RVN and assets still there, so they can be
     moved.
   An address counts as exposed when the wallet has spent from it (it
   signed an input for one of its outputs, including in conflicted or
   abandoned transactions, which may have been seen) or when one of its
   outputs is pay-to-pubkey.
4. **`signmessage` help** says that signing reveals the public key.
5. Already the case at v4.8.0, unchanged: `getnewaddress` and change
   addresses are fresh keys; `getaccountaddress` moves on once its
   address has received funds.

Not done, and worth doing: sweeping asset coins along with RVN coins of
the same address; a warning in the GUI; detecting keys exposed by
`signmessage` (the wallet would have to remember signing); a policy for
wallets that share xpubs.

Tests: test/functional/wallet_quantum_readiness.py. Three upstream tests
needed adjusting: rpc_blockchain.py (UTXO set "bogosize" shrinks because
coinbases are P2PKH), wallet_basic.py (a hand-built transaction spending
a now-larger P2PKH coinbase input needs a little more fee) and
rpc_fundrawtransaction.py (runs its first node with
`-avoidpartialspends=0`, because sweeping whole addresses changes which
coins that node has left for the watch-only checks).

## A post-quantum signature soft fork: options

### Schemes

Sizes from FIPS 204 and FIPS 205 (August 2024). Speeds are rough orders
of magnitude for optimised x86-64 code; they must be measured on the
reference hardware before choosing.

| Scheme | Public key | Signature | Verify (rough) | Notes |
|---|---|---|---|---|
| ECDSA secp256k1 (today) | 33 B | ~72 B | tens of µs | broken by Shor |
| ML-DSA-44 (FIPS 204) | 1,312 B | 2,420 B | tens of µs | lattice; NIST level 2 |
| ML-DSA-65 | 1,952 B | 3,309 B | similar | level 3 |
| SLH-DSA-SHA2-128s (FIPS 205) | 32 B | 7,856 B | ~1 ms | hash-based only; slow signing |
| SLH-DSA-SHA2-128f | 32 B | 17,088 B | a few ms | faster signing, bigger |
| FN-DSA-512 (Falcon) | 897 B | ~666 B | fast | FIPS 206 not final; floating point in signing |
| XMSS / LMS | small | 2-3 kB | fast | **stateful**: a reused one-time state breaks the key; unsafe for wallets |

- **ML-DSA-44** is the practical default: about 3.7 kB per input (key
  plus signature) against about 107 bytes for P2PKH, with verification as
  fast as ECDSA.
- **SLH-DSA** rests only on hash functions, which is the most
  conservative assumption, but a 128s input is about 7.9 kB and verifying
  costs roughly ten to a hundred ECDSA checks.
- A **hybrid** (ECDSA AND ML-DSA) protects against a break in the new
  scheme at about 75 bytes extra per input.

### Block space

Ravencoin's limits since RIP-2: 8,000,000 weight units and 8 MB
serialized (`MAX_BLOCK_WEIGHT_RIP2`, `MAX_BLOCK_SERIALIZED_SIZE_RIP2`,
src/consensus/consensus.h lines 19 and 22). A one-input, two-output
transaction is about 226 bytes legacy (about 900 WU), about 35,000 per
block. With ML-DSA-44 in a witness (about 3.7 kB witness, about 150 bytes
base) it is about 4,300 WU: about 1,850 per block at today's weight
rules; with SLH-DSA-128s, about 950. Either is far above current use, but
a full migration of every UTXO would take many full blocks.

### Script and opcode design

- **Not in legacy script or P2SH.** Stack elements are limited to 520
  bytes (`MAX_SCRIPT_ELEMENT_SIZE`, src/script/script.h line 26), and so
  is a redeem script push. An ML-DSA key (1,312 B) or signature
  (2,420 B) cannot be pushed. Lifting the limit in legacy script is a
  hard fork. Redefining an `OP_NOPx` as a PQ check would hit the same
  limit.
- **A new witness version.** SegWit's rules are active on Ravencoin
  (`nSegwitEnabled = true`), and an output with an unknown witness
  version is anyone-can-spend to old nodes, so defining one is a soft
  fork. Its rules can set their own element sizes and sighash. Sketch:
  scriptPubKey `OP_n <32-byte SHA256(scheme || public key)>`; witness
  `[signature, public key]`; sighash BIP143-style (commits to the spent
  amount and scriptPubKey, so to any asset data in it); a sigop-like
  verification budget per block, with SLH-DSA weighted heavier. A 32-byte
  hash keeps 128-bit preimage security against Grover.
- **Addresses.** Ravencoin has no Bech32 encoding today; one is needed
  (Bech32m with an `rvn` prefix, as RIP-25 proposes), or a base58 version
  byte with a 32-byte payload.
- **Assets.** Asset data can only follow a 25-byte (or, with
  docs/proposals/assets-on-p2sh.md, a 23-byte P2SH) script. A native
  witness program cannot carry assets without another location rule,
  which would be a hard fork. Two ways to protect ownership tokens:
  wrap the PQ witness program in P2SH and use assets on P2SH (P2SH's
  160-bit hash gives about 80-bit Grover preimage security, which is
  fine for a single owner's key but weak against collision games in
  multi-party scripts), or define a witness asset form in the same
  upgrade.

### RIP-25

RavenProject/Ravencoin issue #1280, "RIP-25: Post-Quantum Signatures via
ML-DSA-44" (ALENOC, draft, 2026-04-05), proposes: ML-DSA-44 only, witness
version 2, `OP_2 <SHA256(pubkey)>`, witness `[sig, pubkey]` with exact
sizes, a 4,096-byte element limit for v2, a PQ witness discount (factor
8), a phased block weight increase to 12 and then 16 million WU, Bech32m
addresses (`rvn1z...`), liboqs (MIT) as the implementation, and BIP9 on
bit 11 at 85%. Points to raise there:

- bit 11 is already `transfer_overflow` at v4.8.0;
- raising the block weight limit is a hard fork for nodes that enforce
  the current limit, not part of the soft fork;
- the sections read here do not say how assets (ownership tokens in
  particular) move to PQ outputs;
- ML-DSA-only has no fallback if the scheme is broken; a hybrid or an
  SLH-DSA alternative costs little to specify now.

## Migration path

1. **Now (no consensus change).** Ship the wallet changes above. Ask
   pools, exchanges and explorers to stop reusing addresses and paying to
   public keys. Tell issuers to keep ownership tokens on addresses that
   have never been spent from, and to move them after every use.
2. **Specification.** One RIP for PQ outputs (scheme or schemes, witness
   version, address format, sighash, limits, asset handling), aligned
   with RIP-25. Reference implementation using a vetted, permissively
   licensed library (liboqs is MIT; PQClean is mostly public domain or
   MIT per scheme; the NIST reference code for ML-DSA is public domain /
   Apache-2.0), all compatible with Ravencoin's MIT licence.
3. **Testnet**, then a BIP9 soft fork on main net.
4. **Migration tooling.** Wallet "move everything exposed to PQ
   addresses", ownership tokens first; exchange and hardware wallet
   support.
5. **Later, and only by community decision:** what to do with coins that
   never move — leave them, or restrict spends from exposed ECDSA keys
   after a long deadline, possibly with a hash-based proof (for example a
   commitment to the HD seed made in advance) for owners of unexposed
   P2PKH coins. This is a policy choice with property-rights
   consequences; it is listed, not recommended.

## A prototype of the soft fork?

Not built. A clean prototype needs a vendored ML-DSA implementation
(liboqs or PQClean), a new witness version in the interpreter, signing
and key storage in the wallet, an address format, and a decision on
assets. That is a project of its own and should follow the RIP, not
precede it; RIP-25's author lists the same pieces. There is no
`exp-pq-signatures` branch.
