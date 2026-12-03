<pre>
  RIP: (unassigned)
  Title: Version 2 asset records: metadata, permanent hash, burn and remint
  Authors: Austin L., after Evrmore 2.0.0test by Evrmore's developers
  Status: Draft
  Type: Standards Track (Consensus, hard fork, part of assets_v2)
  Created: 2026-11-30
  License: MIT
  Implementation: branch feat/assets-v2-metadata (v4.8.0, assets_v2)
</pre>

## Abstract

Two new asset forms, issue `Q` and update `R`, with a version byte. They
give an asset three flags that only ever go from 1 to 0 (reissuable,
metadata_mutable, remintable), a second hash that can be set once and never
changed, an update of the metadata that costs 1 RVN and issues nothing, and
units that can be minted again after they were sent to the burn-mint address.

Nothing changes for assets that exist. No record is upgraded by a transfer, a
burn or a read, and an asset that was sold as fixed stays fixed.

## Credit

Versioned asset data, the permanent hash, the metadata-only update, the
update of unique assets, burn and remint with their counters, and the RPC
names (`updatemetadata`, `remint`, `getburnaddresses` and the keys of
`getassetdata`) come from **Evrmore 2.0.0test** (commit `88fc8c74c`, EvrDev;
MIT). No code was copied; the code here is written against the joint text.
The differences are listed at the end.

## Specification

The rules are those of the joint `assets_v2` text for Ravencoin and Evrmore
(sections 2 to 6, 10, 12, 13). The numbers (F-1, M-1, ...) are its numbers.

### Activation

`assets_v2`, BIP9 bit 14, 1815 of 2016. Not scheduled on main net or testnet;
always started on regtest. Whether a rule applies to a block is decided from
its **parent** (`IsAssetsV2ActiveAfter(pindex->pprev)`), for the mempool from
the tip. No tip state is read while a block is validated.

`CheckTransaction` has no context and is cached. For a transaction with the
letters it checks only what is no question of context;
`ContextualCheckAssetForm` does the rest, in `ContextualCheckBlock` and in the
mempool. Before activation it runs the checks of v4.8.0, so that the result
and the reason are those of v4.8.0.

**What a coin is goes by the height of its output** (`IsAssetsV2Coin`). A
legacy issuance or reissue never looked at the other outputs of its
transaction, so before activation a block can contain an output that looks
like `Q` or `R`. It is a coin with a script nobody reads, then and afterwards:
no units, no update, and it enters the UTXO set also when its amount field is
0. Without that rule such outputs could be prepared before activation and
turned into units after it.

### Output (S-1)

```
76 a9 14 <20> 88 ac  c0  push("rvn" letter data)  75      letter: 51 "Q" or 52 "R"
```

Minimal push, nothing after `75`, data that decodes and re-encodes to the
same bytes; otherwise `bad-asset-v2-envelope`. The base may be P2PKH,
P2SH or P2AH ([assets-v2.md](assets-v2.md)). Value 0.

### Hash fields (H-1)

`12 20 <32>` CIDv0, `54 20 <32>` transaction id, `01 24 01 <55|70> <12|1e> 20
<32>` CIDv1. RPCs show `Qm...`, hex and `b...` (base32, lower case).

### Issue (6.1) and update (6.2)

```
Q:  02  flags  str(name)  amount:i64  units  [metadata hash]  [permanent hash]
R:  02  operation  flags  str(name)  amount:i64  units|ff  [metadata hash]  [permanent hash]
flags: 1 reissuable, 2 metadata_mutable, 4 remintable, 8 metadata hash present, 16 permanent hash present
```

| Operation | Amount | Units | Hashes | Burn, exactly, to the reissue burn address |
|---|---|---|---|---|
| 1 reissue | 0 to the maximum | unchanged or not lower | allowed | 100 RVN |
| 2 metadata | 0 | ff | allowed | 1 RVN |
| 3 remint | 1 or more | ff | none | 0.1 RVN |

Names: root, sub, unique, restricted. A unique is issued with amount 1, units
0, not reissuable and not remintable, and takes only operation 2. Everything
else about an issuance is as for the legacy letter `q`, about an update as
for `r`: the last output, the owner token moved (for `ROOT#TAG` it is
`ROOT!`), an output that is exactly the burn, one update per transaction.

An `R` output with amount 0 is never a coin (F-6): it isn't in the UTXO set,
not in the address indexes, and doesn't move a unique.

### Record (6.3)

`issue_version`, `record_version`, the flags, both hashes, `burned_total`,
`currently_burned`.

- Flags go from 1 to 0 only (`bad-asset-v2-flag`).
- While `record_version` is 1, metadata_mutable and remintable are the value
  of reissuable. The first `R` makes it 2 and stores the flags. An asset with
  `issue_version` 1 never has mutable metadata with a fixed supply.
- A new metadata hash needs metadata_mutable (`bad-asset-v2-metadata-immutable`).
- The permanent hash is set once (`bad-asset-v2-permanent`). An asset with
  `issue_version` 1 that is fixed can only make its current hash permanent.
- Operation 2 must change something (`bad-asset-v2-no-change`).
- `r` is refused for a version 2 record (`bad-reissue-v1-on-v2-asset`).

### Burn and remint (10)

Every `t` output of a root, sub or restricted asset to the burn-mint address
in a block with assets_v2 raises both counters. Operation 3 mints at most
`currently_burned`, as of the block before plus earlier transactions of the
block, and lowers it. The total doesn't change; circulating is total minus
currently burned. Verifier and global freeze apply to both outputs of a
restricted asset.

| Network | Burn-mint address |
|---|---|
| main | `RXBurnMintXXXXXXXXXXXXXXXXXXYqLr8T` |
| testnet, regtest | `n1BurnMintXXXXXXXXXXXXXXXXXXbVTQiY` |

### Choices where the text leaves room

Each of them has a test. They should go into the joint text, one way or the
other.

| # | Case | Here |
|---|---|---|
| 1 | Operation 1 for an asset that isn't reissuable; unknown asset | `bad-asset-v2-not-reissuable`, `bad-asset-v2-not-found` |
| 2 | Operation 1: total too large, amount doesn't fit the units; lower units | `bad-asset-v2-amount`; `bad-asset-v2-operation` |
| 3 | Remint amount that doesn't fit the units | `bad-asset-v2-amount` (section 4 asks for it) |
| 4 | Operation 3 that clears reissuable or metadata_mutable | `bad-asset-v2-operation` |
| 5 | A verifier output with operation 2 or 3 | `bad-asset-v2-operation`: a new verifier costs a reissue |
| 6 | Range of `burned_total` | 21 billion units burned and reminted four times don't fit 64 bits. An update that would make `burned_total` + circulating larger than 2^63 - 1 is refused (`bad-asset-v2-remint-amount`, operation 1: `bad-asset-v2-amount`) |
| 7 | Two verifier changes in one block | the last one counts |
| 8 | `metadata_mutable` in `options` of an update, not given | unchanged, like remintable |
| 9 | A block with several updates of an asset | valid, in order; the mempool holds one (`asset-update-already-in-mempool`) |
| 10 | Digest line of a version 1 record | effective flags |

## Implementation

| File | What |
|---|---|
| `src/assets/assetsv2.{h,cpp}` | Formats, hash fields, the record rules as functions of a record and an update, counters, digest |
| `src/script/script.cpp` | The envelope (`IsAssetV2Script`) and the looser `HasAssetV2Letter`, which tells who has to pass it |
| `src/consensus/tx_verify.cpp` | `ContextualCheckAssetForm`, the letters in `CheckTxAssets` |
| `src/assets/assettypes.h`, `assetdb.*` | Record and undo on disk |
| `src/assets/assets.cpp` | Cache, wallet construction |
| `src/rpc/assets.cpp` | RPCs, `getassetstatedigest` (hidden, U-6) |

`fAssetsV2` on the parsing functions says whether the output belongs to a
block with assets_v2. It defaults to false, the reading of v4.8.0. Wallet and
display code passes true.

**On disk.** A record without version 2 data has the bytes it always had. One
with it starts with a length that v4.8.0 refuses (U-5), then a version byte,
then every field. Undo (`W` + block hash) holds, per event in the order of the
block, the complete record as it was (U-2), also for a legacy reissue in a
block with assets_v2. It is written whenever a block is connected, so that it
is there after `-reindex-chainstate` (U-3). `DisconnectBlock` needs exactly
the entries that match the transactions, otherwise it stops and asks for
`-reindex-chainstate`.

**Interrupted writes (U-4).** From activation on, a marker in the asset
database is set before the chain state is written and erased after the asset
databases. If it is there at start, what was interrupted shows in the coins
database. Within the write of the chain state: the asset databases are still
those of the old tip, and `ReplayBlocks` brings both to the new one (spent
assets come from the undo data). After it: the asset databases may be written
in part, and counters can't be applied twice, so the chain state and the asset
databases are rebuilt, as for a coins database ahead of the block index
(v4.8.0). On a pruned node the user is asked for `-reindex`. This covers a
stopped process; for a power failure it depends on the order in which the three
databases reach the disk.

**Cache.** Lookups take this cache before `passets`, an issuance that is
undone takes its changes with it, and a changed record keeps the height and
block of its issuance on disk.

## RPC

| Call | Arguments | Result |
|---|---|---|
| `issue`, `issueunique`, `issuerestrictedasset` | today's, then permanent hash(es), `options` | as today |
| `reissue`, `reissuerestrictedasset` | today's, then `permanent_ipfs`, `options` | as today |
| `updatemetadata` | asset_name ( change_address new_ipfs permanent_ipfs options ) | txid |
| `remint` | asset_name qty to_address ( change_address remintable=true ) | txid |
| `getburnaddresses` | | object |
| `getassetdata` | asset_name | today's, and `version issue_version metadata_mutable remintable permanent_ipfs_hash permanent_txid burned_total currently_burned reminted_total circulating` |
| `getassetstatedigest` (hidden) | ( verbose ) | `bestblock digest lines` |

`options`: `metadata_mutable`, `remintable`, `version`; unknown keys are -8.
Errors: -32600 "assets_v2 is not active", -8, -5, -4, and -26 with the
consensus reason. `reissue` takes the version 2 form when the record is
version 2. `decodescript` and `decoderawtransaction` show every field.

## Differences from Evrmore 2.0.0test

| Evrmore 2.0.0test | Here |
|---|---|
| Version found by looking at the first four bytes of the data | New letters and a version byte |
| Metadata of a fixed asset can change after activation, its old hash becomes permanent | Only if the asset was issued mutable |
| A burn or the first reissue upgrades the record, and that isn't undone | Nothing implicit; undo is the whole record |
| Rules switch on the state of the tip | The state of the block's parent |
| Burns count before activation | Counted from activation on |
| Remintable by default | Opt-in for new assets |
| Tolls in the same format | Not part of assets_v2 |
| `nExpiringTime` without a rule | Not there |

## Not here

- S-5 (other 25 byte prefixes), P2SH and P2AH bases, typed tags, mineable
  assets: the other branches of assets_v2.
- GUI: the reissue dialog still makes legacy reissues and shows the refusal
  for a version 2 record.
- `createrawtransaction` makes legacy issuances and reissues only.

## Tests

`src/test/assets/assets_v2_record_tests.cpp` (with the vectors of the joint
text for ISSUE, UPDATE, FLAGS, REMINT, DIGEST, the P2PKH part of ENV and the
burn addresses in `src/test/data/assets_v2_record.json`) and
`test/functional/feature_assets_v2_metadata.py` (set `RVN_OLD_RAVEND` to a
v4.8.0 `ravend` to use it as the node without the deployment).

The functional test compares the state digest at every height from activation
on: of a node that disconnects block by block, and of a node that got the
blocks in order and never disconnected one. It runs `-checklevel=4` over all
blocks before the first tag; v4.8.0 doesn't pass it on a chain with tags.
An interrupted write is tested only as far as the marker in the database.

## Merging with the other branches

`feat/p2ah` passes `bool fAssetAuth` and `int nAssetAuthHeight` through the
same functions, at the same places, with the same meaning (block or coin with
assets_v2); `GetAssetAuthHeight` and `GetAssetsV2Height` are the same
function. Keep one of each. After the merge, `IsAssetV2Script` takes the base
size from the base (23 or 25) and `HasAssetV2Letter` needs no change; the
holder of an `R` or `Q` output is its base. `ContextualCheckAssetUpdate` and
`AssetBurnFromOutput` read the K base only where the text says so (the
burn-mint holder is a K script).

`feat/mineable-assets-v2` adds the mineable burn address, `AssetType::MINEABLE`
and the registry. The burn address is added here with the same lines, for
`getburnaddresses`. `&` names are refused by `Q` and `R` because only root,
sub, unique and restricted names pass, and aren't counted as burns.

The commit "Add the assets_v2 deployment" is on all three branches.
