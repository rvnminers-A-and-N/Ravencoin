# Mineable assets

Status: **implemented for review** on the `feat/mineable-assets-v2` branch
(`rip-mineable-assets` with `rip-assets-p2sh` merged in), behind the shared `assets_v2` deployment
(bit 14), which is not scheduled on main net or testnet.

Companion documents:
- [mineable-assets-format.md](mineable-assets-format.md): the registration
  payload, byte for byte, with test vectors;
- [mineable-assets-pools.md](mineable-assets-pools.md): pools, solo
  miners, stratum, explorers and wallets.

## The spec this follows: issue #1120

RavenProject/Ravencoin issue #1120, "Mineable Assets - Enhancement",
opened by wolfsokta on 2021-11-05 (originally a Medium post, "Ravencoin
Mineable Assets and Grafted PoW", 2021-10-08). Still open. The comments
note that the Ravencoin Foundation put a $10k bounty on it (2022-01-13).
Two pull requests implement it: #1254 (NiftyRaven, 2024, an
`issuemineable` RPC) and #1292 (Tylerlhess, 2026, see "Comparison with
#1292").

What #1120 specifies:

- A new asset type, issued over time **to the miners who win the RVN
  coinbase** ("co-mining with Grafted Proof of Work"): a successful RVN
  miner also receives the scheduled amount of the asset.
- The issuer must already hold the **root asset's ownership token**
  (`MYCORP!`); for a mineable sub-asset, that ownership token.
- Parameters: asset name (matching an owned root); total quantity;
  amount per issuance block (the total must be divisible by it); every
  n-th block (1 = every block, 60 = hourly; CLI default 10, range
  1-10080); units (0-8); an optional **funding amount**, a part of each
  issuance that goes to the current address of the root ownership token
  (less than the per-block amount); an IPFS hash.
- **Cost:** 1 RVN per issuance block, at least 500 RVN, to keep the
  number of mineable assets (and coinbase growth) down. Worked examples:
  21M units at 100/block is 210,000 issuance blocks and 210,000 RVN; at
  6,000 every 60 blocks, 3,500 RVN.
- CLI: `issuemineable "asset_name" qty per_block nth_block units
  fund_amt change_address has_ipfs ipfs_hash`, and `issuemineabletestrun`
  to show cost and duration.
- Names start with `&`; sub-assets use `/`.

Everything below takes #1120 as the requirement. The option comparison
is there to check that choice, not to replace it.

## Options compared

### (a) Coinbase issuance on a schedule (issue #1120)

The coinbase of an issuance block may carry transfer outputs of the
mineable asset: the per-block amount minus the funding amount to the
miner, the funding amount to the issuer. Consensus checks them against
the registered schedule.

- Consensus: one new transaction kind (registration), one new rule on
  coinbases, one new piece of state per asset (the schedule). Uses the
  existing asset machinery for everything after the coinbase.
- Security: inherits RVN's proof of work directly. Nothing to attack
  separately.
- Miners: extra reward without extra work. Pools must pass the asset on
  to their miners, or keep it.
- Cost: coinbase size grows by up to two outputs per asset due in that
  block.

### (b) Merge-mined asset sub-chains

Each mineable asset is its own chain whose headers are committed in RVN
coinbases (AuxPoW style); the sub-chain has its own consensus and nodes,
and its coins are bridged back as RVN assets.

- Consensus on RVN: small (a commitment format), but the asset only
  becomes a native RVN asset through a bridge, which is the hard part
  (who mints the RVN-side asset, and on what proof?).
- Software: a second node implementation per sub-chain, or a generic
  one; explorers, wallets and pools need both.
- Security: merge mining shares hash rate only with miners who opt in.
- This is a different product: "launch a chain", not "issue an asset".
  It does not meet #1120's "simple to implement and deploy by anyone
  without the need to write code".

### (c) Proof-of-work-gated issuance

Anyone mints units by publishing a transaction with a proof of work over
asset-specific data (for example a hash under a per-asset target that
retargets on mint rate), independent of the block's proof of work.

- Consensus: a new PoW check in transaction validation, a retarget rule
  per asset, and DoS protection, because a proof must be checked before a
  transaction can be rejected.
- Security: a second, much weaker PoW game; whoever has the most
  specialised hardware for the chosen function wins, and mints compete
  for block space and fees.
- Fairness: not tied to securing RVN at all, which is what "Grafted PoW"
  is about.
- Spam: mints are transactions, so the mempool fills with them.

### Comparison

| | (a) coinbase | (b) sub-chain | (c) PoW mint |
|---|---|---|---|
| Matches #1120 | yes | no | partly (no miner link) |
| Consensus change on RVN | moderate | small, plus a bridge | moderate, DoS-sensitive |
| New software | node, pools | second chain, bridge | node, minting tools |
| Strengthens RVN mining | yes (extra reward) | only for opt-in miners | no |
| Block space | coinbase outputs | commitments | mint transactions |
| Issuer effort | one transaction | run a chain | one transaction |

**Recommendation: (a), as #1120 specifies.** It is the only option that
ties issuance to securing RVN, keeps the asset native, and is a single
transaction for the issuer. The branch implements it.

## #1120, requirement by requirement

| # | #1120 asks | This branch | Fits |
|---|---|---|---|
| 1 | Issued over time to miners who win the RVN coinbase | Coinbase outputs, checked by consensus | yes; claiming is the miner's option, and what is not claimed stays claimable (see "The claim rule") |
| 2 | Issuer holds the root's ownership token; for a sub-asset that token as well | Both must be spent (and sent on) by the registration | yes, read literally |
| 3 | Costly enough to discourage spam | 1 RVN per scheduled payout, at least 500, burned | yes |
| 4 | Optional funding for the project | `fund_amount` of each payout | yes |
| 5.1 | Name matches an owned ownership token | `&ROOT`, `&ROOT/SUB` | yes |
| 5.2 | Quantity, 1 to 21 billion | consensus bounds; 21 billion is also the most any asset may have | yes |
| 5.3 | Amount per block; quantity divisible by it | consensus | yes |
| 5.4 | Every n-th block, 1 to 10,080, default 10 | consensus bounds, RPC default | yes |
| 5.5 | Units 0 to 8, default 0 | yes | yes |
| 5.6 | Fund amount, less than per-block, to the current address of the ownership token | follows the token named like the asset (`&A/B`: `A/B!`) | yes for roots; for sub-assets #1120 says "Root Asset Ownership Token", and we read it as the asset's own token |
| 5.7 | IPFS hash | IPFS or txid hash in the registration and the asset data | yes |
| cost | Worked examples: 210,000, 3,500 and 21,000 RVN | same numbers, unit-tested | yes |
| CLI | `issuemineable` arguments, order, defaults, limits, txid result | same; `nth_block` is 4th, as in #1120's argument list (its usage line forgets it); amounts may have decimals up to `units`, where #1120 says integers; `asset_name` with or without `&` | yes |
| CLI | `issuemineabletestrun`: cost, days/months/years, total mined, total funded | a JSON object with these, plus `summary`, #1120's text | yes, but JSON instead of a bare string; the 4th argument is `nth_block` as above |
| tech | Names start with `&`, sub-assets with `/` | yes | yes |
| - | "One to two transactions in each block" | one or two coinbase *outputs*; no extra transactions | better |
| - | GUI | not done, see "GUI" | **no** |
| - | Reissue, extension | not in #1120, not done | - |

## Names

- `&` followed by a valid root or sub-asset name. Type `MINEABLE`.
- **Depth:** as deep as sub-assets go (`&A/B/C`); only the length limits
  it.
- **Length:** what follows `&` is at most 30 characters, the limit for an
  asset that has an owner token, so at most 31 in all. Every asset that has
  an owner token can have a mineable namesake.
- **Uniqueness:** one registration per name, ever. `&` starts no other
  asset name, so `&X` cannot collide with any other type; `X`, `X/S`, `&X`
  and `&X/S` are four independent assets with separate supplies.
- **Only names with an owner token:** unique (`#`), message channel (`~`),
  restricted (`$`), qualifier and owner names cannot be mineable.
  `&X!`, `&X#T`, `&X/&S` are not names. A mineable asset has no owner token
  of its own.
- The names are only *valid names* before activation. They cannot be
  issued, transferred or put in a coinbase until `assets_v2` is active.

### Which owner token does what (sub-assets)

| | `&A` | `&A/B` | `&A/B/C` |
|---|---|---|---|
| spent by the registration | `A!` | `A/B!` and `A!` | `A/B/C!` and `A!` |
| receives the fund share | `A!` | `A/B!` | `A/B/C!` |

Requirement 2 asks for the sub-asset's token *as well as* the root's, so
the root's owner consents to every mineable asset under its name. Tokens
in between are not needed. After registration only the fund token matters,
and the two can be sold separately. Requiring only the asset's own token
(closer to how the token is used elsewhere) is a one-function change,
`MineableRequiredTokens`.

## Burn address

Registrations burn to their own address, so that they can be counted and
issue statistics stay clean:

| Network | Address |
|---|---|
| main net | `RXissueMineabLeAssetXXXXXXXXaxx3ut` |
| testnet, regtest | `n1issueMineabLeAssetXXXXXXXXYecPzM` |

Derivation, the same as for the ten existing burn addresses:

1. Write the purpose in base58 letters (no lower-case L, hence `Le`):
   `RXissueMineabLeAsset`, or `n1issueMineabLeAsset`.
2. Pad with `X` to 34 characters and decode base58: 25 bytes.
3. Keep the first 21 (version byte and 20-byte hash); replace the last 4 by
   the base58check checksum; encode.

| | version and hash (21 bytes) |
|---|---|
| main net | `3cf62e63b941009514004afae377f6c16511702344` |
| testnet, regtest | `6fdda3d217a56a81777bf867ea037406302c4b01e8` |

The hash is dictated by readable text, so nobody chose it from a key;
spending needs a key or script whose HASH160 is that value, about 2^160
work. `mineable_burn_address_test` runs the construction, checks that it
reproduces **all ten existing main-net burn addresses**, and then these.
Evrmore's counterpart, from the same text with its prefix:
`EXissueMineabLeAssetXXXXXXXXYFtQxy` (joint specification, section 14).
`IsBurnAddress` includes the new one, so rewards exclude it.

## Consensus impact

- **It is a hard fork.** Since `coinbase` (`DEPLOYMENT_COINBASE_ASSETS`)
  activated, v4.8.0 refuses any asset output in a coinbase
  (`bad-txns-coinbase-contains-asset-txes`, src/consensus/tx_verify.cpp
  line 386 at v4.8.0). Every node must upgrade before activation. It
  shares the `assets_v2` upgrade with assets on P2SH and the asset
  tightenings (release plan section 2).
- New state per mineable asset, in the asset database: the schedule, the
  output holding the root owner token (the fund address follows it), and
  the minted supply.
- New rules on every block once `assets_v2` is active: the coinbase's
  mineable outputs must match the claim rule for each schedule, at most 16
  assets per coinbase. Checking is a map lookup per asset in the coinbase.
- The registration is a normal transaction (owner tokens spent and sent
  on, burn output, an `OP_RETURN` with the parameters), validated like
  other asset issuances.
- A node without the deployment behaves as 4.8.0: `&` names cannot be
  issued or moved, coinbases carry no assets, registration payloads are
  plain data in blocks and are not relayed.

## Economics

- RVN supply is unchanged; miners get an additional reward in the asset.
  Its value, and so its effect on hash rate, depends entirely on the
  asset.
- The issuer cannot inflate the asset: it is not reissuable, and units
  appear only through the schedule. The total is fixed at registration, and
  all of it can be mined, however slowly pools adopt the feature.
- The funding part gives the project a steady income in its own asset,
  visible on chain.
- Pools decide whether to pass units to their miners. Solo miners and
  pools that do pass them on make the distribution wide; pools that keep
  them concentrate it. Nothing in consensus can enforce pool payouts.
- The cost (1 RVN per scheduled payout, at least 500) prices coinbase
  space; it is burned.

## Abuse cases

- **Coinbase bloat.** Each claim adds up to two outputs (at most 81 bytes
  each). Consensus caps a coinbase at **16 claimed assets**
  (`MINEABLE_MAX_CLAIMS_PER_BLOCK`), so at most 2,592 bytes per block.
  Above the cap the miner chooses; the rest keep their backlog. The node's
  own block assembler rotates its starting point by height so no schedule
  is always left out, and reserves the claims' weight before it selects
  transactions.
- **Name squatting.** Needs the root ownership token, so it is no worse
  than for root assets.
- **Dust distribution.** Tiny per-block amounts give miners worthless
  outputs that they must sweep (and pay fees for). Optional claims let
  miners ignore them.
- **Unwanted assets never go away.** See "The claim rule", problem 3.
- **Pool non-payment.** Not preventable in consensus; a pool's payout
  policy is its own.
- **Issuer key loss or sale.** The fund share goes to the address that
  holds the owner token when a claim is mined (as of the parent block),
  as #1120 specifies. Selling or moving the owner token moves the fund
  share with it; a lost key can be routed around only by whoever holds
  the token.
- **Reorgs.** A reorg removes the coinbases and their outputs like any
  other coinbase outputs (100-block maturity applies). The registry keeps
  undo data per block: a reorg past an owner-token transfer moves the fund
  address back, past a claim lowers the minted supply, and past the
  registration removes the schedule.

## The implementation

Branch `feat/mineable-assets-v2`, on v4.8.0, behind `DEPLOYMENT_ASSETS_V2`
(`assets_v2`, bit 14; main net and testnet: start 2100-01-01, i.e. not
scheduled, threshold 1815 of 2016; regtest: start 0, 108 of 144). Code:
src/assets/mineable.{h,cpp}, with hooks in validation.cpp (mempool,
ConnectBlock, ConnectTip, DisconnectBlock, DisconnectTip), miner.cpp,
txmempool.cpp, tx_verify.cpp, policy.cpp, core_write.cpp, init.cpp,
rpc/assets.cpp and rpc/mining.cpp.

### Owner decisions, as implemented

| Decision | Implementation |
|---|---|
| Claims optional, unclaimed payouts roll over without expiry, at most 10 payouts per claim (2026-11-30, replaces "skipped units lost") | `CMineableSchedule::ClaimablePayouts` = min(backlog, `MINEABLE_MAX_PAYOUTS_PER_CLAIM` = 10). See "The claim rule". |
| Fund share follows the owner token | The registry tracks the outpoint holding the token named like the asset (`&A/B`: `A/B!`). Any transaction in a connected block that spends it moves the fund script to the token's new output. A coinbase pays the fund share to where the token was **before** its block, so a transfer in block *h* affects claims from *h + 1*. |
| Fit #1120 fully (replaces "no sub-assets in v1") | Sub-assets, metadata hash, quantity limits, wallet RPCs. |
| Dedicated burn address | See "Burn address". |
| Per-block cap | 16 assets per coinbase (`bad-cb-mineable-too-many-claims`). |
| Minted supply in the asset DB | Each schedule record carries the payouts claimed, updated per block with undo data; the supply is that times `per_block`. `getmineableinfo` shows minted, backlog, claimable and remaining; `getassetdata` reports the minted supply as the amount. Never above the total. |
| `getblocktemplate` support | A `mineable` object: `claim_limit` and one entry per claimable asset with `units`, `selected`, `payouts`, `backlog`, `miner_amount`, `miner_script_suffix` (append to the pool's script), `bases` (P2PKH, P2SH, P2AH), `fund_amount`, `fund_address` and the complete `fund_script`. |
| Cost | 1 RVN per scheduled payout, at least 500 RVN, burned to the mineable burn address. |
| Reissue | Not reissuable; the units exist only through the schedule. |

### Rules

- **Registration:** a transaction that spends the required owner tokens
  and sends them on, burns at least `max(500, total / per_block)` RVN to the
  mineable burn address, and has exactly one registration payload
  (mineable-assets-format.md) on a value-0 output. Rules: valid name, not
  registered before (also not earlier in the same block), total 1 to
  21 billion and a multiple of per_block, interval 1-10080, fund_amount <
  per_block, amounts valid for the units, no other issuance in the same
  transaction. The asset is created with amount 0, not reissuable, with
  the hash if one is given. A plain `issue` of an `&` name is refused.
- **Mempool:** one registration per name (a spend of the same owner token
  is an ordinary conflict; one chained on it is refused by name). A reorg
  drops registrations the new chain cannot take: already registered, or
  `assets_v2` not active.
- **Payouts:** one payout (`per_block` units) matures at each height
  `start + k * interval`, `k = 1 .. total / per_block`.
- **Claims:** any coinbase may claim an asset whose backlog (payouts
  matured at its height minus payouts claimed before it) is not zero. A claim
  pays exactly `n = min(backlog, 10)` payouts: one transfer of `n x
  (per_block - fund_amount)` to any address and, if `fund_amount > 0`, one
  transfer of `n x fund_amount` to the fund token's address (as of the
  parent block). At most one claim per asset and 16 assets per coinbase. Any
  other amount, any other mineable output, or any non-mineable asset in the
  coinbase is invalid. Claiming nothing is always valid.
- **Destinations:** miner and fund outputs are P2PKH, P2SH or P2AH, exactly the
  script and the transfer data (`bad-cb-mineable-destination`). P2SH assets
  are in the same deployment (assets-on-p2sh.md, merged here). The allowed
  forms are in one function, `MineableDestination`, with their names for
  `getblocktemplate` next to it, where pay-to-asset-hash was added in
  one place.
- **Fund token on another script:** a block can move the owner token to a
  script that is no destination (not standard, so not through the mempool).
  The fund share then stays at the token's last destination and follows the
  token again when it moves to P2PKH or P2SH (C-11 of the joint
  specification). If the token can't be spent any more, the share stays for
  good. With the base rules of feat/assets-v2 (S-5) a script of 25
  bytes or more in front of the asset data must be P2PKH or P2AH, so the
  token can only get to such a script after a null-data prefix, where it is
  spent for good; the registry handles the general case anyway.
- **Completion:** when every payout is claimed. The supply then equals the
  registered total.
- **Before activation** every asset output in a coinbase stays invalid,
  as in v4.8.0. `CheckTransaction` lets `&` transfers through and
  `ConnectBlock` refuses them using the block's own deployment state, so
  no rule depends on the tip's state.

### State and recovery

The registry (`CMineableRegistry`) holds the schedules for the active
tip. It is applied in `ConnectTip` and undone in `DisconnectTip`; each
block's changes are written to the asset database in one batch: the
schedules (key `G`), the block's undo record (key `g`, kept for all
blocks) and the registry's best block (key `h`). `ConnectBlock` checks
a block against the registry as of its parent: the node's own when the
block extends the tip, or one rebuilt from undo records for
`-checklevel=4`.

At startup the registry is brought to the chain tip: if its best block
differs (a crash between the asset DB and chainstate writes,
`-reindex-chainstate`), it undoes blocks back into the active chain and
replays forward from the block files. If that fails it is rebuilt from
the first `assets_v2` block. Applying a block needs only the block
itself, so replay is exact.

### Coming from Ravencoin 4.8.0, and going back

Checked with real 4.8.0 nodes (test/functional/feature_mineable_upgrade.py):

- **Upgrading before activation** needs nothing. Every asset record, balance,
  tag, freeze, verifier, message, snapshot, index entry and the coins digest
  is the same before and after, also when the first start is cut short (tried at
  10 points, from the first byte written to the end of the start), and a 4.8.0 node reads the directory again afterwards.
- **Upgrading after activation, before any registration** needs nothing.
- **Upgrading after registrations** were connected by 4.8.0: the node says
  "The mineable asset data does not match the block chain" and asks for
  `-reindex-chainstate`. 4.8.0 took the registrations for plain data, so
  their checks were not made and the assets have no records. Nothing is
  changed by trying. Pools and others should upgrade before activation.
- **Going back to 4.8.0** works as long as no block with a claim is among the
  last 6, which 4.8.0 checks at its start: then it stops with "Corrupted
  block database detected" and suggests `-reindex`, which ends before the
  first claim. With claims only in older blocks it starts, shows the units
  in balances and lists (but refuses `&` names as arguments), and can't
  follow the chain past the next claim.
  Blocks it adds without claims are fine for the new version.
- **Coming back again** after its `-reindex`: 4.8.0 has marked the block with the
  claim as invalid. Use `-reindex`, or `-reindex-chainstate` and then
  `reconsiderblock`.
- A registration that 4.8.0 disconnected leaves a record of the asset behind,
  which the new version erases at its start, with its balance entries in the
  asset index (`-assetindex`).

### Mining

- `CreateNewBlock` claims everything claimable, up to the cap, paying the
  miner part to the coinbase script (a bare pay-to-pubkey script is
  converted to P2PKH, since asset data only follows P2PKH, P2SH or P2AH; any other
  script claims nothing).
- Pools building their own coinbase use the `getblocktemplate` field.
  The miner output is `pool script || miner_script_suffix`, value 0;
  the fund output is `fund_script`, value 0. Claiming is all-or-nothing
  per asset: a miner output without its fund output is refused
  (`bad-cb-mineable-incomplete`).

### RPCs

- `issuemineable "asset_name" qty per_block ( nth_block=10 ) ( units=0 )
  ( fund_amt=0 ) ( change_address ) ( has_ipfs ) ( ipfs_hash )`: builds,
  checks, signs and sends a registration. Owner tokens return to the
  addresses they were at, so registering does not move the fund address.
- `issuemineabletestrun` with the first six arguments: cost, duration,
  totals. Needs no wallet and no activation.
- `mineableregistrationscript "&NAME" total per_block interval ( units
  fund_amount ipfs_hash )`: the payload, cost, burn address and owner
  tokens, for `createrawtransaction` and multisig issuers.
- `getmineableinfo "&NAME"`: schedule, current fund address and owner
  outpoint, payouts matured and claimed, minted, remaining, backlog,
  claimable (what a claim in the next block pays), complete, and when the
  next payout matures.
- `listmineableassets`.
- `getassetdata "&NAME"`: amount is the minted supply.
- `decoderawtransaction` / `getrawtransaction`: a registration output has
  `mineable_registration` with the parameters.
- `getblocktemplate`: the `mineable` object (mineable-assets-pools.md).

### GUI

Out of scope here. It would need:
- an "issue mineable asset" form: owner token picker (roots and subs whose
  tokens the wallet holds), quantity, per block, interval, units, fund
  amount, IPFS; live cost and duration (`issuemineabletestrun`); a clear
  statement that the burn is not refundable and that the time shown is the
  shortest;
- the registration in the transaction list, instead of "burn plus transfer
  to self";
- mined asset amounts as *immature* for 100 blocks, and coinbase asset
  rows in the transaction list;
- a mineable page: schedules, minted, backlog, next height, fund address;
- `&` names in the asset lists, filters and the transfer dialog (they work
  as ordinary assets; icons and labels don't exist);
- a warning before sending away an owner token that carries a fund share;
- translations.

### Tests

- **Vectors:** src/test/data/mineable_valid.json, mineable_invalid.json
  and mineable_coinbase.json, produced by a separate Python
  implementation and checked by the C++ code.
- The joint specification's vectors for names, burn addresses, claims and
  costs (src/test/data/assets_v2_mineable.json, 128 of them) run in
  `mineable_spec_vectors_test`. Pay-to-asset-hash outputs in them are
  refused until P2AH exists.
- src/test/assets/mineable_tests.cpp: names (roots, subs, every other
  type), parameters and limits, cost (#1120's examples, overflow), payload
  vectors both ways and malformed ones, standardness, the burn address
  derivation, the example coinbases, registration checks (tokens, burn,
  payload), fund share of sub-assets, schedule arithmetic beyond 32-bit
  heights, the claim rule (9, 10 and 11 payouts behind, drains, completion),
  partial drains undone and redone, 60 schedules mined to the end and
  undone, the coinbase rule, cap, rotation and block room, the registry's
  apply and undo.
- test/functional/feature_mineable_assets.py: refusal before activation;
  activation; refusals; issuance; a node without the deployment; the fund
  share following a token transfer and its reorg; a pool not claiming, and
  claiming later through `getblocktemplate`; completion; a backlog of 25
  drained over three blocks with one payout too many or too few refused,
  with restart, `-checklevel=4` and `-reindex` in the middle and reorgs
  across it; the owner token on a script that is no destination and back; the cap; maturity; reorg over a registration; restart, `-checklevel=4`,
  `-reindex`.
- test/functional/feature_mineable_issue.py: nodes before and without the
  deployment; `issuemineabletestrun`; `issuemineable` defaults, limits and
  refusals; sub-assets and tokens; IPFS and txid hashes including the
  102-byte script relayed between nodes with standardness on; miner and
  fund outputs on P2SH, claimed by a pool and by the node, and spent; mempool
  conflicts; mempool across a restart; a registration reorged out, back in
  the mempool and mined again; two chains with rival registrations; a reorg
  below activation; restart, `-checklevel=4`, `-reindex-chainstate`,
  `-reindex`.
- test/functional/feature_mineable_pow.py: real KAWPOW blocks at the lowest
  difficulty, by the node's miner, through `pprpcheader`/`pprpcsb`, and with
  a pool's coinbase through `submitblock`; the pool guide's two example
  coinbases as blocks; wrong mix hash, declared height, nonce and claims.
- test/functional/feature_mineable_upgrade.py: data directories between a
  real 4.8.0 node (`RAVEND_BASE`, else skipped) and this version, see above;
  also that a registration 4.8.0 disconnected leaves no balance in the asset
  index.
- test/functional/feature_assets_v2_before.py (extended; `RAVEND_BASE`): before
  activation every new form (asset on P2SH, P2AH, Q and R, typed null asset
  data, a registration) in a coinbase, a transfer and as an extra output of
  an issue transaction gets the same verdict as from a real 4.8.0 node, and the
  coins both take are spent alike before and after activation.

## The claim rule

Owner decision of 2026-11-30: **scheduled payouts that nobody claims roll
over and never expire; one claim pays exactly min(backlog, 10) payouts.**
The roll-over is the accrual model of upstream PR #1292; **credit:
Tylerlhess**. The limit per claim is ours. It replaces the earlier rule
here, "an issuance is claimed in its own block or lost". The rule is one
constant and one function (`MINEABLE_MAX_PAYOUTS_PER_CLAIM`,
`CMineableSchedule::ClaimablePayouts`); the coinbase check, registry, block
assembler, `getblocktemplate` and RPCs all follow it.

The alternatives, with *p* the share of blocks whose finder claims:

| | Lost if not claimed (earlier) | Whole backlog per claim (#1292) | **At most 10 per claim (now)** |
|---|---|---|---|
| Can the full quantity be issued? | only about p of it | yes | yes |
| Who loses when pools adopt slowly? | the issuer (smaller supply and funding share, after paying for all of it) and later miners | miners in pools that don't claim: their units go to pools that do. The issuer waits | same as #1292; spread over more blocks and finders |
| Who gains? | holders of what exists | early adopters, up to the whole backlog at once | early adopters, 10 payouts at a time |
| Pressure on pools to adopt | some | strong | strong |
| Largest claim | 1 payout | unbounded; grows exactly while few claim | 10 payouts |
| Incentive around one block | none | a backlog worth more than a block's subsidy and fees rewards racing for, or replacing, that block | bounded by 10 x `per_block`, known from the registration |
| Distribution after a gap | nothing | one finder | at least backlog / 10 finders' blocks |
| End | a known height | the last claim | the last claim |
| 16-asset cap | costs units | (none there) costs time | costs time |
| Reorged claim | may be lost | next claimer | next claimer |
| Pool software | fixed amounts | amounts from the template | amounts from the template |
| State | height arithmetic | payouts claimed | payouts claimed |

**Keeping up.** An asset that pays every block keeps up while at least one
block in ten claims it (p >= 10%); one that pays every n-th block while p
>= 1 / (10 n). Below that the backlog grows until the schedule ends and is
then drained 10 at a time. Within one block at most 16 x 10 = 160 payouts
are claimed over all assets; that is also the long-run limit if more than
160 every-block schedules run at once.

**Why 10.** Enough to catch up from ordinary gaps and 10% adoption, small
enough that a claim is not a jackpot next to what the schedule pays anyway.

Problems and consequences seen while implementing (the rule is implemented
as decided):

1. **Durations are minimums.** `issuemineabletestrun` shows the time from
   the schedule; with slow adoption it takes longer. The text says so.
2. **The fund share of a backlog goes to the token's holder when it is
   claimed, not when it matured.** Whoever sells the owner token sells the
   funding of the whole backlog with it. `getmineableinfo` shows
   `backlog_amount`, so both sides can see it. Paying past holders would
   need a history of holders per payout.
3. **Nothing ever expires, so unwanted assets stay.** With the earlier rule
   a schedule ended by itself. Now an asset that no pool wants stays in
   every `getblocktemplate` (about 600 bytes of JSON each) and in the
   rotation, for good. The cost (at least 500 RVN) bounds how many; pools
   can ignore names; and the node's default claims everything, which
   drains them. If it becomes a nuisance, a template option that lists only
   `selected` claims would be a policy change, not a consensus one.
4. **After a long gap payouts come in a burst**, 10 per block, to whoever
   mines then. An issuer who registers before pools are ready should expect
   early adopters to get the start of the distribution. Registering after
   pools are ready avoids it.
5. **Exactness.** A claim must be exactly the rule's amount for its height
   and parent. That is simple to verify, and stale templates fail as they
   would anyway; but a pool cannot claim part of a backlog.
6. **More than 16 claimable assets at a time** will be normal after a gap,
   not exceptional. Rotation is by name order and height; a pool that
   ranks by its own preference leaves the rest to others, with no loss of
   units.

None of these is a reason not to ship the rule. The owner has accepted 2
and 3 (O-16).

## Comparison with #1292

#1292 (Tylerlhess, draft, read at ad394b308d, 2026-11-30) implements the
same proposal independently. No code was taken from it. Ideas and design
input taken from it are credited here and in the tests.

| | This branch | #1292 | Taken? |
|---|---|---|---|
| Base model | optional coinbase claims on a height schedule | same | independent, same conclusion |
| Unclaimed payouts | roll over without expiry | accrue without limit | **yes, the accrual model (credit: Tylerlhess)** |
| Claim size | exactly min(backlog, 10) payouts | the whole backlog, at most one claim per asset and block | **in part**: one claim per asset, exact amount, any block; capped so that no single block carries an unbounded backlog (see "The claim rule") |
| Claims per block | 16 assets | limited by block weight only | no: an explicit cap bounds coinbases for pools. With roll-over it costs time, not units |
| Names | `&ROOT`, `&ROOT/SUB`, any depth | `&ROOT` | no: #1120 asks for sub-assets |
| Registration | `OP_RETURN` payload, versioned, fixed-width | `rvnm` asset script (`OP_RVN_ASSET`), serialized class | no: see the format document; theirs has no size limit to work around, ours is prunable, adds no script type and has a version |
| IPFS hash | yes | yes | same need, the existing hash encoding in both |
| Same name registered again | refused forever | a new schedule replaces the old one and resets accrual | no: holders could not rely on the terms |
| Fund share | follows the owner token's outpoint, tracked per block with undo | paid with the claim; may equal per_block | no: #1120 says *current address* and *less than* |
| Extension (`reissuemineable`) | none | opt-in at issuance with a hard cap `nMaxTotalQty`, owner-token gated; adds quantity and may shorten the interval; 1 RVN per added period | **interesting, not in #1120**: see below |
| Burn | dedicated address, at least the cost | the issue burn address | no: a separate address makes registrations countable |
| Destinations | P2PKH, P2SH | not compared | - |
| Deployment | `assets_v2`, bit 14, shared with the asset hard fork | `mineable_assets`, bit 12 | to be settled together; three proposals claim bit 12 |
| Pools | `getblocktemplate` field, document, example coinbase | not in the summary | offered |
| Tests | unit, vectors, functional with reorgs, restarts and a non-upgraded node | unit and in-process chain tests; a matrix over all asset types; stress with many schedules; restart persistence | **yes**: many schedules at once, delayed claims, mining to completion, the supply identity, and persistence checks are modelled on its matrix (credit: Tylerlhess). Its regression matrix over standard, restricted and mineable types is worth having in the joint test suite |
| Cost, `nth_block` 1-10080, defaults | as #1120 | as #1120 | - |

**On its extension idea.** It answers a real need (a project that outgrows
its schedule) and its safeguards are right: opt-in at registration, a hard
cap fixed at registration so holders know the worst case, owner-token
gated, paid by the period. If adopted, it fits this design as follows:

- a flag bit and a `max_total` field in the registration (format version
  1 if decided before activation, else version 2) and a second payload
  kind;
- a registry entry change with the existing undo records;
- quantity only. Changing the interval needs a **rebase rule**: the
  elapsed payouts must be frozen at the change and counted with the new
  interval only from there. #1292 counts all periods from the start height
  with the new interval, so a change moves earlier heights too; and it
  charges a change to every block but not a change from 10 to 5. Both are
  worth discussing with its author.
- For sub-assets, the same tokens as the registration.

It is not implemented: #1120 does not ask for it, and "the total is fixed
at registration" is the strongest promise the current design makes.

**To settle with its author:** one magic and format; the limit of 10 per
claim and 16 per block; extension; bit and deployment name; who writes the
RIP.

## Activation path

1. Write the RIP from this document and the joint `assets_v2` spec
   (asset-parity section 7, phase 0), with the GBT field frozen.
2. Get at least two pool implementations to claim on regtest/testnet.
3. Add the ≥ 30-day activation delay after lock-in that the release plan
   asks for (section 2.2); plain BIP9 here activates one period after
   lock-in.
4. Testnet deployment with a real schedule; functional tests for reorgs
   and restarts under load.
5. Main net: set the `assets_v2` start time at release (+ 8 weeks), 90%
   threshold, 12-month window, all nodes upgraded beforehand.

## Decisions

The owner approved the joint specification's defaults on 2026-11-30:

- Sub-assets: both owner tokens at registration; the fund share goes to the
  sub-asset's token (O-15).
- A sold owner token takes the backlog's fund share with it; payouts never
  expire (O-16). Both are visible in `getmineableinfo`.
- 16 assets per coinbase, a fixed number, not by weight (O-17).
- No extension of a schedule in this version (O-18).
- Claims to P2PKH, P2SH and P2AH (O-19).
- Magic `MNBL`, version 1, on both chains (O-20), CIDv0 and txid only (O-5).
- One "not active" reason, `assets-v2-not-active` (O-26).

## Open questions

1. **Agree `MNBL` version 1 with #1292's author** (O-20) and with
   Evrmore's developers.
2. **#1120's wording for sub-assets:** wolfsokta's view of 5.6 ("Root Asset
   Ownership Token") and requirement 2, which we read as above.
3. **`issuemineabletestrun` result:** JSON with #1120's text in `summary`
   (as here), or the bare text.
4. **Activation delay** after lock-in (joint specification A-2) is a
   separate change.
5. **Restricted assets on P2SH** stay refused here; the joint specification
   allows them with typed tags and freezes, another change.
6. *(Resolved.)* **An issue transaction with an output shaped like an asset on
   P2SH**, before activation, is valid for 4.8.0 (the location rule leaves out
   issuances) and was refused here. Now an output on P2SH is read as in the
   block it is in and a coin as in the block that created it, as on the
   combined branch (A-6): before `assets_v2` the form is a plain script, and
   such a coin stays one after activation (no asset, no P2SH evaluation, no
   P2SH sigops). test/functional/feature_assets_v2_before.py checks every new
   form against a real 4.8.0 node.
