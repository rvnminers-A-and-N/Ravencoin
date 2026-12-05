# assets_v3: the second shared asset deployment of Ravencoin and Evrmore

| | |
|---|---|
| Status | Draft 1, written ahead of time at the owner's request (2026-12-04). For review by the maintainers of both chains. Nothing here is scheduled. |
| Type | Hard fork (consensus), with policy, RPC, wallet, Qt and index parts |
| Chains | Ravencoin and Evrmore, identical rules, formats, reject reasons and RPCs on main net, testnet, regtest and devnet |
| Builds on | `assets_v2` (docs/proposals/assets-v2.md and the joint text), `tolls` (docs/proposals/tolls.md) |
| Code | branch `feat/assets-v3` on both chains: `src/assets/assetsv3.{h,cpp}`, the version 2 forms in `src/assets/assetsv2.cpp`, tolls in `src/assets/tolls.cpp` |

This text is the specification of the four items that `assets_v2` left for a second deployment (asset-expansions X-5, X-6,
X-7 and Evrmore's planned item 3):

1. **Consumable assets**: flag bit 5 of the version 2 issue data, and a consume operation any holder can perform.
2. **Asset timelocks**: expiring unique assets (by height) and "not before" transfer outputs.
3. **Percentage tolls**: a second toll mode, a share of the coin paid to the seller, on top of the fixed-amount tolls.
4. **CIDv1 metadata hashes** in transfer messages (issue and update data already have them since `assets_v2`, H-1).

Terms, notation and rule numbers of the joint `assets_v2` text (sections 1 to 18) and of the tolls text (T-1 to T-7, G4,
G9) are used as they are there. "Coin" is RVN or EVR. Amounts are base units. `U` is the chain's unique-asset issue burn
(5 coins on both chains). Rule numbers of this text: AV (activation), CS (consumable), EX (expiry), NB (not before),
PT (percentage tolls), CID (CIDv1), DB (database), L3 (mempool and relay).

## 1. Activation

| Parameter | Ravencoin main | Evrmore main | Testnets | Regtest | Devnet |
|---|---|---|---|---|---|
| name, bit | `assets_v3`, **20** | same | same | same | same |
| window / threshold | 2016 / 1815 (90%) | same | 2016 / 1815 | 144 / 108 | n/a |
| start (median time past) | `DEPLOYMENT_START_TBD` (2100-01-01: not scheduled) | same | same | 0 | always active |
| timeout | start + one year (`DEPLOYMENT_WINDOW`) | same | same | none | n/a |
| `locked_in_periods` | 22 | same | 22 | 1 | n/a |
| `gbt_force` | true | same | true | true | true |

Bits in use: 14 `assets_v2`, 15 `pq_v2`, 16 `tolls`, 17 `vote_tokens`, 18 `vault_assets`, 19 `fee_split`. Bit 20 is free
on both chains. The dates are the owner's and the Evrmore maintainers' to set; this text sets none.

- **AV-1** The rules of this text apply to a block when `assets_v3`, `assets_v2` and `tolls` are all ACTIVE for the
  block's **parent** (A-4). "Active" below means that. The mempool uses the state for the block after the tip.
- **AV-2** States, LOCKED_IN extension (A-2), timeout (A-3) and finality are those of `assets_v2`. There is no flag day.
- **AV-3** Before activation a block is valid if and only if it is valid for the same release without this text. The new
  forms of this text are refused in blocks where `assets_v2` is active with the reasons `assets_v2` gives them
  (`bad-asset-v2-payload`, `bad-asset-v2-envelope`), and where it isn't they mean what they meant before (A-6).
- **AV-4** What a coin is depends on the block that created it (A-6): a lock (NB) is read only from coins created in a
  block where `assets_v3` is active (`IsAssetsV3Coin`: the coin's height is at or above the first such height).
- **AV-5** No new P2P protocol version. Nodes without the deployment split at the first block that uses a new form.

## 2. Consumable assets (CS)

An issuer marks an asset consumable at issue. Any holder may then consume units: they are destroyed for good, counted in
the record, and the consumption is visible to everyone (a redeemed ticket, a used voucher, an item used in a game).

### 2.1 The flag

| Data | Bit 5 (`0x20`) of the flags byte |
|---|---|
| `Q` (issue v2, versions `02` and `03`) | `consumable`: the asset can be consumed |
| `R` (update v2, versions `02` and `03`) | the **new** value of `consumable`, like bits 0 to 2 (6.2) |

- **CS-1** Bit 5 is valid in `Q` for every name `Q` takes (root, sub, unique, restricted). Owner tokens, qualifiers,
  channels, mineable, vote and vault (`^`) assets are never consumable (their forms have no such bit).
- **CS-2** Flags stay one-way (M-1): an `R` may clear `consumable` (1 to 0, which ends consumption for good) but never set
  it (`bad-asset-v2-flag`). An `R` that should keep it MUST carry bit 5. A record of version 1, or of version 2 issued
  without the bit, is not consumable.
- **CS-3** Before activation, with `assets_v2` active, bit 5 stays `bad-asset-v2-payload` in `Q` and `R`.

### 2.2 The consume operation

The **consume address** of each network is a provably unspendable address made from text (AD-4):

| Network | Address | Hash160 |
|---|---|---|
| Ravencoin main | `RXConsumeAssetXXXXXXXXXXXXXXYQE3GH` | `f07e7fd002968cf3ff6a67cf2131c5811e311608` |
| Evrmore main | `EXConsumeAssetXXXXXXXXXXXXXXYyPtDR` | `9a1e3fccb9b2ffc80d96c038a6e0467c56e1788a` |
| Testnet, regtest (both) | `n1ConsumeAssetXXXXXXXXXXXXXXZKnv8u` | `d7f3ee2e670079577b17d4d5acaf0a4c390bf4ac` |
| Ravencoin devnet | `dXConsumeAssetXXXXXXXXXXXXXXYjPX86` | `c3160b7680a60faf92dcf0163244dbb4e05964c0` |
| Evrmore devnet | `vEConsumeAssetXXXXXXXXXXXXXXZfj6Tx` | `4847ede3d14246cd002538da3de727dbd548af09` |

The **consume holder** is the P2PKH script of that address. To consume, a holder sends units with an ordinary `t` output
to the consume holder. The `t` message field, if present, is the consumption's memo (a receipt, a CID of the redemption
record).

- **CS-4** In an active block, a `t` output whose base is the consume holder is a consumption. Its asset MUST have a
  record that is consumable in the state before the transaction (the parent, then earlier transactions of the block):
  else `bad-asset-v3-not-consumable`. Owner tokens and every other non-consumable asset therefore can't be sent there.
- **CS-5** Conservation is the existing rule: a consumption is a transfer output, so inputs = transfers + consumptions.
- **CS-6** Accounting: the record's `consumed_total` grows by the amount (DB-1). `circulating` becomes
  `total - currently_burned - consumed_total`. A consumed unique keeps its record; its name is never issued again.
- **CS-7** Consumption is final: consumed units are never reminted (R-1 to R-6 count only the burn-mint holder) and the
  coin at the consume address can't be spent (no key exists).
- **CS-8** Tolls: a consumption owes no toll (as burns, G9): a `t` output to the consume holder of an asset that is
  consumable by the parent's state is skipped in step 2 of T-4, like an output to a burn address.
- **CS-9** Restricted assets: freezes of the input holders and global freezes apply as to any transfer; the verifier is
  evaluated against the consume holder as against the burn-mint holder (R-5). An issuer who wants holders to consume tags
  the consume address or uses the verifier `true`.
- **CS-10** A consumption may carry a lock (NB): it is pointless and allowed. It may carry a CIDv1 memo (CID).
- **CS-11** Before activation a `t` to the consume address is an ordinary transfer to an address nobody can spend from,
  with no accounting. The address is in `IsBurnAddress` from this release on (B-1): snapshots and rewards skip it.
- **CS-12** Coinbase transactions never consume (their asset outputs are claims only, C-12).

**Explicit consumption** (owner's answer to Q-4: consume stays a transfer, with an additive form that carries a reason).
A `t` output may end in a consume suffix instead of a lock:

```
t data = str(name) || i64 amount || 43 53 || u8 len || reason (len bytes, 0 to 28)
```

- **CS-13** In an active block, a `t` output with the consume suffix is a consumption. Its base MUST be the chain's global
  burn holder, and it MUST carry no hash field and no message expiry: else `bad-asset-v3-consume`. Its asset MUST be
  consumable as in CS-4 (`bad-asset-v3-not-consumable`), with CS-5 to CS-10 and CS-12 as for the transfer form. The reason
  is opaque bytes (wallets write UTF-8 text); it is not stored in the record. A plain `t` to the global burn holder stays a
  burn. The suffix is recognised only when exactly `3 + len` bytes (or that and the parsers' `OP_DROP`) remain after the
  name and amount.
- **CS-14** Releases without assets_v3 read the output as a transfer of the units to the global burn address: a burn
  (28 bytes keep the suffix and the `OP_DROP` below the 33 bytes at which the legacy reader takes a hash field). Before
  activation the form is refused for relay (L3-1) and, being on a P2PKH base, carried by blocks with that old meaning.

Events: every consumption is a transfer to a known address, so the address index lists them all
(`listassetconsumptions`, section 9), and the record carries the sum.

## 3. Expiring unique assets (EX)

### 3.1 Format

| Data | Field |
|---|---|
| `Q`, flags bit 6 (`0x40`) | `expiry`: after the permanent hash (or where it would be), before the toll section of version 3: `u32 duration` in blocks, little-endian |

- **EX-1** Bit 6 is valid only for a unique (`base#tag`) and only in `Q`: on any other name, or in `R`, the data is
  `bad-asset-v3-expiry`; so is a duration of 0 or above 2^31 - 1. Bit 6 is `bad-asset-v2-payload` before activation (CS-3
  applies to it as well). Bit 7 stays zero.
- **EX-2** The record's `expiry_height` is the issuing block's height plus the duration. Only a renewal (RN-5) changes it.
- **EX-3** Burn (a default the owner may change before activation, Q-2: the constants `EXPIRY_FLOOR_DIVISOR` 100 and
  `EXPIRY_FULL_PRICE_BLOCKS` 525,600 in `assetsv3.h`): each unique of an issuance costs `U` without expiry, and `max(U / 100, min(U, U x duration / 525,600))`
  with one (integer division; 525,600 blocks are one year of one-minute blocks). The issuance's burn output to the unique
  burn address is exactly the sum over its uniques (`bad-txns-issue-unique-asset-burn-outpoints-not-found`). On both
  chains: 0.05 coins at the shortest, 5 coins at one year and longer, linear in between (Evrmore's table: one hour for
  0.05, unlimited for 5).

### 3.2 Rules

A unique is **expired** for a block at height `h` when its record has `expiry_height > 0` and `h >= expiry_height`.

- **EX-4** A transaction in a block at height `h` that spends a coin of an expired unique MUST send every unit of it to the
  chain's global burn holder, consume it if the unique is consumable (CS-4, CS-13), or renew it (RN): else
  `bad-txns-asset-expired`. It can't move to another script, can't be locked into an HTLC and can't be offered.
- **EX-5** An expired unique gives no authority. A transaction that spends one, and also a P2AH input whose preimage
  names it, is invalid (`bad-txns-asset-expired-key`), whatever other names that input lists. (Expiring keys make
  time-limited vault access; a key that has run out does not open the vault, even to burn it.)
- **EX-6** An `R` (operation 2) of an expired unique: `bad-txns-asset-expired`.
- **EX-7** The name of an expired unique may be issued again once its grace period is over (RI, owner's answer to Q-3).
- **EX-8** Expiry needs no other state: the record is read in the state before the transaction, as for CS-4.

### 3.3 Grace period, renewal and issue again (RN, RI)

The **grace period** `G` of a chain is a parameter: 43,200 blocks (30 days of one-minute blocks) on main and test net
of both chains, 10 on regtest, 60 on the devnets. 43,200 is a default the owner may change before activation
(`nUniqueGraceBlocks` in `chainparams.cpp`).

A renewal is a `t` output of the unique with a renewal suffix in the place of the lock:

```
t data = str(name) || i64 amount [ || hash field [ || i64 message expiry ] ] || 52 4e || u32 duration
```

- **RN-1** The suffix is exactly 6 bytes, `52 4e` ("RN") then `u32 duration` (1 to 2^31 - 1), recognised like the lock
  (NB-1); a `t` has a lock or a renewal, never both.
- **RN-2** In an active block at height `h`, a renewal output MUST name a unique whose record has `expiry_height E > 0`,
  the transaction MUST spend a coin of its current generation (RI-3), `h` MUST be below `E + G`, and `max(E, h) + duration`
  MUST NOT exceed 2^31 - 1; one renewal per name and transaction: else `bad-asset-v3-renew`.
- **RN-3** A transaction with renewals pays the sum of `UniqueIssueBurnAmount(duration)` (EX-3) over them as one output of
  exactly that amount to the unique burn address (`bad-asset-v3-renew-burn`). It MUST NOT issue any asset
  (`bad-asset-v3-renew`).
- **RN-4** A renewal is allowed before the expiry (an extension) and in the grace period, where it is the exception to
  EX-4. The renewal output is a transfer for every other rule (the unique moves to its base; tolls, verifier and freezes
  apply). EX-5 still applies to the renewing transaction: the unit is expired until the renewal is connected.
- **RN-5** Record: `expiry_height` becomes `max(E, h) + duration`. Undo: event `RENEW` with the prior record (DB-2).
- **RN-6** The name of a unique in its grace period can't be issued again (`bad-asset-v3-name-in-grace`).
- **RN-7** Releases without assets_v3 read a renewal as a plain transfer (the legacy reader leaves the 6 bytes). Before
  activation it is refused for relay; blocks take it on P2PKH with the old meaning and refuse it on P2SH and P2AH as the
  strict envelope does (as NB-7).

- **RI-1** From `h >= E + G` the name of an expired unique may be issued again, by the ordinary unique issue (the root's
  owner token, the burn of EX-3, any options); before that `bad-asset-v3-name-in-grace`. Names without expiry never are.
- **RI-2** The issue replaces the record: the new unique's record with `generation_height = h` (database version 04),
  `consumed_total` and burns counted afresh. The database keeps the first issue's height and block. Undo: event `REISSUE`
  with the prior record; disconnecting the block restores it.
- **RI-3** A coin of the unique created below `generation_height` is of the earlier generation: expired for good, it may
  only go to the global burn holder as a plain transfer (no consumption, no renewal), gives no authority (EX-5), and no
  transaction spends coins of both generations of a name (`bad-txns-asset-expired`). Balances and the address index show
  such a unit until it is burned; wallets offer to burn it.

## 4. "Not before" outputs (NB)

A lock is a suffix of the `t` data. The legacy parser stops before it (it reads a hash field only with 33 bytes or more
left and an expiry only with 8), so the coin is an ordinary transfer to every reader; the lock is a rule on its spend.

```
t data = str(name) || i64 amount [ || hash field [ || i64 message expiry ] ] [ || 4e 42 || u32 not_before ]
```

- **NB-1** The suffix is exactly 6 bytes: `4e 42` ("NB") then `u32 not_before` (little-endian, 1 to 2^31 - 1). The renewal
  (RN-1) and consume (CS-13) suffixes take the same place; a `t` carries at most one of the three. It is
  recognised only when exactly those 6 bytes remain after the legacy fields; anything else stays what it was (ignored on
  P2PKH, refused by the strict envelope on P2SH and P2AH, S-1).
- **NB-2** Only `t` outputs carry locks; issue, owner, reissue and update outputs never do. A mineable claim with a
  lock is `bad-cb-mineable-output` (C-4).
- **NB-3** In an active block at height `h`, `not_before` MUST be above `h` (`bad-asset-v3-lock-height`).
- **NB-4** A coin with a lock, created in an active block (AV-4), may be spent only in a block at height
  `h >= not_before`: else `bad-txns-asset-locked`. The mempool tests the block after the tip.
- **NB-5** A locked output is a transfer for every other rule: conservation, verifier and freezes, tolls (it is tollable,
  its base gets credit when it is spent), balances and the address index (the holder holds it, locked).
- **NB-6** A locked owner or unique token can't move before `not_before`, so it authorises nothing (P-4) until then.
- **NB-7** Before activation, with `assets_v2` active, a lock on a P2SH or P2AH base is `bad-asset-v2-envelope` (S-1);
  on P2PKH it is carried as the base releases read it and means nothing (AV-4).
- **NB-8** Locks are by height only (X-6: determinism). A time lock is a P2SH script with `OP_CHECKLOCKTIMEVERIFY`.

## 5. Percentage tolls (PT)

The fixed toll (tolls.md) can't follow a price. A percentage toll takes a share of the coin the seller receives in the
same transaction, with the fixed amount as its floor.

### 5.1 Format

The toll section of version `03` data (T-1) becomes:

| Size | Field | Value |
|---|---|---|
| 8 | toll_amount | as T-1 (the floor, per whole unit) |
| 1 + n | holder | as T-1 |
| 1 | toll_flags | bit 0 toll_amount_mutable, bit 1 holder_mutable, **bit 2 percentage, bit 3 bps_mutable, bit 4 minimum**; bits 5 to 7 zero |
| 2 | bps | only with bit 2: `u16` basis points, little-endian, 1 to 1000 (0.01% to 10%) |
| 8 | toll_min | only with bit 4: `i64` coin, the flat minimum per transaction, 1 to MAX_TOLL (10^17) |

- **PT-1** Nothing follows toll_min (bps without bit 4; toll_flags without bit 2). Bit 3 or bit 4 without bit 2 is malformed:
  `bad-asset-v2-payload` (as T-1 treats unknown flags). bps outside 1 to 1000: `bad-asset-toll-bps`. An `R` with toll_amount 0 (which ends the toll for good, A.2) MUST NOT have bit 2
  (`bad-asset-toll-bps`).
- **PT-2** Bits 2 to 4 are `bad-asset-v2-payload` before activation (T-1 as it stands). toll_min outside its range:
  `bad-asset-toll-min`.
- **PT-3** Record update (after A.2's steps 1 to 5, against the record before the `R`):
  6. bps_mutable from 0 to 1: `bad-asset-v2-flag`;
  7. bps above the record's (a fixed toll becoming a percentage one included): `bad-asset-toll-raise`;
  8. bps changed while bps_mutable is 0: `bad-asset-toll-bps-immutable`.
  Then bps and bps_mutable are the `R`'s (an `R` without bit 2 sets bps 0: the toll becomes fixed, if allowed by 7 and 8).

### 5.2 What a transaction owes

T-4 is computed as before, per output, giving `fixed(X)`: the sum of `toll(tollable, toll_amount)` over the `t` outputs of
asset X (A.3, clamped per output), and `tollable(X)`, the sum of their tollable amounts. For an asset X whose terms (of
the parent, T-6) have bps above 0 and with `tollable(X) > 0`:

- **PT-4** `sources(X)` = the base scripts of the inputs that carry X, except inputs spent out of a known HTLC (G4).
  `net(s)` = the values of all outputs whose script is `s`, minus the values of the coin inputs (inputs without an
  asset) whose script is `s`. `paid(X) = max(0, sum of net(s) over sources(X))`.
- **PT-5** `percent(X) = min(MAX_TOLL, floor(paid(X) x bps / 10,000))`, exact in 64 bits as
  `floor(paid / 10000) x bps + floor((paid mod 10000) x bps / 10000)`.
- **PT-6** The holder of X is owed `max(fixed(X), percent(X))` for X (instead of `fixed(X)`); sums per holder and the bound
  `bad-txns-toll-out-of-range` are T-4's, payment is T-7's (`bad-txns-toll-insufficient`).
- **PT-7** Only the seller's net receipt counts: coin sent back to the seller's own scripts from the seller's own coin is
  netted out, so change never raises the toll. A payment to another script of the seller is not seen and pays only the
  floor; that is inherent (X-7) and the wallets pay to the source script (section 9). Two percentage assets from one
  script in one transaction each count the whole receipt; wallets don't combine them.
- **PT-8** HTLC (G4): a swap pays once, at lock time, where normally nothing is paid to the seller in the same
  transaction: the floor. Claims and refunds pay nothing, as before. Percentage tolls are collected on same-chain sales
  where the payment and the asset are in one transaction (PSBT offers).
- **PT-9** Burns and consumptions owe nothing (G9, CS-8).
- **PT-10** Flat minimum (owner's answer to Q-5): for an asset X with toll_min above 0 and `tollable(X) > 0`, the holder is
  owed `max(fixed(X), percent(X), toll_min)` for X: the minimum once per asset and transaction, whatever the number of
  outputs. Burns and consumptions owe nothing, so no minimum either.
- **PT-11** Record update, with PT-3: a toll_min above the record's is `bad-asset-toll-raise`; a changed toll_min while
  bps_mutable is 0 is `bad-asset-toll-bps-immutable`. An `R` without bit 2 sets toll_min 0 (allowed by these two rules).

## 6. CIDv1 in transfer messages (CID)

- **CID-1** From activation, the hash field of a `t` (any base, any asset type, the memo of a consumption included) may be
  the 38-byte CIDv1 field of H-1: `01 24 01 <codec> <mh> 20 <32>`, codec `55` (raw) or `70` (dag-pb), multihash `12`
  (sha2-256) or `1e` (blake3). The message expiry and the lock may follow it.
- **CID-2** Before activation, with `assets_v2` active: on P2SH and P2AH bases it is `bad-asset-v2-envelope` (S-1); on
  P2PKH it is what the base releases read (32 bytes of the 36, no meaning) and it is not relayed.
- **CID-3** The legacy `q` and `r`, mineable registrations (version 1) and tags keep the two old forms (H-2 unchanged for
  them). `Q` and `R` have had CIDv1 since `assets_v2`.
- **CID-4** The message database keeps the 36 bytes; RPCs show `b...` (H-3). Messages stay non-consensus.

## 7. Database, undo and reorganisations (DB)

- **DB-1** The asset record gets `consumable`, `consumed_total`, `expiry_height`, `toll_bps`, `toll_bps_mutable`,
  `toll_min`, `generation_height`. A record with any of them non-zero is written with database version `04`: the version
  `03` fields (toll fields always present, empty when there is no toll), then `i8 consumable`, `i64 consumed_total`,
  `i32 expiry_height`, `u16 toll_bps`, `i8 toll_bps_mutable`, `i64 toll_min`, `i32 generation_height`. Other records keep
  their form, byte for byte.
- **DB-2** Undo: each consumption (`CONSUME`, both forms) and renewal (`RENEW`) stores the prior record
  (`CAssetRecordUndo`, after the transaction's other record events, in output order), restored in reverse order. An
  issuance's undo removes the record as before, except an issue again (`REISSUE`, RI-2), whose undo restores the prior
  record; an `R`'s undo restores the whole prior record (v3 fields included).
- **DB-3** A lock is part of the coin's script and an expiry part of the record: neither needs data of its own.
  Disconnecting a block restores both with the coins and records.
- **DB-4** State digest (U-6): a line of an asset with v3 data ends in `|V3|consumable|consumed_total|expiry_height|bps|bpsm|toll_min|generation_height`
  (after the toll part if any). Other lines are unchanged.
- **DB-5** A release without this text refuses version `04` records ("asset record: unknown version"): going back after
  the first v3 record needs a reindex. A node upgraded after activation catches up without one.
- **DB-6** Reorganisation across activation: blocks above it are disconnected with their undo; the mempool drops what the
  new tip can't take (L3-3).

## 8. Mempool and relay (L3)

- **L3-1** Not active for the next block: a transaction with any new form is refused, non-standard,
  `assets-v3-not-active`: `Q`/`R` with flag bits 5 or 6 or toll flag bits 2 to 4, a `t` with a lock, a renewal, a consume
  suffix or a CIDv1 message (any base), a `t` to the consume address.
- **L3-2** All rules of the next block apply at acceptance (CS-4, CS-13, EX-4 to EX-6, NB-3, NB-4, RN, RI, PT).
- **L3-3** After a reorganisation or a new block the mempool drops transactions the next block can't take: new forms when
  `assets_v3` is no longer active, spends of locks that are no longer mature (the height went down), moves of uniques that
  have now expired (the height went up), and transfers whose toll terms changed (tolls.md).
- **L3-4** Standardness of the forms is that of `assets_v2` (L-4): a lock adds 6 bytes, a CIDv1 field 4.

## 9. RPC, wallet and Qt

Same names, arguments and results on both chains. New arguments go last; new keys go in `options` (13.1).

| Call | Change |
|---|---|
| `issue`, `issuerestrictedasset` | `options`: `consumable` (bool, default false); toll keys `toll_bps` (1 to 1000), `toll_bps_mutable` (default true with `toll_bps`), `toll_min` (coin, needs `toll_bps`) |
| `issueunique` | `options`: `consumable`; `expires_in` (blocks, for every tag of the call); the burn of EX-3 |
| `reissue`, `reissuerestrictedasset`, `updatemetadata`, `updatetoll` | `options`: `consumable` (false clears it; absent keeps it), `toll_bps`, `toll_bps_mutable`, `toll_min` |
| `consume` (new) | `asset_name qty ( "memo" "change_address" "asset_change_address" "reason" )`: sends `qty` to the consume address; `memo` an IPFS hash, txid or CIDv1. With `reason` (up to 28 bytes, no memo) the explicit form of CS-13 instead. Returns the txid |
| `renewunique` (new) | `asset_name blocks ( "to_address" )`: renews (RN) a unique of the wallet, with the burn of RN-3. Returns the txid |
| `listassetconsumptions` (new) | `asset_name ( count start )`, needs `-addressindex`: `[{txid, vout, height, amount, memo or reason}]`, both forms |
| `transfer` | 8th argument `not_before` (height; 0 none) |
| `listlockedassets` (new, wallet) | `[{txid, vout, asset, amount, address, not_before, blocks_left}]` |
| `getassetdata` | `consumable`, `consumed_total`, `circulating` (CS-6), `total_issued`, `active_supply` (circulating, 0 for an expired unique: Q-6), `expiry_height`, `expired` (for the next block), `grace_end_height`, `renewable`, `generation_height` (RI-2), `toll_mode` (`fixed` or `percentage`), `toll_bps`, `toll_bps_mutable`, `toll_min` |
| `getburnaddresses` | `consume_address` |
| decode calls | `Q`: `consumable`, `expires_in`; toll part `toll_bps`, `toll_bps_mutable`, `toll_min`; `t`: `not_before`, `renew_blocks`, `consume_reason`; CIDv1 messages as `b...`. `createrawtransaction` takes `not_before`, `renew_blocks`, `consume_reason` in `transferwithmessage` |
| `estimatetransfertoll` | percentage terms: shows the floor and notes that the percentage applies to the seller's receipt |

Errors as 13: -8 bad parameter, -32600 called before activation ("assets_v3 is not active").

Wallet: never selects a locked coin before `not_before`, nor an expired unique except for `consume` or a burn; for a
percentage-toll asset it pays the toll on the receipt it sees (G3 helper `AddTollOutputs` computes PT-4 from the whole
transaction). Offers of percentage-toll assets put the seller's payment on the asset's source script.

Qt: the issue dialog has "Consumable", for uniques "Expires after (blocks)" with the burn shown, and "Percentage toll
(basis points)" with "may be lowered"; the asset list and details show consumable, consumed, expiry and locked amounts;
an asset's menu has "Consume..." (amount and memo); the send dialog has "Not before (block)".

## 10. Interactions with every assets_v2 feature

| Feature | Rule |
|---|---|
| P2SH assets (S base) | every new form is valid on S: consumable assets held in scripts, locks on S outputs, CIDv1 memos. Consumptions come from any base. |
| P2AH (A base) | locks valid on A outputs; a locked key can't move so it authorises nothing (NB-6); expired uniques never authorise (EX-5); consumable assets in a vault are consumed by an authorised spend. The consume address is a K base and is no key. |
| Mineable (`&`) | never consumable, never expiring (registration data has no such fields); claims carry no lock (NB-2); fund tokens may be locked in ordinary transfers. |
| Names (`LABEL.RVN`) | names are roots and subs: a name issued consumable can be consumed (it then resolves to nothing); names can't expire (only uniques do); a name's token can be locked (it then can't be re-pointed before the height). |
| Vault assets (`^NAME`) | not consumable, no expiry, no tolls (their own forms); their `t` outputs may carry a lock (melt waits for it). |
| Vote tokens (`BASE^PART`) | not consumable, no expiry, no tolls; may be locked (still counted as held). An expired unique (and a unit of an earlier generation, RI-3) does not vote (owner's answer to Q-6): it weighs 0 as a vote source from its expiry height on; the vote-tokens code adds this rule with the record's `expiry_height` and `generation_height`. |
| Tolls, fixed | unchanged; PT adds the percentage on top as `max`. Consumptions are toll-free (CS-8). |
| Offers (PSBT `SINGLE\|ANYONECANPAY`) | an offer of a percentage-toll asset pays the seller on the asset's source script and the taker adds `max(floor, percent)` with the G3 helper; locked coins and expired uniques can't be offered (the spend would be invalid). |
| HTLC templates | G4 unchanged; PT-8. An expired unique can't be locked into an HTLC (EX-4); a lock on an HTLC output delays the claim and the refund alike. |
| PSBT | no signing change; decoding shows the new fields; the funding helper adds percentage tolls. |
| PQ outputs | assets reach PQ holders through P2SH-wrapped programs: the S-base rules apply. A PQ-held asset's source script for PT-4 is that S base. |
| RBF | G6 unchanged; a replacement is checked against every rule here like a new transaction. |
| Burn and remint | consumed units are never reminted; `circulating` subtracts both. Consumable and remintable may be combined. |
| Restricted | CS-9; locks and expiry follow the verifier and freezes as any transfer. |
| Messages | a CIDv1 memo is a message like any other; channels and expiry unchanged. |

## 11. Test vectors

Unit tests (`src/test/assets/assets_v3_tests.cpp`, the same file on both chains) check these bytes and every rule
above by number; the functional tests are `feature_assets_v3_*.py` with one join test over the `assets_v2` features.

```
Q, consumable root:   02 20 04 41434d45 00e40b5402000000 00                         (ACME, 100 units, units 0)
Q, expiring unique:   02 40 0b 41434d45237469636b6574 00e1f50500000000 00 a0050000   (ACME#ticket, 1440 blocks)
toll section, 2.5%:   00e1f50500000000 19 76a914<20 x 11>88ac 07 fa00              (floor 1 coin, amount and holder mutable, percentage, bps 250)
t with lock:          04 41434d45 00e1f50500000000 4e42 10270000                   (ACME, 1 unit, not before 10000)
toll section, minimum: ... 1f fa00 80f0fa0200000000                                 (as above with bps_mutable and a minimum of 0.5 coin)
t, renewal:           0b 41434d45237469636b6574 00e1f50500000000 524e 50cd0000     (ACME#ticket, renew by 52560 blocks)
t, explicit consume:  04 41434d45 00e1f50500000000 4353 08 72656465656d6564          (ACME, 1 unit, reason "redeemed")
```

`src/test/data/assets_v3_vectors.json` has the percentage vectors, PT-101 to PT-104 with a minimum.

The toll flags `0f` would add bps_mutable. The burn of EX-3 for 1440 blocks is max(0.05, 5 x 1440 / 525600) = 0.05 coins
(5,000,000 base units); for 52,560 blocks 0.5 coins; for 600,000 blocks 5 coins.

## 12. Questions for the owner and the Evrmore maintainers, and the answers

- **Q-1** Dates (testnet first, main net later) and whether `assets_v3` should also wait for a minimum height. *Open.*
  The deployment is slotted for integration round 12; testnet and main net stay `DEPLOYMENT_START_TBD`.
- **Q-2** The expiry burn curve EX-3 (1% floor, linear to one year). *Answer: build the curve as specified, clearly
  marked as a default the owner can change before activation.* It is two constants and one function (EX-3).
- **Q-3** Re-issuing the name of an expired unique. *Answer: allowed after a grace period in which the old holder can
  still renew.* Section 3.3: grace `G` (43,200 blocks by default), renewal RN-1 to RN-7, issue again RI-1 to RI-3 with a
  generation height in the record, so that a unit of the earlier generation can only be burned.
- **Q-4** Consume as a transfer to an address or as a record operation. *Answer: keep the transfer, and add an explicit
  consume form that can carry a reason; old parsers see it as a burn.* CS-13, CS-14.
- **Q-5** Percentage tolls see only payments to the source script (PT-7). *Answer: keep that, and add an optional flat
  minimum per toll alongside the percentage.* PT-10, PT-11 (toll flags bit 4, `toll_min`).
- **Q-6** Expired uniques in vote sources and supply. *Answer: expired uniques don't vote; supply RPCs report both the
  active supply (excluding expired) and the total issued.* `getassetdata` `active_supply` and `total_issued` (section 9);
  the voting rule is in section 10 for the vote-tokens code.
- **Q-7** CIDv1 in mineable registrations and in tags. *Answer: CIDv1 goes into mineable registrations, in a later
  deployment.* Nothing changes here (CID-3).
