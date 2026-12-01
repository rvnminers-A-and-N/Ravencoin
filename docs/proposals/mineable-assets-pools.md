# Mineable assets for pool operators

What a pool, a solo miner, an explorer or a wallet has to do about
mineable assets (`&NAME`, RavenProject/Ravencoin issue #1120). The rules
are in [mineable-assets.md](mineable-assets.md). Everything here applies
once the `assets_v2` deployment is active.

## Short answers to the questions on #1120

**jeroz1: "how would this work from a miner side? Will a miner choose 1
asset to mine alongside RVN? Or could he theoretically mine all possible
minable assets?"**
There is nothing to choose and no extra work to do. Miners hash RVN
blocks as today. Whoever finds a block may add to its coinbase *every*
mineable asset that has unclaimed payouts, up to 16 assets per block and
10 payouts of each. An asset that pays "every 60th block" has one new
payout an hour; if nobody claims it, it waits for a later block. So over
time a miner collects all of them, in proportion to the RVN blocks found.
If more than 16 have something to claim, the block's finder decides which;
the rest wait.

**Chief-Prince-Of-Function: "Looks like they would be distributed IAW the
asset creation code to the Coinbase recipient. Makes the process for
miner distribution to either the pool or all to the solo miner.
Correct?"**
Correct. Consensus creates the units in the coinbase, at an address the
finder of the block picks: the pool's address, or the solo miner's. Two
additions. First, if the issuer asked for a fund share, that part goes to
the address holding the ownership token, and consensus enforces it.
Second, what a pool does with its units is the pool's policy; consensus
cannot see a pool's miners. Pools can pay their miners in the asset (see
"Paying miners").

**jeroz1: "Is there an address for people to give a topup donation?"** is
about the Foundation's bounty, not the software.

## What to do, by case

| You are | You must | You may |
|---|---|---|
| Pool using the node's coinbase (`generate`, built-in miner) | upgrade the node | nothing else: it claims everything claimable, up to 16 |
| Pool building its coinbase from `getblocktemplate` | upgrade the node | add the claim outputs, pay them out |
| Pool that wants nothing to do with it | upgrade the node | ignore the `mineable` field |
| Solo miner | upgrade the node | use a P2PKH or P2SH payout address (or a bare public key) |

**Upgrading the node before activation is the only obligation.** A 4.8
node refuses a coinbase with any asset output and would stop at the first
claim. Not claiming is always valid, forever, and loses nobody's units:
they wait for a block that claims.

## getblocktemplate

Once active, the result has a `mineable` object:

```
"mineable": {
  "claim_limit": 16,
  "bases": ["pubkeyhash", "scripthash"],
  "claims": [
    {
      "asset": "&MYCORPCOIN",
      "units": 0,
      "selected": true,
      "payouts": 1,
      "backlog": 1,
      "miner_amount": 95000000000,
      "miner_script_suffix": "c01872766e740b264d59434f5250434f494e00f6701e1600000075",
      "fund_amount": 5000000000,
      "fund_address": "R...",
      "fund_script": "76a914222222222222222222222222222222222222222288acc01872766e740b264d59434f5250434f494e00f2052a0100000075"
    }
  ]
}
```

- `claims` lists **every** asset that can be claimed in this block, by
  name.
- `claim_limit`: at most this many assets may be claimed.
- `payouts`: how many scheduled payouts the claim pays, min(`backlog`, 10).
  The amounts below are for all of them.
- `backlog`: payouts matured and not claimed. Above `payouts` the rest can
  be claimed in the next blocks, by whoever finds them.
- `selected`: the node's own choice, never more than `claim_limit`. When
  more are claimable it starts at a point that rotates with the height, so every
  asset gets its turn.
- `miner_amount`, `fund_amount`: base units (divide by 100,000,000).
- `miner_script_suffix`: bytes to append to your script, which must
  be one of `bases`.
- `bases`: the script types the miner's output may have. P2PKH and P2SH now;
  pay-to-asset-hash (P2AH) is added here if it is adopted.
- `fund_script`: the complete script of the fund output. Empty if
  `fund_amount` is 0.

The template already leaves room (weight and sigops) for the 16 largest
claims, so adding them cannot push a full block over the limit. A
template is valid for one height only: claims, and the fund address, can
change with every block. Take them from the template you build on.

Nothing in `coinbasevalue` changes: claims add outputs of value 0.

## Building the coinbase

For each asset claimed, add after your own outputs:

1. `value 0`, script = your P2PKH (`76a914 <hash> 88ac`) or P2SH
   (`a914 <hash> 87`) script followed by `miner_script_suffix`;
2. if `fund_amount` > 0: `value 0`, script = `fund_script`.

Rules, and the reject reasons for breaking them:

- One asset's outputs are exactly these one or two; the miner part cannot
  be split (`bad-cb-mineable-amounts`).
- All or nothing per asset: no miner output without its fund output
  (`bad-cb-mineable-incomplete`), exactly the listed payouts, one claim.
- Only assets with a backlog (`bad-cb-mineable-no-backlog`), at most 16
  (`bad-cb-mineable-too-many-claims`).
- Value 0, no message, no expiry (`bad-cb-mineable-output`); no other
  asset (`bad-txns-coinbase-contains-asset-txes`).
- The miner script must be P2PKH or P2SH, and the output exactly that script
  and the suffix (`bad-cb-mineable-destination`). Asset data cannot follow a
  bare public key. P2SH comes with "assets on P2SH", in the same deployment.
  The fund output is wherever the owner token is, which may be P2SH too. The
  RVN output may stay as it is, and the two need not match.
- The order of outputs does not matter to consensus. Keep the witness
  commitment, if any, where it is.

An asset output's script, for parsers: the P2PKH or P2SH script, then `c0`, a
push, `75`. The push is the marker `72766e74` ("rvnt"; "evrt" on Evrmore),
the name length, the name, and the amount as 8 bytes little-endian. One
output on P2PKH is 50 + n bytes (two fewer on P2SH) for a name of n characters: 61 for the example
below, 81 at most, so 16 claims with fund shares add at most 2,592 bytes.

### Example

`&MYCORPCOIN`: 21,000,000 in total, 1,000 every 60 blocks, 50 of them to
the ownership token's address. Height 5,000,000, the pool's key hash is
20 bytes of `11`, the token's holder 20 bytes of `22`, no transactions
(value 1250 RVN).

```
02000000                 version
01                       inputs: 1
0000000000000000000000000000000000000000000000000000000000000000ffffffff
                         previous output: none
09                       scriptSig length
03404b4c04706f6f6c       height, "pool"
ffffffff                 sequence
03                       outputs: 3

00a2941a1d000000         1250 RVN
19 76a914111111111111111111111111111111111111111188ac

0000000000000000         0
34 76a914111111111111111111111111111111111111111188ac
c01872766e740b264d59434f5250434f494e00f6701e1600000075

0000000000000000         0
34 76a914222222222222222222222222222222222222222288ac
c01872766e740b264d59434f5250434f494e00f2052a0100000075

00000000                 lock time
```

As one transaction:

```
02000000010000000000000000000000000000000000000000000000000000000000000000ffffffff0903404b4c04706f6f6cffffffff0300a2941a1d0000001976a914111111111111111111111111111111111111111188ac00000000000000003476a914111111111111111111111111111111111111111188acc01872766e740b264d59434f5250434f494e00f6701e160000007500000000000000003476a914222222222222222222222222222222222222222288acc01872766e740b264d59434f5250434f494e00f2052a010000007500000000
```

The same asset after a gap, 22 payouts behind: the claim is for 10, 9,500 to
the pool and 500 to the token's holder, and 12 stay for later blocks:

```
02000000010000000000000000000000000000000000000000000000000000000000000000ffffffff0903404b4c04706f6f6cffffffff0300a2941a1d0000001976a914111111111111111111111111111111111111111188ac00000000000000003476a914111111111111111111111111111111111111111188acc01872766e740b264d59434f5250434f494e009c6930dd0000007500000000000000003476a914222222222222222222222222222222222222222288acc01872766e740b264d59434f5250434f494e00743ba40b0000007500000000
```

Both are in src/test/data/mineable_coinbase.json, checked by
`mineable_coinbase_vector_test`: they parse, pass the consensus rule, and
their outputs equal the ones the node builds. (The third vector there is
the end of a schedule.)

## Which assets to claim

- Up to 16 claimable: all of them. It costs at most 81 bytes per output.
- More than 16: take the `selected` ones, or rank them by what your miners
  want. What you leave stays in the backlog for later blocks, yours or
  another pool's. After a period with few claiming pools, expect more than
  16 for a while.
- A fixed ranking never reaches the tail; the node's rotation does.
- A pool may keep an allow list (for example, only assets its payout
  system can handle). Registering costs at least 500 RVN and 1 RVN per
  scheduled payout, which keeps the list short, but **an asset's name and
  linked document are the issuer's words**; showing them is your choice.

## Maturity

The asset outputs are coinbase outputs: spendable after 100 blocks, like
the RVN. An orphaned block takes its units with it: the payouts return to the
backlog for the next claimer. So credit assets on the same schedule as the block's
RVN, after 100 confirmations.

## Paying miners

- **Transfers.** Payouts are ordinary asset transfers (`transfer`,
  `transferfromaddress`, or a raw transaction with many asset outputs). One
  transaction can pay many miners, and several assets; one output per miner
  and asset.
- **Fees are in RVN.** An asset output carries no RVN and has no dust
  limit. An input is about 148 bytes and an output 50 + n, so paying 100
  miners one asset is about 6.5 kB, 0.065 RVN at the 0.01 RVN/kB relay
  minimum. The wallet needs RVN to pay it. Taking the RVN fee out of the
  miner's RVN balance, or charging a share of the asset, are both common
  for tokens.
- **Indivisible assets.** With `units` 0 the smallest payout is one whole
  unit; a miner with 0.4 units waits. Keep balances in base units
  (integers), round down to a multiple of 10^(8 - units), carry the rest.
- **Thresholds.** Every asset output costs its receiver an input (148
  bytes) to spend. A minimum payout per asset, for example "at least 100
  units or once a month", avoids paying more in fees than the units are
  worth.
- **Consolidation.** One claim is one output. A pool that finds a block an
  hour collects at most one output an hour per asset; spend the
  oldest ones first and the payout transactions consolidate by themselves.
- **Addresses.** Miners are paid at the same P2PKH or P2SH address as RVN. Any
  wallet that knows Ravencoin assets shows `&` names, since they are
  ordinary transfers. Exchange deposit addresses often do **not** credit
  assets: let miners opt in, or set a separate asset address.

### Accounting

Per asset, in base units: *immature* (blocks with fewer than 100
confirmations), *owed* to each miner, *paid*, and the rounding remainder.
For PPLNS or PROP, split a block's units by the shares that earned its
RVN. For PPS, the pool has no expected value for an asset, so treat the
units as a bonus on found blocks and split them PPLNS-style. The wallet's
balance (`listmyassets "&*"`) must equal immature + owed + remainder +
change; `getmineableinfo` gives the chain-wide minted total.

## Solo mining

The node's own block assembler claims everything claimable, paying the address
the block pays (P2PKH or P2SH; a bare public key is turned into its P2PKH address). With
any other script it claims nothing. Nothing to configure.

## If a pool ignores all this

Its blocks stay valid and it loses no RVN. The payouts it does not claim
stay in the backlog and **other pools claim them**, up to 10 per asset and
block. So the issuer gets the full distribution, later; the miners of the
pool that ignores the feature get none of it. Expect them to ask.

The unclaimed-units-roll-over model comes from PR #1292 (Tylerlhess). See
"The claim rule" in mineable-assets.md.

## Stratum

No stratum change is needed. KawPoW stratum sends miners a header hash,
seed hash, height and target; the coinbase, and so the claims, are only in
the merkle root the pool computed. Extra outputs change the coinbase's
hash and nothing else:

- an extranonce in the coinbase's input script works as before (the
  outputs come after it);
- pools that mine on the header hash and a nonce prefix only are not
  affected at all;
- a new job is needed when the template changes, as today; the `mineable`
  field only changes with a new block;
- proxies and job-declaration setups where the *miner* builds the coinbase
  need the field forwarded to them.

Nothing about the proof of work, difficulty or shares changes.

## Explorers and wallets

- **Coinbase outputs** decode as asset transfers
  (`decoderawtransaction` shows `asset`: name and amount). Explorers that
  assume coinbases carry only RVN must allow them.
- **Registrations** are `nulldata` outputs. The node decodes them
  (`mineable_registration` in the script's JSON); others follow
  [mineable-assets-format.md](mineable-assets-format.md).
- **Supply** is not fixed by an issue transaction: it grows with claims.
  `getassetdata "&NAME"` returns the units minted so far, and
  `getmineableinfo` the total, minted, remaining, backlog and the next
  payout's height.
- **Address index, balances, transfers, snapshots and rewards** treat the
  units like any other asset.
- **Wallets** show immature asset outputs as spendable only after 100
  blocks.
- **Burns** go to a dedicated address, so registrations can be counted
  (mineable-assets.md, "Burn address").

## Checklist

1. Upgrade every node, including fallbacks and the ones used only for
   `submitblock`, before activation.
2. On regtest: register an asset, build a block with your coinbase code when
   something is claimable, `submitblock`; once with a backlog above 10.
   With the clock set after 2083 (`-mocktime=3600000000`) regtest uses KAWPOW.
3. Check the wallet can spend the units 100 blocks later.
4. Decide payout policy, thresholds and which assets, and publish them.
