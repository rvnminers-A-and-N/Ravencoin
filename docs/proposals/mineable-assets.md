# Mineable assets

Status: **implemented for review** on the `rip-mineable-assets` branch,
behind the shared `assets_v2` deployment (bit 14), which is not scheduled
on main net or testnet. The owner's choices from the release plan
(section 2.1) are in; what is left is listed under "Open questions".

## The spec this follows: issue #1120

RavenProject/Ravencoin issue #1120, "Mineable Assets - Enhancement",
opened by wolfsokta on 2021-11-05 (originally a Medium post, "Ravencoin
Mineable Assets and Grafted PoW", 2021-10-08). Still open. The comments
note that the Ravencoin Foundation put a $10k bounty on it (2022-01-13).
No pull request or other issue links to it.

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
  mineable outputs must match the schedules due at that height, at most 16
  assets per coinbase. Checking is a map lookup per asset in the coinbase.
- The registration is a normal transaction (owner token spent and sent
  on, burn output, an `OP_RETURN` with the parameters), validated like
  other asset issuances.

## Economics

- RVN supply is unchanged; miners get an additional reward in the asset.
  Its value, and so its effect on hash rate, depends entirely on the
  asset.
- The issuer cannot inflate the asset: it is not reissuable, and units
  appear only through the schedule. The total is fixed at registration.
- The funding part gives the project a steady income in its own asset,
  visible on chain.
- Pools decide whether to pass units to their miners. Solo miners and
  pools that do pass them on make the distribution wide; pools that keep
  them concentrate it. Nothing in consensus can enforce pool payouts.
- The cost (1 RVN per issuance block, at least 500) prices coinbase
  space; it is burned.

## Abuse cases

- **Coinbase bloat.** Each claimed schedule adds up to two outputs (about
  70 bytes each). Consensus caps a coinbase at **16 claimed assets**
  (`MINEABLE_MAX_CLAIMS_PER_BLOCK`), so at most about 2.3 kB per block.
  Above the cap the miner chooses which to claim; the rest are skipped
  (claims are optional). The node's own block assembler rotates its
  starting point by height so no schedule is always left out, and reserves
  the claims' weight before it selects transactions.
- **Name squatting.** Needs the root ownership token, so it is no worse
  than for root assets.
- **Dust distribution.** Tiny per-block amounts give miners worthless
  outputs that they must sweep (and pay fees for). Optional claims let
  miners ignore them.
- **Pool non-payment.** Not preventable in consensus; a pool's payout
  policy is its own.
- **Issuer key loss or sale.** The fund share goes to the address that
  holds the root owner token (`ROOT!`) when the issuance block is mined,
  as #1120 specifies. Selling or moving the owner token moves the fund
  share with it; a lost key can be routed around only by whoever holds
  the token.
- **Reorgs.** A reorg removes the coinbases and their outputs like any
  other coinbase outputs (100-block maturity applies). The registry keeps
  undo data per block: a reorg past an owner-token transfer moves the fund
  address back, past a claim lowers the minted supply, and past the
  registration removes the schedule.

## The implementation

Branch `rip-mineable-assets`, on v4.8.0, behind `DEPLOYMENT_ASSETS_V2`
(`assets_v2`, bit 14; main net and testnet: start 2100-01-01, i.e. not
scheduled, threshold 1815 of 2016; regtest: start 0, 108 of 144). Code:
src/assets/mineable.{h,cpp}, with hooks in validation.cpp (mempool,
ConnectBlock, ConnectTip, DisconnectBlock, DisconnectTip), miner.cpp,
tx_verify.cpp, init.cpp, rpc/assets.cpp and rpc/mining.cpp.

### Owner decisions, as implemented

| Decision | Implementation |
|---|---|
| Claims optional, skipped units lost | A due issuance may be left out of the coinbase. The schedule advances by height regardless; `getmineableinfo` reports `skipped`. |
| Fund share follows the owner token | The registry tracks the outpoint holding `ROOT!`. Any transaction in a connected block that spends it moves the fund script to the token's new output. A coinbase pays the fund share to where the token was **before** its block, so a transfer in block *h* affects issuances from *h + 1*. |
| No sub-assets in v1 | `&` + a root name only; `&ROOT/SUB` is not a valid name. |
| Per-block cap | 16 assets per coinbase (`bad-cb-mineable-too-many-claims`). |
| Minted supply in the asset DB | Each schedule record carries `nMinted` and `nClaimedBlocks`, updated per block with undo data. `getmineableinfo` shows minted, skipped and remaining; `getassetdata` reports the minted supply as the amount. Never above the total. |
| `getblocktemplate` support | A `mineable` object: `claim_limit` and one entry per due issuance with `miner_amount`, `miner_script_suffix` (append to the pool's P2PKH script), `fund_amount`, `fund_address` and the complete `fund_script`. |
| Cost | 1 RVN per issuance block, at least 500 RVN, burned to the issue burn address. |
| Reissue | Not reissuable; the units exist only through the schedule. |

### Rules

- **Names:** `&` + a valid root name; asset type `MINEABLE`. A plain
  `issue` of such a name is refused.
- **Registration:** a transaction that spends the root owner token and
  sends it on, burns at least `max(500, total / per_block)` RVN to the
  issue burn address, and has one `OP_RETURN` output `"RVNM" ||
  serialize(name, total, per_block, interval, units, fund_amount)`.
  Rules: valid name, not registered before (also not earlier in the same
  block), total a multiple of per_block, interval 1-10080, fund_amount <
  per_block, amounts valid for the units, no other issuance in the same
  transaction. The asset is created with amount 0, not reissuable.
- **Issuance:** at height `start + k * interval` for `k = 1 ..
  total / per_block` the coinbase may carry exactly one transfer of
  `per_block - fund_amount` to any address and, if `fund_amount > 0`,
  exactly one transfer of `fund_amount` to the owner token's address (as
  of the previous block). Any other mineable output, an issuance outside
  the schedule, more than 16 claimed assets, or any non-mineable asset in
  the coinbase is invalid. A due issuance that is not claimed is skipped
  for good.
- **Before activation** every asset output in a coinbase stays invalid,
  as in v4.8.0. `CheckTransaction` lets `&` transfers through and
  `ConnectBlock` refuses them using the block's own deployment state, so
  no rule depends on the tip's state.

### State and recovery

The registry (`CMineableRegistry`) holds the schedules for the active
tip. It is applied in `ConnectTip` and undone in `DisconnectTip`; each
block's changes are written to the asset database in one batch: the
schedules (key `G`), the block's undo record (key `g`, kept for 1440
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

### Mining

- `CreateNewBlock` claims every issuance due, up to the cap, paying the
  miner part to the coinbase script (a bare pay-to-pubkey script is
  converted to P2PKH, since asset data only follows P2PKH or P2SH).
- Pools building their own coinbase use the `getblocktemplate` field.
  The miner output is `pool P2PKH script || miner_script_suffix`, value 0;
  the fund output is `fund_script`, value 0. Claiming is all-or-nothing
  per asset: a miner output without its fund output is refused
  (`bad-cb-mineable-incomplete`).

### RPCs

- `mineableregistrationscript "&NAME" total per_block interval ( units
  fund_amount )`: the payload, the cost and the number of issuance blocks
  (#1120's `issuemineabletestrun`).
- `getmineableinfo "&NAME"`: schedule, current fund address and owner
  outpoint, minted, claimed blocks, scheduled so far, skipped, remaining,
  next issuance height.
- `listmineableassets`.
- `getassetdata "&NAME"`: amount is the minted supply.

### Differences from #1120 that remain

1. No sub-assets (owner decision).
2. Claims are optional; skipped units are never issued (owner decision).
3. No IPFS hash (the payload has to fit the 80-byte `OP_RETURN` limit).
4. No `issuemineable` wallet RPC; the functional test builds the
   registration with `createrawtransaction`.
5. No default for the interval (the RPC requires it).

### Tests

- src/test/assets/mineable_tests.cpp: names, parameters, cost, payload
  round trip, schedule arithmetic, the coinbase rule (including the
  miner helper, the GBT suffix and a moved owner token), the per-block
  cap with rotation, and the registry's apply and undo (registration,
  claim, owner transfer).
- test/functional/feature_mineable_assets.py: refusal before
  activation; activation; registration refusals (no owner token, burn too
  small, bad parameters, plain issue of an `&` name, sub-asset name); a
  registration; issuance outputs; a node without the deployment refusing
  the first issuance block; the fund share following an owner-token
  transfer, and moving back when the transfer is reorged out; the supply
  RPC; a pool skipping an issuance and claiming one through
  `getblocktemplate` with its own coinbase; an incomplete claim refused;
  the schedule ending with minted + skipped = total; the cap (17
  schedules due: the node claims 16, a pool block with 17 is refused, 16
  is accepted); spending mined units after maturity; a reorg over the
  registration; restart, `-checklevel=4` and `-reindex` all giving the
  same registry.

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

## Open questions for the owner

1. **Where the burn goes:** the existing issue burn address (as now), or
   a new one so mineable registrations are easy to count?
2. **Upstream reconciliation:** #1292 (Tylerlhess) uses `&NAME`, bit 12
   and an accrual schedule. Offer this format and the GBT field to him and
   Hans as the shared spec, or adopt his?
3. **Activation delay:** implement the 30-day post-lock-in delay as a
   `min_activation_height`-style parameter for `assets_v2` in this branch,
   or in the deployment-skeleton slice (asset-parity slice 6)?
4. **Cap value:** keep 16, or tie it to block weight?
5. **Evrmore:** the same format, GBT field and RPCs on Evrmore's bit 14
   (asset-parity section 6); Hans has to agree to the versionbits route
   for Evrmore.
