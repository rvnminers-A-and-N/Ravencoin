<pre>
  RIP: (unassigned)
  Title: assets_v2, the features together
  Authors: Austin L.; the parts have their own authors, see "Credit"
  Status: Draft
  Type: Standards Track (Consensus, hard fork)
  Created: 2026-12-01
  License: MIT
  Implementation: branch feat/assets-v2 (v4.8.0)
</pre>

## What it is

One hard fork, deployment `assets_v2`, BIP9 bit 14, with everything below or nothing. Nothing is scheduled: main net and
testnet start in 2100.

| Part | Text | Where the rules are |
|---|---|---|
| Assets on P2SH, restricted assets included | [assets-on-p2sh.md](assets-on-p2sh.md) | S, X |
| Pay to asset hash (P2AH), typed tags and freezes | [p2ah.md](p2ah.md) | P, N |
| Mineable assets (issue #1120) | [mineable-assets.md](mineable-assets.md), [format](mineable-assets-format.md), [pools](mineable-assets-pools.md) | C, T |
| Version 2 records: metadata, permanent hash, burn and remint | [assets-v2-metadata.md](assets-v2-metadata.md) | F, M, R, H |
| Verifiers of up to 80 characters | here | V |
| The deployment, the base rules, the digest | here | A, S, U, L |

The letters are the rule numbers of the joint text for Ravencoin and Evrmore. Its vectors for Ravencoin are in
`assets_v2_vectors.json` next to this file, with the commit of this branch that ran them.

## Credit

P2AH, its preimage, chains and most of its RPCs: **Tyler Hess (Tylerlhess)**, #1283 and Evrmore #12, with hardening by
**jeongho (shuu-beep)**. The roll-over of unclaimed payouts: **Tylerlhess**, #1292. Mineable assets: proposal #1120 by
**wolfsokta**. Versioned asset data, permanent hash, metadata update, burn and remint: **Evrmore's developers**
(2.0.0test). Assets on P2SH: #873 and Evrmore. Their commits carry their names in this branch.

## Activation

| | Main net, testnet | Regtest |
|---|---|---|
| Window, threshold | 2016, 1815 (90%) | 144, 108 |
| Windows in LOCKED_IN | 22 (44,352 blocks, 30.8 days) | 1 |
| Protocol version | 70031 | 70031 |

- **LOCKED_IN** (A-2) is longer than in BIP9: `BIP9Deployment::nLockedInPeriods`. Every other deployment has 1, which is
  BIP9. In regtest, `-vbparams=assets_v2:start:end:lockedin`.
- **The state is that of the block's parent** (A-4), in `GetAssetsV2Height(pprev)`: the height at which it became active on
  the chain of `pprev`, or -1. Everything gets that number, and a coin is read by its own height (`IsAssetsV2Coin`). No rule
  reads the tip.
- **Before activation a block is valid if and only if v4.8.0 takes it** (A-6), see "Before activation".
- **Peers** below 70031 are disconnected after the first block with assets_v2, and refused from then on (A-8).
- One reason, `assets-v2-not-active`, from the mempool. Blocks get v4.8.0's reasons.

## Output forms

```
K = 76 a9 14 <20> 88 ac      P2PKH
S = a9 14 <20> 87            P2SH
A = 76 a9 14 <20> 87 77      P2AH
asset output = base || c0 || push("rvn" || letter || data) || 75        letters t q o r, new: Q R
```

Every letter and every asset type on every base. What is new (S or A base, letters Q and R) has one encoding (S-1,
`bad-asset-v2-envelope`); K with the old letters is read as v4.8.0 reads it (S-2).

| Output | Rule |
|---|---|
| `c0` right after S or A, or Q or R after any base, and not exactly the form | `bad-asset-v2-envelope`, or the payload's own reason |
| opcode at byte 25 and marker at 27 or 28 after anything else (S-5) | `bad-txns-asset-base`; `OP_RETURN` is exempt. Main net has 125 such outputs, none spendable: 101 after 25 zero bytes, 24 after scripts that start with `c0` |
| `c0 15`, `c0 21` (N-1) | one of the two typed forms, else `bad-txns-null-data-typed`; in a coinbase `bad-txns-coinbase-contains-asset-txes` |
| `c0 50` (V-1) | the verifier is the first push, and nothing follows it |
| value on an asset output (S-7) | refused, on `r` and `R` too |
| amount 0 on S, or in an R (F-6) | valid, but never a coin |

### Where it is checked

`CheckTransaction` and `CheckBlock` have no context and their results are cached (A-5). They leave a transaction with an
output that means one thing before and another after (`CScript::HasAssetV2Form`: Q, R, `c0` after S, a verifier that isn't a
direct push) to `ContextualCheckAssetForm`, which runs in `ContextualCheckBlock` and in the mempool with the state. When
active it also checks the table above for every output, coinbase included. `ConnectBlock` does the rest in the order of the
joint text, section 11.

### Before activation

v4.8.0 never looked at the other outputs of an issuance or a reissue, so a block can carry any of the new forms today. They
are coins and data without meaning, and stay that: an S-form coin from before is a hash lock (its redeem script isn't run,
its sigops aren't counted, `SCRIPT_ASSET_P2SH_OLD_COIN`), an A-form asset is credited to the key hash of the same bytes, a
Q or R is nothing, a typed tag tags nobody. The P2SH branch decided by shape and by the tip instead. A block with such an
output would have split an upgraded node from the others before activation, so this changed here.

EvrLight's library writes transfers with a byte before the marker: `c0 <n+1> 13 "rvn" t ...` instead of `c0 <n> "rvn" t ...`.
v4.8.0, like Evrmore 1.1.0, takes them through the branch of its parser that looks for the marker one byte later (meant for
`OP_PUSHDATA1`). That form, on P2PKH or P2SH, with exactly `13` and the letter `t`, counts as the one encoding of its transfer
(`IsPaddedAssetTransfer`), the same rule as on Evrmore: in blocks and in the mempool; on P2SH from activation, as any asset
on P2SH here. Any other byte there, any other letter, any other base: `bad-asset-v2-envelope` as before. (approved by the
owner 2026-12-04, as on Evrmore). Main net has no output of that form (4,653,863 blocks, 2026-12-04); it has four transfers
on P2PKH with `1a` in that place, from one wallet. They are coins from before and read as v4.8.0 read them; a new output like
them is refused from activation.

### From the scan of the main net

4,653,023 blocks, 2026-12-03. No output of the P2AH form, so the P2AH rule covers every coin of that form from activation
(P-8, `fAssetAuthEarlyCoins`; the testnets aren't scanned and stay off). No output starts with `c0 15` or `c0 21`. The longest
verifier output has 34 bytes, so no stored verifier changes its meaning (V-2). S-5: see the table above; 128 bare public keys
have `c0` at byte 25 by chance and no marker, and aren't touched.

## How the parts meet

| Parts | What happens |
|---|---|
| Mineable, P2AH, P2SH | Claims go to K, S or A bases. The fund share goes to the base that holds the fund token before the block, whatever it is. `getblocktemplate` has `"bases": ["pubkeyhash", "scripthash", "assetauth"]` |
| Mineable, metadata | An update of the root moves its owner token, and the fund share with it. The mineable asset's own record is fixed (C-10) |
| P2AH, uniques with metadata | An update neither moves nor copies the unique, and its output is no key (F-6). A unique issued with Q is a key |
| P2AH, burn and remint | Burns and remints with units or tokens at a token-controlled address. Remint needs a transaction from `createrawtransaction` ("update") |
| Restricted, P2AH, P2SH | Holders are told apart by their base: a tag or freeze of one says nothing about the others with the same 20 bytes |
| Burn-mint holder | A K script. The same bytes on S or A are other holders and don't count |

## State and undo

`getassetstatedigest` (hidden, for tests) covers assets, owner tokens, tags, freezes, global freezes, verifiers and mineable
schedules (U-6). Undo of a block with assets_v2 takes everything from records of what was there before (U-2): `W` + block
hash for updates, burns, tags, freezes and global freezes, in order; `g` + block hash for the schedules. Nothing is inferred
from the transaction, and both are kept for good, so that `-checklevel=4` and `invalidateblock` have them at any depth.
v4.8.0's own undo data is used for blocks before activation only.

`getassetsetinfo ( verbose )` is the public counterpart, what `gettxoutsetinfo` is for coins: the height and hash of the tip,
counts, and one digest of the whole asset state, the same on every node at that block, with or without `-assetindex`. It is
meant for comparing nodes and for checking a bootstrap against a published value. Its lines are those of
`getassetstatedigest` and one balance line for each asset and output base with units, read from the unspent outputs, each in
the reading of its height: `B|<asset>|<base, hex>|<units in the smallest unit>`. Owner tokens have their `O` lines and no
balance line. The digest is the SHA256 of all lines, sorted as bytes, each followed by a line feed (serialization version 1,
field `version`); a kind of line that a later deployment adds to `getassetstatedigest` is part of it and is counted in
`other_records`. The call reads the whole set of unspent outputs twice.

The asset database remembers the first block that was connected with the rules, and the best block of each write. A node
that was upgraded after the activation finds none, one that went back to an older release for a while finds another best
block; both ask for `-reindex-chainstate` (the block files are fine; the chain state is rebuilt from them), or for `-reindex`
if the older release refused a block with assets_v2: `-reindex-chainstate` keeps the block index and its marks of invalid
blocks. A node of an older release that refused the first block with assets_v2 and stopped below the activation needs
nothing: while no block was connected with the rules, the upgraded node clears the marks of blocks with assets_v2 at start,
says so in its log, and checks them again.

When the next block is the first with assets_v2, the mempool drops what was accepted by the old reading; on the way back it
drops what needs the new one.

## RPC

The features' documents list theirs. New here: `createrawtransaction` takes `options`, `permanent_ipfs_hash(es)` and CIDv1 in
`issue`, `issue_unique` and `issue_restricted`, and a new operation `update` (reissue, metadata, remint).

## How the slices map to reviewable pull requests

Each is the next one's base. 1 to 4 change nothing that can happen before activation.

| # | Pull request | From | Size |
|---|---|---|---|
| 1 | Deployment: bit 14, 22 windows, protocol 70031, `GetAssetsV2Height`, `IsAssetsV2Coin` | `feat/assets-v2` | small |
| 2 | Reading by state: `IsAssetScript(..., fAssetsV2)`, the envelope, `ContextualCheckAssetForm`, S-5, V-1 | `feat/assets-v2` | medium |
| 3 | Assets on P2SH: script checks, sigops, wallet, index | `rip-assets-p2sh` with 2 | large |
| 4 | Version 2 records, burn and remint: formats and rules, then RPC and wallet | `feat/assets-v2-metadata` | large, two PRs |
| 5 | P2AH: slices 1 to 9 of its document, then the wallet (10 to 12) | `feat/p2ah` | large, two or three PRs |
| 6 | Typed tags and freezes | `feat/p2ah` | small |
| 7 | Mineable assets: registry and rules, then template and RPC | `feat/mineable-assets-v2` | large, two PRs |
| 8 | Undo records for tags and freezes, digest, start marker, mempool at the boundary | `feat/assets-v2` | small |
| 9 | Vectors and the combined tests | `feat/assets-v2` | medium, tests only |
| 10 | GUI | not here | |

3 needs 2 because of "Before activation". 5 needs 4 only for uniques with letter Q. 7 needs 3 and 5 only for where claims may
go: without them it is K only.

## Upgrade notes

**Everybody.** It is a hard fork: a node below this release stops at the first block with one of the new forms, and is
disconnected by upgraded nodes. Upgrade before the end of LOCKED_IN, 30.8 days after lock-in; `getblockchaininfo` shows the
state. Upgraded too late, or back from an older release: start once with the option the node names (`-reindex-chainstate`, or `-reindex`). Going back to an older release needs `-reindex` there, and it stays on
the old chain. Disk formats change only for what uses the new forms.

**Burns.** Sending asset units to 25 zero bytes or another made-up script in front of the asset data is refused from
activation (S-5). Use the global burn address, or the burn-mint address for units that may be reminted.

**Users.** Old assets keep their terms: nothing that was sold as fixed becomes changeable. Addresses that start with `r` can
hold assets, those that start with `H` (test: `J`) are token-controlled addresses, spent by moving a token; a lost token is a lost address. Back up the
preimages that `listassetauthaddresses` shows. Don't sign other people's transactions that move an owner or unique token with
old software.

**Pools.** Upgrade before signalling. Nothing is required of the coinbase: claims of mineable assets are optional, per asset
all or nothing, and described by `getblocktemplate`'s `mineable` object. The payout base may be P2PKH, P2SH or P2AH. An asset
output that is no claim still makes a block invalid, now also behind P2SH, and so does `c0 15`, `c0 21`, or an asset opcode
after P2SH or P2AH that isn't the exact form: coinbase builders that write arbitrary scripts should test against regtest.

**Exchanges and custodians.** Index assets by base: an asset on `S` or `A` is not at the P2PKH address with the same bytes.
Before this, software that reads bytes 3 to 22 of an A-form output credits the wrong address. Credit deposits only from an
upgraded node. Multisig custody of assets works with the usual `createmultisig` and `signrawtransaction`. The supply of an
asset can change by remint without its total changing: use `circulating` in `getassetdata`. Mineable supply matures like
coinbase coin.

**Explorers and indexers.** New letters Q and R with a version byte, `asset_script_type` in decoded outputs, address index
type 3 (P2AH) and assets with type 2 (P2SH), typed null data, registrations in `OP_RETURN`, coinbase asset outputs. Read an
output by the state of its block: the forms mean nothing in blocks below the activation height, also after a reindex. An R
with amount 0 is not an output anybody has. Nodes with `-addressindex` need no reindex on Ravencoin: no entry changes its key.

## Tests

| Test | What |
|---|---|
| `src/test/assets/assets_v2_tests.cpp` | Vectors ADDR, PREFIX, ENV, VERIFIER, ACT; that the features' files hold the same vectors as the joint text and all are run; the base rules; forms by state; old coins; wrapped witness spends; pairs of features |
| `p2ah_tests`, `assets_v2_record_tests`, `mineable_tests`, `asset_p2sh_tests` | The features' own, with the remaining vectors |
| `test/functional/feature_assets_v2.py` | Before, at and after the boundary with all forms; each pair; a block by block walk back and 60 blocks deep, compared with a node that only went forward; restart, `-checklevel`, `-reindex-chainstate`, `-reindex`; a process that ends between any two writes of a flush (`-dbcrashratio`, `-assetcrashratio`); peers; an upgrade after activation. With `RVN_OLD_RAVEND` set to a v4.8.0 `ravend`, against the real one |
| The features' functional tests | Unchanged in substance |

`-checklevel=4` runs over the blocks with everything but tags: v4.8.0 itself stops at a block with a tag.

## Not here

GUI (the slices' documents list what each needs), fuzz targets, a testnet rehearsal, tolls (not part of assets_v2), the scan
of Ravencoin's main net that decides `fAssetAuthEarlyCoins` (off here) and S-5's base.
