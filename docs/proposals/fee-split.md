# fee_split: asset fees split between burn, a future-miner pool and a governed fund (Ravencoin and Evrmore)

| | |
|---|---|
| Status | Draft 1. Idea approved on 2026-12-04. Parameters and the voter base are **proposed** (section 17); nothing is scheduled. |
| Date | 2026-12-04 |
| Type | Hard fork (consensus), its own deployment `fee_split` (bit 19); with policy, RPC, wallet, Qt and index parts |
| Chains | Ravencoin (feat/fee-split on feat/assets-v2) and Evrmore (feat/fee-split on feat/assets-v2 on 1.1); identical rules, formats, RPCs and vectors ("one product, two labels") |
| Vectors | `src/test/data/fee_split_vectors.json` (written by `contrib/feesplit/gen_fee_split_vectors.py`; the same file on both chains) |
| Conventions | those of assets-v2-spec.md and vault-assets-spec.md: MUST/MUST NOT, hex bytes, little-endian integers, amounts in base units (10^-8) as signed 64 bit, `str(s)` = one length byte then the bytes, "coin" = RVN or EVR, bps = parts per 10,000 |

## 0. Summary

Today every asset fee (issue 500, sub-asset 100, unique 5, reissue 100, qualifier 1000, sub-qualifier 100, restricted 1500,
message channel 100, tag 0.1, mineable registration, metadata 1, remint 0.1, names and vault mints through the same
addresses) is paid to a **fee burn address** and is gone. Under fee_split the issuer pays exactly what it pays today, to
exactly the same address, with exactly the same transaction. What changes is what consensus does with that coin:

| share | default | goes to | why |
|---|---|---|---|
| burn | 50% | stays burned | scarcity; issuing still costs real coin, so it stays an anti-spam fee |
| pool | 30% | the **future-miner pool**, paid out through the coinbase at 1/10,080 of the pool per block | adds to the security budget as subsidies halve; an issuer who mines can't take its own fee back in the next block |
| fund | 20% | the **community fund**, an escrow no key can spend, released only by passed proposals | development and community work, under a per-period cap, a quorum, an objection delay and a miner veto |

The shares are chainparams constants fixed at activation. Only a later fork changes them; no vote can.

Nothing a wallet, hardware wallet or Electrum client sends today changes: the split is **read from the fee output**
(section 4), not paid in a new format. The only new transaction formats are the fund's (proposal, ballot, execution,
veto, donation), one `OP_RETURN` payload with magic `FND`.

## 1. Terms

| Term | Meaning |
|---|---|
| active | `fee_split` is ACTIVE for the block being validated, by the state of the block's parent (A-4 of assets-v2-spec). It does not need assets_v2. |
| fee burn address (FB) | one of the chain's asset-fee burn addresses (4.1). The global burn address and the burn-mint address are **not** FB. |
| fee output | an output of a non-coinbase transaction whose script is exactly the 25-byte P2PKH script of an FB address |
| P | the pool balance after a block |
| F | the fund balance after a block |
| N | `nFeePoolReleaseBlocks`, 10,080 on main and test |
| payload | the `FND` output of section 6 |
| proposal height `Hp` | the height of the block that contains the proposal |
| E, O, X | end of voting, end of objection, end of execution (7.2) |
| supply(h) | sum of `GetBlockSubsidy(k)` for k = 1..h (no genesis, no Evrmore airdrop; FD-9) |

## 2. Activation

| Parameter | Ravencoin main | Evrmore main | Testnets | Regtest | Devnet (feat/devnet) |
|---|---|---|---|---|---|
| name, bit | `fee_split`, **19** | same | same | same | same |
| window, threshold | 2016, 1815 (90%) | same | same | 144, 108 | ALWAYS_ACTIVE |
| start, timeout | `DEPLOYMENT_START_TBD` = 4102444800 (2100-01-01), 4133980800 | same | same | 0, none | - |
| `nLockedInPeriods` (A-2 of assets_v2) | 22 | same | 22 | (none: 1) | - |

- **FA-1** The rules of this document apply to block B if and only if `fee_split` is ACTIVE by B's parent. Before that a
  block is valid if and only if it is valid without this document: a payload is an `OP_RETURN` without meaning (its
  value is lost as today), fee outputs are plain burns, the coinbase limit is unchanged.
- **FA-2** Mechanics as assets-v2-spec A-1 to A-8 (extended LOCKED_IN of 22 windows on main and test, about a month to
  upgrade; timeout before count; parent's state; no context in `CheckTransaction`/`CheckBlock`; no flag day).
- **FA-3** Coins paid to FB addresses before activation are never split later. The pool and the fund start at 0.
- **FA-4** Independent of assets_v2: the split works for the fees of the base asset rules. It may lock in before or after
  assets_v2. Fees of assets_v2 operations (mineable registration, metadata, remint) are split once both are active.
- **FA-5** No P2P version gate (as vote_tokens D-10): an old node splits off at the first block whose coinbase claims a
  pool payout (`bad-cb-amount`), which is the first block after the first fee once active.
- Bits in use: 14 assets_v2, 15 pq_v2, 16 tolls, 17 vote_tokens, 18 vault_assets (Ravencoin 6-11 spent, 12-13 claimed by
  open upstream proposals). **19 is free on both chains.** Bits 28 and 29 are set by every block on both chains.
- The mempool refuses payloads before activation (`fee-split-not-active`, non-standard), so no `FND` coin is lost by a
  wallet that sends early.

## 3. Constants (chainparams, `Consensus::Params`)

| Constant | Main / test | Regtest | Meaning |
|---|---|---|---|
| `nFeeSplitBurnBps` | 5000 | 5000 | burn share |
| `nFeeSplitPoolBps` | 3000 | 3000 | pool share |
| `nFeeSplitFundBps` | 2000 | 2000 | fund share (the three add up to 10,000; checked at start) |
| `nFeePoolReleaseBlocks` (N) | 10,080 (7 days) | 10 | pool payout per block = ceil(P / N) |
| `nFundVoteBlocks` | 10,080 (7 days) | 20 | voting window after the proposal |
| `nFundObjectionBlocks` | 10,080 (7 days) | 10 | delay between a passed vote and payout; miners may veto |
| `nFundExecuteBlocks` | 43,200 (30 days) | 30 | window in which a passed proposal may be executed |
| `nFundCapPeriod` | 43,200 (30 days) | 50 | cap period |
| `nFundCapBps` | 1000 (10%) | 5000 | at most this share of the fund (as at the start of the period) is paid out per period |
| `nFundQuorumBps` | 100 (1% of supply) | 100 | minimum turnout: cast weight >= supply(Hp - 1) × this |
| `nFundThresholdBps` | 6000 (60%) | 6000 | yes >= (yes + no) × this, and yes > no |
| `nFundVetoBps` | 5000 (50%) | 5000 | vetoed when veto blocks >= objection blocks × this |
| `nFundProposalDeposit` | 100 coins | 10 coins | minimum value of a proposal payload; goes to the fund, never back |
| `nFundMaxOpen` | 32 | 4 | proposals voting, in objection or payable at one time |
| `nFundElectorate` | `COIN_AGE_MINER_VETO` | same | who votes (section 8) |

**Share options** (owner to choose; 50/30/20 is the starting point and the default):

| Option | burn / pool / fund | Effect |
|---|---|---|
| A (default) | 50 / 30 / 20 | half stays a burn; the miners' share is the larger of the two redirected parts |
| B | 34 / 33 / 33 | equal thirds; the fund grows fastest, governance matters more |
| C | 60 / 40 / 0 | no fund: no governance at all, only the pool (section 7 is then dormant; the code keeps it) |
| D | 70 / 20 / 10 | conservative: closest to today's burn |
| E | 0 / 60 / 40 | no burn: no scarcity effect left, the fee becomes a pure tax; not recommended |

The pool and fund shares are rounded down per fee output (4.3); the remainder is burned, so the split never creates coin.

## 4. Capturing the fee

### 4.1 Fee burn addresses

| chain | addresses (main net; testnet and regtest use their own of the same names) |
|---|---|
| Ravencoin | `RXissueAssetXXXXXXXXXXXXXXXXXhhZGt`, `RXReissueAssetXXXXXXXXXXXXXXVEFAWu`, `RXissueSubAssetXXXXXXXXXXXXXWcwhwL`, `RXissueUniqueAssetXXXXXXXXXXWEAe58`, `RXissueMsgChanneLAssetXXXXXXSjHvAY`, `RXissueQuaLifierXXXXXXXXXXXXUgEDbC`, `RXissueSubQuaLifierXXXXXXXXXVTzvv5`, `RXissueRestrictedXXXXXXXXXXXXzJZ1q`, `RXaddTagBurnXXXXXXXXXXXXXXXXZQm5ya`, `RXissueMineabLeAssetXXXXXXXXaxx3ut` |
| Evrmore | `EXissueAssetXXXXXXXXXXXXXXXXYiYRBD`, `EXReissueAssetXXXXXXXXXXXXXXY1ANQH`, `EXissueSubAssetXXXXXXXXXXXXXWW1ASo`, `EXissueUniqueAssetXXXXXXXXXXTZjZJ5`, `EXissueMsgChanneLAssetXXXXXXXD3mRa`, `EXissueQuaLifierXXXXXXXXXXXXW5Zxyf`, `EXissueSubQuaLifierXXXXXXXXXUgTjtu`, `EXissueRestrictedXXXXXXXXXXXZZMynb`, `EXaddTagBurnXXXXXXXXXXXXXXXXb5HLXh`, `EXissueMineabLeAssetXXXXXXXXYFtQxy` |

Not FB: the global burn address (`RXBurnXXX...`, `EXBurnXXX...`, voluntary burns: somebody who burns wants it burned)
and the burn-mint address (assets, not coin). Metadata updates and remints pay the reissue address, vault MINT the issue or
sub-asset address, names the issue or sub-asset address: all are FB, so all are split with no code of their own.

### 4.2 Rules

- **FS-1** Once active, every fee output (section 1) of a non-coinbase transaction is split by 4.3, whatever else the
  transaction does and whether or not an asset rule asked for it. (Coin sent to an FB address for another reason was lost
  before; now half of it is.) Asset outputs (`c0` scripts), P2AH and P2SH outputs to the same hash are not fee outputs.
- **FS-2** The fee rules themselves (amounts, which address, `bad-txns-issue-burn-not-found` and the rest) are unchanged.
- **FS-3** A coin whose script is the P2PKH script of an FB address can't be spent once active
  (`bad-txns-spends-fee-burn`). Nobody holds these keys; the rule makes sure that coin re-issued through the pool and the
  fund can never also be spent where it was burned, even if a key turned up.
- **FS-4** Coinbase outputs to FB addresses are not fees and are not split.

### 4.3 Arithmetic

For a fee output of value `v`:

```
to_pool = floor(v × nFeeSplitPoolBps / 10000)
to_fund = floor(v × nFeeSplitFundBps / 10000)
burned  = v - to_pool - to_fund
```

(`v × 10000` fits in 64 bits for any `v <= MAX_MONEY`.) P += to_pool and F += to_fund after the transaction; the totals
`fees`, `burned`, `to_pool`, `to_fund` grow by the same amounts.

## 5. The future-miner pool

### 5.1 Release rule

```
payout(h) = ceil(P(h-1) / N)                 P(h-1): pool after the parent of block h
P(h)      = P(h-1) - payout(h) + returned(h) + credits(h)
```

- **FP-1** The coinbase of block h may pay at most `subsidy(h) + fees(h) + payout(h)` (`bad-cb-amount`). `payout(h)` is
  known from the parent alone, so `getblocktemplate` includes it in `coinbasevalue` and pool software that builds its
  coinbase from `coinbasevalue` needs no change.
- **FP-2** `returned(h) = min(payout(h), limit(h) - coinbase_value(h))` if the coinbase claims less than the limit, else
  0: a miner that doesn't claim the payout (old software) leaves it in the pool for the next blocks. Unclaimed subsidy
  and fees stay lost as today.
- **FP-3** `credits(h)` are the pool shares of the block's fee outputs (4.3) and `DONATE` payloads to the pool (6.4).
  They count from block h+1 on: a fee can never be paid out in its own block.
- **FP-4** Evrmore: the miner development fund output is computed from `subsidy + fees` as today; the pool payout is not
  part of it (FD-8).

### 5.2 Why a fixed fraction per block, and why N = 10,080

| Schedule | State | Self-recoup by an issuer who mines block h+1 | Behaviour |
|---|---|---|---|
| **fixed fraction 1/N (chosen)** | one integer | 1/N of its pool share (0.01% of it) | smooth; a burst of fees becomes a decaying stream; half-life N × ln 2 ≈ 6,987 blocks (4.9 days); 99% paid after 4.6 N (32 days) |
| linear over N blocks per fee | a ring of N amounts, or a list of tranches | 1/N | exact end date per fee, but N entries of state and undo; the payout steps when a tranche ends |
| next block | none | 100% of its pool share (it pays itself) | breaks the anti-spam property: a miner issues for half price |
| N = 1,000 | | 0.1% | follows activity closely; a mint wave pays the next day's miners |
| N = 100,000 | | 0.001% | very smooth (half-life 48 days) but slow to reach miners, and a larger float in escrow |

The fixed fraction needs no tranche state, is exact in integers (`ceil` makes the pool reach 0), and can't be gamed by
timing: the payout of block h is fixed before anybody sees block h's transactions. N = 10,080 (7 days) is long enough
that a burst doesn't make some blocks worth much more than others (no reorg incentive: at the RVN record day of
section 14 the payout stays below 1% of the subsidy) and short enough that miners see the money within a week or two.

Recoup over time is inherent in any schedule: a miner with hash share s earns about s of every pool share in the long
run, as it earns s of all transaction fees. A 30% pool that issues gets back 30% × 30% = 9% of its fees, spread over
weeks and shared with every competitor's blocks; the 50% burn keeps the fee costly.

## 6. Fund payloads

One output whose script is exactly `OP_RETURN` (`6a`) followed by one minimal push of the payload (direct push up to 75
bytes, `4c` + one length byte above that; at most 255 bytes). Its value is the deposit.

```
offset size field
0      3    magic 46 4e 44 ("FND")
3      1    version 01
4      1    operation
5      ...  fields
```

| op | name | fields | value (deposit) | where |
|---|---|---|---|---|
| 1 | PROPOSE | amount i64, payee str, document_hash 32, title str | >= `nFundProposalDeposit`, all to the fund | non-coinbase |
| 2 | BALLOT | proposal txid 32 (internal order), choice u8 | 0 | non-coinbase |
| 3 | EXECUTE | proposal txid 32, amount i64 (must equal the proposal's) | 0 | non-coinbase |
| 4 | VETO | proposal txid 32 | 0 | coinbase only |
| 5 | DONATE | target u8 (0 pool, 1 fund) | >= 1, all to the target | non-coinbase |

- **FF-1** Once active an output whose script starts with `6a`, then a push whose data starts with the magic, MUST decode
  exactly: known version and op, every field present, nothing after the last field, minimal push, data that re-encodes to
  the same bytes (`bad-fund-payload`).
- **FF-2** Bounds (`bad-fund-payload`): amount 1 coin to `MAX_MONEY`; payee exactly a P2PKH (25 bytes, `76a914<20>88ac`)
  or P2SH (23 bytes, `a914<20>87`) script; title 1 to 64 bytes, each 0x20 to 0x7e; choice 0 (yes), 1 (no) or 2 (abstain);
  target 0 or 1.
- **FF-3** At most one payload per non-coinbase transaction (`bad-fund-multiple`). In a coinbase only VETO payloads, at
  most `nFundMaxOpen`, for distinct proposals (`bad-fund-coinbase`).
- **FF-4** The value of the payload output MUST be what the table says (`bad-fund-value`). A payload is never a coin: its
  value leaves the UTXO set and enters the escrow named by the operation.
- **FF-5** The fixed format is a safeguard: a proposal says exactly how much goes to exactly which script; it carries the
  hash of a document (published anywhere; the hash makes it unchangeable) and a short title. Nothing else is executable:
  no scripts, no recurring payments, no change of parameters.

## 7. Proposals, voting, objection, execution

### 7.1 Proposing

- **FG-1** PROPOSE in block Hp is valid if its fields pass FF-2, its deposit is at least `nFundProposalDeposit`, and fewer
  than `nFundMaxOpen` proposals are open (status VOTING, OBJECTION or PAYABLE at Hp) (`bad-fund-too-many`). Anyone may
  propose. The deposit is added to F at once (it is never refunded: the anti-spam price of a proposal).
- **FG-2** The proposal is stored under its txid with Hp, amount, payee, document hash, title, deposit, the electorate
  base `supply(Hp - 1)` and zero tallies.

### 7.2 Timeline and status

```
E = Hp + nFundVoteBlocks       O = E + nFundObjectionBlocks       X = O + nFundExecuteBlocks
```

| status at height h (the block being validated) | condition |
|---|---|
| VOTING | h <= E |
| REJECTED | h > E and not passed (7.4) |
| OBJECTION | passed, E < h <= O |
| VETOED | passed, h > O, vetoes >= `nFundObjectionBlocks × nFundVetoBps / 10000` (rounded up) |
| PAYABLE | passed, not vetoed, O < h <= X, not executed |
| EXECUTED | executed |
| EXPIRED | passed, not vetoed, h > X, not executed |

The status is a function of the stored record and h; nothing is moved at a boundary.

### 7.3 Ballots (electorate `COIN_AGE`, section 8)

- **FG-3** BALLOT in block h counts if the proposal exists and Hp < h <= E (`bad-fund-ballot-window`). Its weight is the
  sum of the values of the transaction's inputs whose coins were created **before** Hp (coin height < Hp). Weight 0:
  `bad-fund-ballot-weight`. The weight is added to the tally of the choice (yes, no, abstain).
- **FG-4** A coin votes once per proposal by construction: spending it is the vote, and the new coins it creates are
  younger than Hp. A holder who moved coins after Hp can't vote with them; a holder can't change a ballot. A holder may
  vote with several transactions (several coins).
- **FG-5** Any script type votes (P2PKH, P2SH multisig, P2AH, PQ outputs once active): the spend proves control. Asset
  outputs weigh their coin value (normally 0).

### 7.4 Passing

```
cast = yes + no + abstain
passed  <=>  cast × 10000 >= base × nFundQuorumBps        (minimum turnout; base = supply(Hp - 1))
        and  yes > no
        and  yes × 10000 >= (yes + no) × nFundThresholdBps
```

All in 128-bit integers. The tallies stop changing after E, so `passed` is fixed from E + 1 on.

### 7.5 Objection and miner veto

- **FG-6** VETO in the coinbase of block h counts if the proposal passed and E < h <= O (`bad-fund-veto`); one per
  proposal per block. Vetoes only count; they never pass anything. Miners veto with `-fundveto=<txid>` or
  `setfundveto txid true`; `getblocktemplate` lists the veto scripts in `feesplit.veto_scripts` for pool software.
- **FG-7** The objection window is also the time for everyone else: wallets, explorers and the Qt Governance page show
  passed proposals as "in objection until block O" with the payee and the document hash.

### 7.6 Execution and caps

- **FG-8** EXECUTE in block h is valid (`bad-fund-execute` otherwise) if the proposal is PAYABLE at h, `amount <= F`, and
  `spent + amount <= cap` (`bad-fund-cap`), and the transaction's outputs paying exactly the payee script total at least
  `amount` (`bad-fund-payee`). Anyone may execute (normally the payee). It releases `amount` from the fund: the value rule
  becomes `sum(inputs) + amount >= sum(outputs)` (as vault VE-2); the executor pays the fee from its own inputs.
- **FG-9** Cap period `k = floor(h / nFundCapPeriod)`. At the first block of a period (the first active block whose `k`
  differs from the stored one) `cap_base = F` (before that block's changes), `spent = 0`. `cap = floor(cap_base ×
  nFundCapBps / 10000)`. An execution adds its amount to `spent`. A proposal too large for this period may be executed in
  a later period while it is still PAYABLE; one larger than any cap can ever be expires.
- **FG-10** Each proposal executes once, exactly its amount, to exactly its payee.

## 8. Who votes (the open question)

The fund can only be as good as its electorate. Four candidates:

| | A. coin holders by snapshot | **A'. coin holders by unmoved coins (coin age)** | B. a governance asset | C. miner signalling | **D. A' + miner veto (recommended)** |
|---|---|---|---|---|---|
| How | balances of every address at height S, kept by consensus | spend coins older than the proposal with a ballot payload (7.3) | holders of an asset (`GOV`) vote with its units | coinbases carry yes/no during the window | holders pass, miners can only stop |
| New state | per-address coin balances at S: a consensus address index, large | none (3 tallies per proposal) | an asset and its distribution rules | counters | 3 tallies + 1 counter |
| Sybil resistance | by coin | by coin | by asset | by hash | by coin and hash |
| Exchanges | dominate silently: custodial balances count without anybody acting | can vote only by moving their (cold) coins on chain, in public, with their customers watching | depends on distribution | none | as A', and miners can stop an exchange-made decision |
| Miners | as holders | as holders | depends | decide everything (a few pools hold the majority of hash on both chains) | backstop only |
| Distribution question | none | none | **who gets it?** airdrop to holders (= A, frozen), sale (plutocracy, securities law), to miners (= C), to fee payers (buys votes with fees) | none | none |
| Cost to vote | none | one transaction fee | one transaction | none for pools | one transaction fee |
| Vote buying | coins lent across S | old coins must sign: lending = custody | asset is tradeable: votes are for sale | pools can sell blocks | as A' |
| Work | heavy | small | medium, plus politics | small | small |

**Recommendation (recommended, owner to confirm): D.** Holders with coins older than the proposal decide, at a 1% supply
quorum and 60% approval; miners hold a veto during a 7-day objection window (half the blocks); payouts are capped at 10%
of the fund per 30 days; the shares themselves are out of reach. Reasons: no new state and no snapshot index; no
distribution fight; an exchange can't vote by doing nothing, it must sign with its stored coins in public; miners, who
receive the pool share and secure the chain, can stop a captured vote but can't spend a coin by themselves; the worst
case of a captured vote is one cap (10% of the fund) per month, visible for two weeks before it pays.

### 8.1 Interface

```cpp
// src/assets/feesplit.h
enum class FundElectorate : uint8_t { COIN_AGE = 1, COIN_AGE_MINER_VETO = 2 };
//! Weight of a ballot transaction for proposal p in block nHeight (0 = not a vote)
CAmount FundBallotWeight(const Consensus::Params&, const CTransaction&, const std::vector<Coin>& vSpent, const CFundProposal& p, int nHeight);
//! Does a veto count for proposal p in block nHeight under this electorate?
bool FundVetoCounts(const Consensus::Params&, const CFundProposal& p, int nHeight);
```

Every consensus caller goes through these two functions; the electorate is `consensus.nFundElectorate`. `COIN_AGE` is A'
alone (vetoes refused), `COIN_AGE_MINER_VETO` is D. A governance asset (B) or miner votes (C) would be new enum values
with their own weight function; the proposal, tally, objection, cap and execution code doesn't change.

## 9. State, undo, reorganisation

State (asset database, keys `X` scalars, `x`+txid proposals, `w`+block hash undo, `e` best block):

```
scalars:   pool, fund, cap_period, cap_base, spent, fees, burned, to_pool, to_fund, pool_paid, pool_returned,
           fund_paid, deposits, donations_pool, donations_fund
proposal:  txid, height, amount, payee, document_hash, title, deposit, base, yes, no, abstain, vetoes, executed_height
```

- **FU-1** Per block the undo record holds the scalars before the block and the prior version (or absence) of every
  proposal the block touched, in the order of first change. Disconnecting restores them exactly. Undo is kept for every
  block.
- **FU-2** The registry, its undo and best block live in the asset database. At start a registry out of step with the
  chain (crash, `-reindex-chainstate`, a release without fee_split that connected active blocks) is undone to the fork
  and replayed from the block files, or rebuilt (as the vault and mineable registries).
- **FU-3** `getfeesplitinfo.state_hash` is SHA256 of the serialized scalars and proposals in txid order: two nodes at the
  same tip agree on it; reorg tests compare it with a node that never reorganised.
- **FU-4** Required reorg tests: across the activation; over a block with a fee, a payout, a returned payout, a proposal,
  ballots, a veto, an execution and a cap period boundary; restart and `-reindex`.

## 10. Mempool and policy

- **FM-1** Standard once active: a well-formed payload whatever `-datacarriersize` says; it must be the transaction's only
  `OP_RETURN` output.
- **FM-2** All consensus rules for the next block apply at acceptance, against the state at the tip.
- **FM-3** One unconfirmed PROPOSE and one unconfirmed EXECUTE in the mempool at a time (`fund-proposal-in-mempool`,
  `fund-execute-in-mempool`): both depend on shared limits (open count, cap). Ballots and donations have no limit.
- **FM-4** After every change of the tip the mempool rechecks its payload transactions against the new state and removes
  those that fail (a ballot after E, an execution over the cap). After a reorganisation to a tip where the next block is
  not active they are removed.
- **FM-5** Transactions spending FB coins are refused (FS-3). Fee outputs are standard as today.
- **FM-6** Payload outputs have no dust limit. RBF (where present): a replacement must pass FM-2 and FM-3 like the
  original; replacing an EXECUTE or PROPOSE with the same op is allowed (G6, approved 2026-12-04).

## 11. RPC (same names, arguments, results and errors on both chains)

| Call | Arguments | Result |
|---|---|---|
| `getfeesplitinfo` | none | `{active, height, shares{burn,pool,fund}, pool{balance, next_payout, release_blocks, half_life_blocks, paid, returned}, fund{balance, cap_period, cap_base, cap, spent, available, period_ends}, totals{fees, burned, to_pool, to_fund, deposits, donations_pool, donations_fund}, electorate, state_hash}` |
| `getfeesplitamounts` | amount | `{amount, burn, pool, fund}`: how a fee of this size is split (works before activation) |
| `getfundinfo` | none | `{balance, cap, spent, available, open, max_open, deposit, vote_blocks, objection_blocks, execute_blocks, quorum_bps, threshold_bps, veto_bps, electorate}` |
| `listfundproposals` | ( status ) | array of proposal objects |
| `getfundproposal` | txid | `{txid, height, amount, payee, document_hash, title, deposit, status, vote_end, objection_end, execute_end, yes, no, abstain, cast, quorum, quorum_met, approval_bps, passed, vetoes, veto_needed, executed_height}` |
| `createfundproposal` | amount payee_address title document_hash ( deposit ) | `{txid, vote_end, objection_end, execute_end}` (wallet) |
| `votefundproposal` | txid choice ( max_inputs ) | `{txids, weight}`: spends every wallet coin older than the proposal back to the wallet, in as many transactions as needed (wallet) |
| `executefundproposal` | txid | txid: pays the payee from the fund; the wallet pays the fee (wallet) |
| `donatefeesplit` | target amount | txid (`"pool"` or `"fund"`) (wallet) |
| `setfundveto` | txid veto | `{txid, veto}`: this node's miner vetoes the proposal in blocks it builds |
| `listfundvetoes` | none | the node's vetoes |

- `getblocktemplate` adds `feesplit: {pool_payout, veto_scripts}`; `coinbasevalue` includes the payout.
- `decoderawtransaction`/`decodescript` show a payload as `fund` with every field.
- `gettxoutsetinfo` is unchanged (FB coins stay in the UTXO set as before; the escrow is in `getfeesplitinfo`).
- Errors: -8 bad argument, -5 unknown proposal, -6 not enough funds or no eligible coins, -26 with the consensus reason,
  -32600 "fee_split is not active". Read-only calls work before activation and return `active: false`.

## 12. Qt: Governance page

A left-bar page **Governance** (hidden until active, as Vaults):
- Header tiles: fund balance, this period's cap / spent / available, pool balance and next payout, totals burned /
  to pool / to fund, with the shares.
- Proposals table: title, amount, payee, status, votes yes/no/abstain with a turnout bar against the quorum, end heights;
  filter by status. Details pane: document hash (copy), timeline, veto count.
- Actions: New proposal (amount, payee address, title, document hash, deposit shown and confirmed), Vote yes / no /
  abstain (shows the weight the wallet can cast and how many transactions it takes), Execute (enabled for PAYABLE within
  the cap), Donate to pool or fund.
- Wording: "community fund", "proposal", "vote"; no "earn" or "yield".

## 13. Interactions

| With | Rule |
|---|---|
| Tolls | a toll is a payment to a holder script, not a fee: it never goes to an FB address and is never split. Tolled transfers are unaffected. |
| Vault assets | MINT (500/100) and EXECUTE action 2 (100) burn to FB addresses: split. Vault deposits are `VLT` payloads, not fees. Both features release escrow; at integration `CheckTxInputs` gets `VaultClaimedRelease(tx) + FundClaimedRelease(tx)` (one transaction can't carry both payloads: one `OP_RETURN`, FM-1). |
| Vote tokens | registration pays no FB fee in version 1; tally addresses are not FB. Fund ballots are coin ballots and have nothing to do with `BASE^PART`. |
| Phase-1 holder voting (AV payloads) | separate: AV ballots vote on asset proposals by asset weight; fund ballots are `FND`. |
| Names | names are root and sub assets: their burns are split. |
| Mineable assets | registration burn (mineable issue address) is split; mineable claims are coinbase outputs of value 0, unaffected. The pool payout goes to the miner's normal output. |
| assets_v2 metadata / remint | burns to the reissue address: split. Burn-mint (assets) not. |
| Offers, HTLC | unaffected. |
| P2AH, PQ outputs | may hold coins that vote (FG-5) and may receive executions only as P2PKH/P2SH payees (FF-2). |
| RBF | FM-6. |
| Evrmore dev fund | FP-4. |
| Supply | Coins in existence = UTXO total + P + F + vault escrow. Coins at FB addresses stay in the UTXO set but can never move (FS-3), so trackers that count FB balances as burned should subtract `to_pool + to_fund − pool_paid − fund_paid` from "burned" (all in `getfeesplitinfo.totals`) — that much was redirected rather than destroyed and is either paid out or still held. Payouts never exceed what was redirected, so total issuance stays at or below the subsidy schedule. |

## 14. The money involved (main-net burn history, local block files)

Read with `contrib/feesplit/scan_burns.py` over the main-net block files of both chains (no network; outputs to each
burn address by value, stale blocks' duplicates counted once by txid; read 2026-12-04). Coins, rounded. "Fees" = the 10
fee burn addresses (what fee_split would split); the global burn address is listed for comparison and is not split.

| | Ravencoin | Evrmore |
|---|---|---|
| Blocks read | 4,653,790 (2018-01 to 2026-12) | 2,138,241 (2022-10 to 2026-12) |
| All-time fees | 13,730,358 RVN | 19,222,117 EVR |
| Largest kinds | issue 12.31M (24,953), reissue 0.52M, sub 0.37M, unique 0.30M (53,799), qualifier 0.18M | qualifier 10.79M (10,787), issue 8.38M (16,770) |
| Global burn (not split) | 3,908,286 (6,636 outputs) | 0 (72 outputs, dust) |
| Fees by year | 2018 7.79M, 2019 2.41M, 2020 1.25M, 2021 1.08M, 2022 0.56M, 2023 121k, 2024 150k, 2025 143k, 2026 226k | 2022 181k, 2023 213k, 2024 339k, 2025 7.79M, 2026 10.70M |
| Last 12 months | 229,070 (spikes 82k in 2026-09 and 2026-10) | 11,156,500 (peak 4.48M in 2026-08; near zero in 2026-10 and 11) |

What 50/30/20 would have meant over the last 12 months:

| | Ravencoin | Evrmore |
|---|---|---|
| Burned | 114,535 | 5,578,250 |
| Future-miner pool | 68,721 (about 0.13 RVN per block, 0.01% of a 1,250 RVN subsidy) | 3,346,950 (about 6.4 EVR per block, 0.46% of a 1,389 EVR subsidy) |
| Community fund | 45,814 | 2,231,300 |
| Fund cap per 30 days (10% of the fund at the period's start) | at most about 4.6k after a year | at most about 223k after a year |

Reading: on Ravencoin the amounts are small (asset issuance peaked in 2018); the pool changes miner income by a rounding
error and the fund would grow by tens of thousands of RVN a year. On Evrmore, qualifier and issue fees since 2025 make the
fund meaningful (millions of EVR a year) but bursty: one month (2026-08) brought 40% of the year, which the pool's
ceil(P/10080) release smooths over about two weeks (half-life 6,987 blocks). Fees here are counted by burn address only;
the activation-time totals start from zero (FA-3), nothing earlier is redistributed.

## 15. Surfaces (what the other jobs need)

**ElectrumX (both chains)**
- New methods: `blockchain.feesplit.info` (= `getfeesplitinfo`), `blockchain.fund.proposals(status)` (=
  `listfundproposals`), `blockchain.fund.proposal(txid)`; cache per block, invalidate on reorg.
- Notifications: `blockchain.fund.subscribe` → status hash of the proposal list (SHA256 of `state_hash`), pushed per block.
- Indexing: payload outputs (`6a` + push `FND01...`) decoded in transaction history like VLT payloads; they have no
  scripthash (no address). FB coins can't be spent (FS-3): nothing to index.
- Protocol bump with the other round-4 additions (1.14 → 1.15).

**Electrum (both chains)**
- Nothing changes for fees: issue/reissue transactions are built and checked exactly as now. Show the split in the issue
  confirm dialog ("500 RVN fee: 250 burned, 150 to the miner pool, 100 to the community fund") once `active`.
- New tab "Governance": fund/pool tiles, proposal list, details; vote = spend eligible coins (height < proposal height)
  back to the wallet with a BALLOT payload (needs the coin heights the wallet already has from history); create
  proposal (payload + deposit); execute (payload, release counted as input: the tx's fee is `inputs + amount − outputs`).
- Transaction serializer: OP_RETURN with non-zero value (deposit) and the `FND` push.
- Hardware wallets: payload outputs are plain OP_RETURN outputs (Trezor/Ledger show them as data); a non-zero OP_RETURN
  value must be confirmed by the user.

**Sisyphus (daemon, MCP, desktop, mobile, explorer)**
- Daemon RPC client: the 11 calls of section 11; types for proposal and info objects.
- MCP tools: `feesplit_info`, `fund_proposals`, `fund_proposal`, `fund_vote`, `fund_propose`, `fund_execute`.
- Desktop: Governance page (as Qt section 12) in 7 locales; explorer: show payloads, mark FB outputs as "fee: burned /
  pool / fund", pool payout in coinbase details, fund page with proposal timelines.
- Mining (pool server stratumd and the miner): take `coinbasevalue` from `getblocktemplate` as today (payout included);
  optional operator setting for vetoes (put `feesplit.veto_scripts` in the coinbase).
- Mobile: read-only fund/pool view, proposal list, vote through the paired node.

## 16. Test vectors

`src/test/data/fee_split_vectors.json`, groups:

| Group | Content |
|---|---|
| SPLIT | amounts (every fee of the base chain and edge values 1, 3, 9999, MAX_MONEY) → burn/pool/fund |
| PAYOUT | pool sequences: payouts for several blocks with credits and returns |
| PAYLOAD | every op encoded, and refusals (version, op, trailing bytes, bounds, title bytes, payee forms, push form) |
| TALLY | passing at the quorum and threshold boundaries, yes = no, 128-bit products |
| VETO | veto threshold for several window lengths |
| CAP | cap periods, cap_base, executions over and under the cap |

Run by the unit tests of both nodes and by the generator's Python implementation.

## 17. Decisions (proposed; the owner decides)

| # | Question | Proposed |
|---|---|---|
| FD-1 | Deployment | own bit 19, independent of assets_v2, start 2100-01-01 on main/test |
| FD-2 | Shares | 50 / 30 / 20 (options in section 3); fixed by fork only |
| FD-3 | How the split is captured | from the existing fee output (no new format; FS-1); alternative: a second `FND` output paid by the issuer (every wallet and Electrum must change, and every fee rule needs context): not chosen |
| FD-4 | Pool schedule | fixed fraction ceil(P/N), N = 10,080; unclaimed payouts return to the pool |
| FD-5 | **Electorate** | **D: coin holders by unmoved coins + miner veto (recommended, owner to confirm)** |
| FD-6 | Fund safeguards | cap 10% of the fund per 30 days; vote 7 days; objection 7 days; quorum 1% of supply; 60% approval; veto at 50% of objection blocks; deposit 100 coins; 32 open |
| FD-7 | FB coins | unspendable once active (FS-3) |
| FD-8 | Evrmore dev fund and the pool payout | dev fund from subsidy + fees only (payout not taxed) |
| FD-9 | Quorum base | supply from the subsidy schedule; Evrmore's airdrop not included (makes Evrmore's quorum easier); alternative: add the airdrop total as a constant |
| FD-10 | Execution | anyone executes a PAYABLE proposal by transaction (no required coinbase output, so pool software needs nothing) |
| FD-11 | Global burn address | not split (voluntary burns stay burns) |

## 18. Risks, in plain words (for the owner)

- **Governance capture.** A rich holder or an exchange that is willing to move its stored coins can pass proposals. The
  quorum, the miner veto, the two-week delay and the 10% cap limit the damage to one cap per month, in public. They don't
  make capture impossible.
- **Miners.** The pool raises miner income by 30% of asset fees; miners might prefer more issuance (they can't create it)
  or veto proposals that don't suit them (they can only stop, never spend).
- **Less burn.** Half of every fee is no longer destroyed. Issuance still costs the full fee to the issuer; total supply
  can't exceed the schedule, but less coin leaves forever.
- **Legal (not legal advice).** A protocol fund that pays people by vote may look like a treasury of an organisation to
  regulators and tax authorities; payees receive income. The software only enforces the vote. Keep it in its own
  deployment so each chain decides; get advice before main-net activation.
- **Accounting.** Explorers and supply trackers that treat FB balances as burned will overstate burns by `to_pool +
  to_fund` unless they read `getfeesplitinfo`.
- **Low activity.** Fees depend on issuance waves (section 14): the pool and fund may be small for months.

## 19. Change log

- 2026-12-04: draft 1.
