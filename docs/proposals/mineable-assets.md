# Mineable assets

Status: design, with a **prototype for review** on the `rip-mineable-assets`
branch (behind its own deployment, never scheduled outside regtest). Not
a proposal ready for submission yet; see "Open questions".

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
transaction for the issuer. The prototype implements it.

## Consensus impact

- **It is a hard fork.** Since `coinbase` (`DEPLOYMENT_COINBASE_ASSETS`)
  activated, v4.8.0 refuses any asset output in a coinbase
  (`bad-txns-coinbase-contains-asset-txes`, src/consensus/tx_verify.cpp
  line 386 at v4.8.0). Every node must upgrade before activation, as for
  assets on P2SH. The two could share an upgrade.
- New state: the schedule per mineable asset. The prototype keeps it in
  the asset database.
- New rule on every block: the coinbase's mineable outputs must match
  the schedules due at that height. Checking is a map lookup per asset in
  the coinbase.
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

- **Coinbase bloat.** Many schedules due in the same block make every
  coinbase large. Each due schedule adds two outputs (about 70 bytes
  each). One hundred schedules with interval 1 add about 14 kB per
  block, for 100 RVN per block in registration cost. Options: a cap on
  the number of schedules due per block, a cost that rises with the
  number of active schedules, or leaving claims optional (as the
  prototype does) so miners skip them when blocks are full.
- **Name squatting.** Needs the root ownership token, so it is no worse
  than for root assets.
- **Dust distribution.** Tiny per-block amounts give miners worthless
  outputs that they must sweep (and pay fees for). Optional claims let
  miners ignore them.
- **Pool non-payment.** Not preventable in consensus; a pool's payout
  policy is its own.
- **Issuer key loss.** The funding address is fixed at registration in
  the prototype, so if its key is lost, the funding part goes to an
  unspendable address. #1120 sends it to wherever the ownership token is
  at the time, which avoids this but costs more state (see below).
- **Reorgs.** A reorg removes the coinbases and their outputs like any
  other coinbase outputs (100-block maturity applies), and a reorg past
  the registration removes the schedule.

## The prototype

Branch `rip-mineable-assets`, on v4.8.0, behind
`DEPLOYMENT_MINEABLE_ASSETS` (`mineable_assets`, bit 14; never on main
net or testnet; regtest start 0, 108 of 144). Code:
src/assets/mineable.{h,cpp}, with hooks in validation.cpp (mempool,
ConnectBlock, ConnectTip, DisconnectBlock, DisconnectTip), miner.cpp,
tx_verify.cpp (coinbase rule), init.cpp, rpc/assets.cpp.

What it does:

- **Names:** `&` + a valid root name; new asset type `MINEABLE`. A plain
  `issue` of such a name is refused.
- **Registration:** a transaction that spends the root ownership token
  and sends it on, burns at least `max(500, total / per_block)` RVN to
  the issue burn address, and has one `OP_RETURN` output `"RVNM" ||
  serialize(name, total, per_block, interval, units, fund_amount)`.
  Rules: valid name, the asset does not exist, total a multiple of
  per_block, interval 1-10080, fund_amount < per_block, amounts valid for
  the units. The asset is created with amount 0, not reissuable. The fund
  address is where the ownership token goes in that transaction.
- **Issuance:** at height `start + k * interval` for `k = 1 ..
  total / per_block` the coinbase may carry exactly one transfer of
  `per_block - fund_amount` to any address and, if `fund_amount > 0`,
  exactly one transfer of `fund_amount` to the fund address. Any other
  mineable output, an issuance outside the schedule, or any non-mineable
  asset in the coinbase is invalid. A due issuance that is not claimed
  is skipped for good.
- **Miner:** `CreateNewBlock` adds the outputs for every issuance due
  (to the miner's key hash; a bare pay-to-pubkey coinbase script is
  converted).
- **RPCs:** `mineableregistrationscript` (payload, cost, number of
  issuance blocks; also serves as #1120's `issuemineabletestrun`),
  `getmineableasset`, `listmineableassets`.
- **State:** schedules are written to the asset database (key prefix
  `G`) when their block becomes the tip and erased when it is
  disconnected; at startup, schedules whose block is not in the active
  chain are dropped.

Differences from #1120 (each one an open question below):

1. No sub-assets (`&ROOT/SUB`).
2. The fund address is fixed at registration instead of following the
   ownership token.
3. Claims are optional; skipped units are never issued.
4. No IPFS hash (the payload has to fit the 80-byte `OP_RETURN` limit).
5. No `issuemineable` wallet RPC; the functional test builds the
   registration with `createrawtransaction`.
6. No default for the interval (the RPC requires it).
7. The asset's recorded amount stays 0; `getmineableasset` reports the
   schedule and the most that can have been mined so far.

Not done in the prototype: `getblocktemplate` does not list the outputs
(pools building their own coinbase cannot claim); no wallet UI; no
limit on schedules due per block; mempool conflicts between two
registrations for the same name are refused, but a block template is not
otherwise protected against them; the schedule is written outside the
asset cache's flush, so a crash between the two is handled by the
startup check rather than atomically.

Tests: src/test/assets/mineable_tests.cpp (names, parameters, cost,
payload round trip, schedule arithmetic, coinbase rule including the
miner helper), test/functional/feature_mineable_assets.py (refusal
before activation, activation, registration refusals, registration,
issuance outputs over the full schedule, spending after maturity, a node
without the deployment refusing the first issuance block, reorg over the
registration, restart).

## Activation path

1. Settle the open questions; write the RIP.
2. Add `getblocktemplate` support (a list of required outputs with the
   fund script), and get at least two pool implementations to claim.
3. Testnet deployment with a real schedule; regtest and functional
   tests for reorgs and restarts under load.
4. Main net BIP9 deployment at a high threshold, with all nodes upgraded
   beforehand (hard fork), ideally in the same release as other asset
   rule changes.

## Open questions for the owner

1. **Mandatory or optional claims?** Mandatory matches #1120's "issued
   over time" exactly, but every pool's coinbase builder must change
   before activation or its blocks become invalid. Optional is safe for
   pools but lets miners skip, so the total is a cap, not a promise.
2. **Fund address:** fixed at registration (prototype), or the current
   location of the ownership token (#1120)? The second needs consensus
   to track one UTXO per mineable asset.
3. **Sub-assets** (`&ROOT/SUB`): wanted in the first version?
4. **Coinbase bloat:** cap the number of schedules due per block, price
   by load, or rely on optional claims?
5. **Where the burn goes:** the existing issue burn address, or a new
   one so mineable registrations are easy to count?
6. **Asset amount bookkeeping:** keep the recorded amount at 0, or count
   minted units in the asset database (more state, but `getassetdata`
   shows the real supply)?
