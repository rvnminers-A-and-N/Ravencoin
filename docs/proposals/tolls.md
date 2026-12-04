# Tolls (asset royalties)

Status: approved by the owner on 2026-12-04, as written here (change log of the joint text, 2026-12-04 tolls item); G9 and G4 below approved the same day.

Appendix A of the joint assets_v2 text, the same on Evrmore and Ravencoin. Tolls were first written by Evrmore's developers
in v2.0.0test (fields, CalculateToll's limits, the change rule, `getcalculatedtoll`); this branch is written from the
text, which corrects that code (section 8). Code: `src/assets/tolls.{h,cpp}`, the version 3 forms in
`src/assets/assetsv2.cpp`, the rule in `Consensus::CheckTxAssets`, the parent's terms in `ConnectBlock`, the wallet in
`CWallet::CreateTransactionAll`. Tests: `src/test/assets/toll_tests.cpp` (shared vectors `src/test/data/toll_vectors.json`),
`test/functional/feature_tolls.py`.

## Upgrade notes

- New deployment `tolls`, bit 16, not scheduled outside regtest. Needs `assets_v2`.
- Asset database: records with toll data use version byte `03`; a release without tolls refuses them (reindex to go back).
- New RPCs `updatetoll`, `estimatetransfertoll`, `getcalculatedtoll`; toll keys in `options`; `gettransaction` field
  `tolls`; `getassetdata` toll fields.
- v2.0.0test's testnet formats (`abcdef01`, bit 29) are not read.


By the owner's order tolls come last on Ravencoin. Nothing above depends on them. They are a deployment of their own,
`tolls`, on **bit 16** on both chains (not 14, not 15 which `pq_v2` takes, not 29 of v2.0.0test), with the mechanics of
section 2 (threshold 1815 of 2016, 22 windows LOCKED_IN, parent state). Not scheduled on any main net or testnet; regtest
starts it at once (`-vbparams=tolls:...` moves it). Tolls are active for a block when `tolls` **and** `assets_v2` are
active for its parent. Implemented as feat/tolls on both chains (docs/proposals/tolls.md there); vectors:
tools/toll_vectors.json (src/test/data/toll_vectors.json, the same file on both chains, from tools/gen_toll_vectors.py).
Tolls were first written by Evrmore's developers in v2.0.0test; the rules below correct that code (see A.8).

## 1 Formats (T-1, T-2)

Version `03` of `Q` and `R` is version `02` (sections 6.1 and 6.2, every field and rule) followed by a toll section:

| Size | Field | Value |
|---|---|---|
| 8 | toll_amount | i64, coin base units per whole unit (10^8 base units) of the asset. `Q`: 1 to `MAX_MONEY`. `R`: 0 to `MAX_MONEY` |
| 1 + n | holder | `str`: exactly a K (25), S (23) or A (25 bytes) base script, section 3 |
| 1 | toll_flags | bit 0 toll_amount_mutable, bit 1 holder_mutable; bits 2 to 7 zero (2 and 3 kept for a percentage mode, X-7) |

- **T-1** Nothing may follow toll_flags. A wrong length, version other than `02`/`03`, toll flag bits 2 to 7:
  `bad-asset-v2-payload`. toll_amount out of range: `bad-asset-toll-amount`. holder not exactly K, S or A:
  `bad-asset-toll-holder`. The name rules of version 2 hold (`bad-asset-v2-name`): root, sub, unique and restricted only,
  so qualifiers, sub-qualifiers, channels, owner tokens and mineable assets never have a toll (owner's decision; Evrmore's
  `issuequalifierasset` took toll arguments, D-14). An `R` of version 3 with operation 3 (remint): `bad-asset-v2-operation`.
- **T-2** Version 3 data is valid only in a block with tolls active (decided by the parent): `tolls-not-active` (mempool:
  the next block). Version 2 data and the legacy letters stay valid; an `R` of version 2 leaves the toll terms as they are.
  The record keeps `issue_version` 2 and `record_version` 2; the toll terms are fields of their own.

Example (TQ-001): `03 01 06 544f4c4c4544 00e8764817000000 00 | 8096980000000000 19 76a914<20 x 11>88ac 03` is TOLLED,
1000 units, units 0, reissuable, toll 0.1 per unit to K(11..11), both toll flags set.

## 2 Record (T-3)

The record gets toll_amount, holder, toll_amount_mutable, holder_mutable (stored only for assets issued with version 3;
the database form is section 6.3's with version byte `03` and these four fields after the others). For an `R` of
version 3, against the record before it, in this order:

1. The record has no toll data, or its toll_amount is 0: `bad-asset-toll-none` (a toll is set at issue, never from 0).
2. A toll flag from 0 to 1: `bad-asset-v2-flag`.
3. toll_amount above the record's: `bad-asset-toll-raise`.
4. toll_amount changed while toll_amount_mutable is 0: `bad-asset-toll-amount-immutable`.
5. holder changed while holder_mutable is 0: `bad-asset-toll-holder-immutable`.

Then the four fields are the `R`'s. Operation 2 (metadata, 1 coin burn) that changes only toll terms is a change for
M-6. A unique is updated with operation 2 and its root's owner token (F-4, F-5). Undo restores the whole prior record.
A toll of 0 is kept as toll data with amount 0 (no toll, for good).

## 3 CalculateToll (T-5)

For tollable t and toll_amount a, both 1 to `MAX_MONEY`:
`toll(t, a) = min(MAX_TOLL, max(MIN_TOLL, floor(t * a / 10^8)))`, `MIN_TOLL` = 5,000 base units (0.00005 coins),
`MAX_TOLL` = 10^17 (1,000,000,000 coins). The product needs 128 bits; an implementation without them splits
t = tq * 10^8 + tr and a = aq * 10^8 + ar: if tq * aq > 10^9 the result is `MAX_TOLL`, else
`tq*aq*10^8 + tq*ar + aq*tr + floor(tr*ar/10^8)` fits in i64 (below 4.4 * 10^18) and is clamped. This is v2.0.0test's
value at every point (its four branches are the same split), with the clamp applied **per output**.

## 4 What a transaction owes (T-4, T-6)

Computed for every transaction in a block with tolls active, after the rules of section 11:

1. Credit: for each asset input (any letter), credit[(name, base script of the coin)] += its amount. Coins without a
   K, S or A base give no credit. **HTLC inputs (G4)**: an input whose coin has a P2SH base and whose scriptSig's last
   push is a redeem script that hashes to that base and is byte for byte one of the two known HTLC templates
   (asset-offers.md 2.1 `evrlight` and 2.2 `sisyphus`, below) adds to credit_any[name] instead.
2. Walk the `t` outputs in output order. Skip owner tokens (`NAME!`), outputs whose base is the script of the chain's
   global burn address (`EXBurnXXXXXXXXXXXXXXXXXXXXXXZ8ZjfN`, `RXBurnXXXXXXXXXXXXXXXXXXXXXXWUo9FV`; regtest and testnet
   theirs) or of its **burn-mint address** (G9: `EXBurnMintXXXXXXXXXXXXXXXXXXXbdK5E`, `RXBurnMintXXXXXXXXXXXXXXXXXXYqLr8T`;
   regtest and testnet theirs), and assets without toll data or with toll_amount 0, **in the state of the block's
   parent** (T-6).
3. c = min(amount, credit[(name, base)]); credit -= c; then a = min(amount - c, credit_any[name]); credit_any -= a;
   c += a; tollable = amount - c. If tollable > 0:
   required[holder] += toll(tollable, toll_amount). A sum above `MAX_MONEY`: `bad-txns-toll-out-of-range` (D-15).
4. **T-7** For every holder, the sum of the values of the outputs whose script is byte for byte the holder must be at
   least required[holder]: else `bad-txns-toll-insufficient`. Coin outputs to other scripts, and outputs without a
   destination, are ignored, never refused (D-1). The toll is coin to the holder, not a fee: miners can't take it.

**G9 (approved by the owner 2026-12-04): a burn is not a sale.** Both burn addresses are toll-free: the global
one and the burn-mint one (what is burnt there can be reminted by the issuer, assets-v2-spec). A toll on a burn would make
the holder pay to destroy units.

**G4 (approved by the owner 2026-12-04): a swap pays the toll once**, when the asset is locked into the HTLC:
that is an ordinary transfer to a new P2SH script and pays as any. The claim and the refund out of the HTLC pay none, for
up to what the HTLC held, to any scripts and split as they like; more of the asset in the same transaction (from other
inputs) pays as usual. The templates are recognised by their bytes only: direct pushes of exactly 1 (the `0x20` size),
32 (the hash) and 33 bytes (the keys) and a locktime of `OP_1`..`OP_16` or a minimal positive number of 1 to 5 bytes:

```
evrlight: 82 01 20 88 a8 20 <H:32> 87 63 21 <recipient:33> 67 <locktime> b1 75 21 <refund:33> 68 ac
sisyphus: 63 82 01 20 88 a8 20 <H:32> 88 21 <recipient:33> 67 <locktime> b1 75 21 <refund:33> 68 ac
```
Keys and hash are not looked at (a script that runs the same but is encoded otherwise is no template, and pays). Locking
an asset into such a script costs a full toll, so the exemption gives nothing that a plain transfer doesn't: one toll per
change of hands through an HTLC. Without it the asset paid twice per swap (funding, then claim), and a refund paid the
seller's own toll for getting it back.

T-6: the toll terms (and whether an asset has any) are those of the parent of the block. An asset issued earlier in the
same block has none yet; an update earlier in the same block applies from the next block. The mempool uses the tip,
which is the same thing for the next block, and drops transfers when a block or a reorganisation changes the terms of
their asset.

Credit, decided: "any input's script" (decisions.md 2026-11-30) is read as **any script among the inputs of that asset,
up to what that script brought in, used up in output order**. Not one pool per asset: then any holder of a dust amount
could add it as an input to a sale and take the whole sale toll-free (TX-006). Not coin inputs: a buyer's coin input
would make his receiving script free. So change can go back to any script the asset came from (several, split), never
to a fresh one for free; a consolidation into one of the input scripts pays for what the others brought (TX-008).

## 5 Policy, wallet and RPC

- Mempool: as consensus with the tip as parent; version 3 data not relayed before activation; one update per asset in
  the mempool (F-7) covers toll updates. Toll outputs are ordinary coin outputs (5,000 base units are above dust).
- Wallet: adds one coin output per holder with the exact toll; sends change of a tolled asset back to its input scripts,
  each up to what it brought (restricted: only scripts that pass the verifier), so change pays nothing; shows the tolls
  (`estimatetransfertoll`, `gettransaction` field `tolls`).
- Every other builder (G3) uses one helper, `CWallet::AddTolls` (over `AddTollOutputs` in assets/tolls.cpp): given the
  transaction and the coins it spends (or looking them up in the wallet, the mempool and the UTXO set), it adds a coin
  output per holder for what isn't paid yet, by the tip's terms when tolls are active, and returns the sum, which the
  builder funds. For HTLC claims and refunds before signing, the caller passes the redeem scripts. Used by
  `spendassetauth`, `createassetauthtx` and `walletassetauthop` (paid with the fee: from the address or from the wallet,
  reported as `tolls`); the PSBT funding, `createoffer`/`takeoffer`, `createhtlc`/`claimhtlc`/`refundhtlc` and
  `sweepprivkey` call it on their branches.
- RPC: existing positions stay. Toll terms are keys of `options` on `issue`, `issueunique`, `issuerestrictedasset`,
  `reissue`, `reissuerestrictedasset`, `updatemetadata`, `createrawtransaction`: `toll_amount`, `toll_address` (a K, S or A
  address), `toll_amount_mutable`, `toll_address_mutable` (both default true at issue), `version` 3. New: `updatetoll`,
  `estimatetransfertoll`; `getcalculatedtoll` keeps its name and arguments; `getassetdata` and decoded scripts show
  `toll_amount`, `toll_address`, `toll_holder` (hex), `toll_amount_mutable`, `toll_address_mutable`.
- State digest (U-6): a line of an asset with toll data ends in `|T|toll_amount|holder hex|am|hm`; other lines unchanged.

## 6 Activation and upgrade

Nodes without the deployment refuse version 3 data, so they split at the first toll issuance after activation; before
it nothing they accept differs. A node upgraded after activation catches up from that block; no reindex is needed
because no toll data can exist in its database. Going back to a release without tolls after a toll issuance needs a
reindex (it can't read the version 3 records: "asset record: unknown version").

## 7 Vectors

tools/toll_vectors.json: `calculate_toll` (72: every branch, both clamps, the 10^9 bound, rounding), `issue` (24) and
`update` (10) encodings with reject reasons, `record` (15) update rules, `tx` (33) whole-transaction cases (credit, order,
burn and burn-mint, minimum per output, two assets one holder, P2SH/P2AH bases, the sum bound, HTLC lock, claim, refund
and their bound). Both chains' unit tests run all of them, and toll_htlc_templates the template bytes.

## 8 Corrections to v2.0.0test

| v2.0.0test | Here |
|---|---|
| deployment bit 29, read from the tip (D-2, D-6) | bit 16, the block's parent |
| `abcdef01` record marker, toll fields in every record | version `03` of Q/R; database version `03` only with toll data |
| holder as an address string | the base script; K, S and A (P2AH) holders |
| credit: the whole input of the same address, for every output to it | per script, used up in output order |
| sum per address without bound (D-15) | `bad-txns-toll-out-of-range` above `MAX_MONEY` |
| tolls on qualifiers through the RPC (D-14) | not encodable |
| toll terms of the moment, in block order | the parent's terms |
| coin outputs without destination: refused (D-1) | ignored |
| `LogPrintf` per output in consensus | none |

Not done (open): the percentage mode (X-7: bits 2 and 3 of toll_flags are kept for it, so it needs no new version);
"no toll for a Consume" waits for consumable assets (bit 5 of the flags).

