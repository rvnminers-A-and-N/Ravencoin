# vault_assets: vault assets (`^NAME`) for Ravencoin and Evrmore

| | |
|---|---|
| Status | Draft 1. The owner approved every open decision (VD-1..VD-14) at its recommended default on 2026-12-04. Nothing is scheduled. |
| Date | 2026-12-04 |
| Type | Hard fork (consensus), its own deployment `vault_assets`, on top of `assets_v2`; with policy, RPC, wallet, Qt and index parts |
| Chains | Ravencoin (feat/assets-v2) and Evrmore (feat/assets-v2 on 1.1); identical rules, formats, RPCs and vectors |
| Source idea | Hans Schmidt, "Vault Assets - Fungible Assets with Native EVR Face Value" (mastering_evrmore, 2022-07-22), the Evrmore whitepaper section 4 and the DeFi roadmap (as read in evrmore-planned.md 3.12). No code existed. |
| Vectors | `src/test/data/vault_assets_vectors.json` (written by `contrib/vaultassets/gen_vault_assets_vectors.py`; the same file is in both branches) |
| Conventions | those of assets-v2-spec.md: MUST/MUST NOT, hex bytes, little-endian integers, amounts in base units (10^-8) as signed 64 bit, `str(s)` = one length byte then the bytes, "coin" = RVN or EVR, `MAX_MONEY` = 21,000,000,000 coins on both |

"Vault" in this document means only these `^NAME` assets. P2AH addresses are "token-controlled addresses" in user-facing
text (decisions 2026-12-04); their RPC names (`*assetauth*`) are unchanged and unrelated.

## 0. Summary

A vault asset `^NAME` is a fungible asset with a coin **face value**. The coin behind it sits in a consensus-held escrow,
the **fund**, which no key can spend. Each unit can be **melted**: the units disappear and the holder receives the unit's
share of the fund. The holder of `NAME!` can **unmelt** melted units or **remint** new ones, but only by paying the current
face value into the fund, so nobody is diluted. Anybody can **top up** the fund, which raises the face value of every unit.

A vault may pay **interest** (coin moves each period from a second escrow, the **reserve**, into the fund) or charge
**demurrage** (coin moves each period from the fund into the reserve). The reserve is funded by deposits and withdrawn
only to the vault's designated **interest address**. When the reserve is empty, interest simply stops until it is refilled.
All arithmetic is exact integer arithmetic with the rounding fixed below.

Holders can **vote** (the asset-voting format of feat/asset-voting, made binding for vaults) on four actions: unmelt
when the vault requires a vote for it, remint at zero value (a DAO cash-out), new interest terms, and a reserve
withdrawal while interest is promised. A passed vote lets the owner execute exactly the action voted on.

Everything is state in the asset database with undo, so reorganisations, restarts and reindexing give the same state.
Escrowed coin is still part of the coin supply and is reported as such.

## 1. Terms

| Term | Meaning |
|---|---|
| active | `vault_assets` and `assets_v2` are both ACTIVE for the block being validated, each by the state of the block's parent (A-4 of assets-v2-spec) |
| base | the root or sub-asset name after `^` (`^ACME/BONDS`: base `ACME/BONDS`) |
| owner token | `base!` (`ACME!`, `ACME/BONDS!`) |
| C | circulating units: `total - melted` |
| AQ, melted | units melted and not yet unmelted (Hans's "Authorized_Quantity") |
| total | units in existence including melted ones (`C + AQ`) |
| EF, fund | coin in escrow behind the circulating units (Hans's "EVR_Fund") |
| IR, reserve | coin in escrow for interest and demurrage |
| face value | of `u` units: `u × EF / C`, rounded as in section 6 |
| holder | the base script of an output (K, S or A of assets-v2-spec section 3), as everywhere in assets_v2 |
| payload | the data of the vault operation output (section 4) |
| deposit | the coin value of the payload output |
| release | coin a transaction takes out of escrow (section 5) |

## 2. Activation

| Parameter | Ravencoin main | Evrmore main | Testnets | Regtest |
|---|---|---|---|---|
| name, bit | `vault_assets`, **18** | same | same | same |
| window, threshold | 2016, 1815 (90%) | same | same | 144, 108 |
| start, timeout | not scheduled (start 2100-01-01) | same | not scheduled | 0, none |
| `locked_in_periods` | 22 | same | 22 | 1 |
| P2P gate | protocol **70032** | same | same | same |

- **VA-1** The rules of this document apply to block B if and only if `vault_assets` and `assets_v2` are ACTIVE by B's
  parent. A block of a chain where `vault_assets` is ACTIVE and `assets_v2` is not follows assets_v2's rules only; vault
  forms there are data without meaning (VA-3). So the order of the two activations does not matter.
- **VA-2** Mechanics as assets-v2-spec A-1 to A-8 (extended LOCKED_IN, timeout before count, parent's state, no context in
  `CheckTransaction`/`CheckBlock`, no flag day). From activation a node disconnects peers below protocol 70032.
- **VA-3** Before activation a block is valid if and only if it is valid without this document. A payload is then an
  ordinary `OP_RETURN` output and its value is lost, as for any `OP_RETURN` output today; `^` names stay invalid
  (`bad-txns-transfer-asset-name-invalid` and the other reasons of the base release). A coin or payload from before
  activation never gains a vault meaning later.
- **VA-4** The mempool refuses vault payloads, `^` names and AV proposals or ballots for `^` names before activation
  (non-standard, `vault-assets-not-active`).

Bits: 14 assets_v2, 15 pq_v2 (proposed), 16 tolls (proposed), 17 left for vote tokens (vote-tokens job). 18 is free on
both chains. Bits 28 and 29 are set by every block on both chains.

## 3. Names

```
vault    = "^" base         base = root *( "/" part )   (assets-v2-spec section 4)     at most 31 bytes in all
```

- **VN-1** A vault name is `^` followed by a valid root or sub-asset name of this chain (reserved roots included: `^RVN`,
  `^EVR` are not names). Asset type `VAULT` (13). At most 31 bytes, so the base has at most 30.
- **VN-2** `^` starts no other type. The vote form `base^part` (G-6) is unchanged and different: its `^` is never first.
  `^A!`, `^A#T`, `^A~C`, `&^A`, `$^A`, `#^A`, `^^A` and `^A^B` are not names. `^A/B` is the vault of `A/B`, not a sub-asset
  of `^A`. (Hans writes `^MYNAME/^MYSUBNAME`; see D-3.)
- **VN-3** A vault name has no owner token, no uniques, channels, sub-assets, mineable form or verifier. It is never a
  P2AH key (P-10 of assets-v2-spec). It may sit on K, S and A bases like any fungible asset.
- **VN-4** Units of a vault name are created only by MINT, UNMELT, REMINT and EXECUTE (actions 1 and 2) and destroyed only
  by MELT. Its outputs are `t` (transfer) outputs only; `q Q r R o` outputs with a vault name are invalid
  (`bad-vault-asset-form`). The burn-mint counters (R-1) never count vault units: sent to a burn address they are lost,
  but remain in C (D-11).

## 4. Payload

One output whose script is exactly `OP_RETURN` (`6a`) followed by one minimal push of the payload (`4c` + 1 length byte
above 75 bytes; at most 255 bytes). Its value is the deposit.

```
offset size field
0      3    magic 56 4c 54 ("VLT")
3      1    version 01
4      1    operation
5      1+n  name, str(), a vault name
5+1+n  ...  fields of the operation
```

| op | name | fields after the name | deposit (output value) |
|---|---|---|---|
| 1 | MINT | flags u8, units u8, amount i64, fund i64, reserve i64, period u32, rate i32, fixed i64, quorum_min u16, threshold_min u16, interest_script str, metadata hash field (only with flag bit 5) | fund + reserve |
| 2 | TOPUP | deposit i64 | deposit, at least 1 |
| 3 | MELT | amount i64, payout i64 | 0 |
| 4 | UNMELT | amount i64, deposit i64 | deposit |
| 5 | REMINT | amount i64, deposit i64, flags u8, units u8 (`ff` unchanged), metadata hash field (only with flag bit 5) | deposit |
| 6 | RESERVE | deposit i64 | deposit, at least 1 |
| 7 | WITHDRAW | amount i64 | 0 |
| 8 | EXECUTE | proposal txid (32, internal order), action (section 9.4), deposit i64 | deposit |

Flags (MINT, and the new values in REMINT):

| bit | name | meaning | may change |
|---|---|---|---|
| 0 | remintable | REMINT at face value is allowed (Hans's "reissuable") | 1 → 0 only |
| 1 | unmelt_by_vote | UNMELT only through a passed vote (EXECUTE action 1) | 0 → 1 only |
| 2 | zero_remint_by_vote | remint at zero value is allowed through a passed vote (EXECUTE action 2) | 1 → 0 only |
| 3 | terms_by_vote | holders may change the interest terms by vote (EXECUTE action 3) | 1 → 0 only |
| 4 | metadata_mutable | REMINT may set a new metadata hash | 1 → 0 only |
| 5 | metadata hash present | format only: a hash field follows | - |
| 6, 7 | zero | | - |

Changes may only make a vault more restrictive for its owner (Hans: "more restrictive but not more permissive").

- **VP-1** A payload is a transaction output whose script starts with `6a`, then a push whose data starts with the magic.
  Once active such an output MUST decode exactly: known version and operation, a vault name, every field present, nothing
  after the last field, minimal push, data that re-encodes to the same bytes (`bad-vault-payload`). Unknown flag bits:
  `bad-vault-payload`.
- **VP-2** At most one payload per transaction (`bad-vault-multiple`), never in a coinbase (`bad-vault-coinbase`). A
  transaction with a payload carries no other `OP_RETURN` output with the AV or MNBL magic and no `q Q r R` output
  (`bad-vault-combined`); owner tokens and other assets may be transferred in it.
- **VP-3** The deposit is the value of the payload output and MUST equal the operation's deposit (`bad-vault-value`):
  fund + reserve for MINT, the deposit field for 2, 4, 5, 6 and 8, zero for 3 and 7.
- **VP-4** Field bounds (`bad-vault-payload`): amounts and deposits 0 to `MAX_MONEY`; units 0 to 8 (`ff` in REMINT);
  period 60 to 525,600; |rate| at most 100,000,000 (10% per period, in parts per 10^9); |fixed| at most `MAX_MONEY`;
  rate and fixed not of opposite signs; quorum_min 1 to 10,000; threshold_min 5,001 to 10,000; interest_script empty if
  rate and fixed are both 0, otherwise exactly a K, S or A base script (25, 23 or 25 bytes); hash fields as H-1.
- **VP-5** A payload is never a coin. Its value leaves the UTXO set and enters the escrow named by the operation; nothing
  else can spend it.

## 5. Escrow and value

- **VE-1** Each vault has two escrow balances, fund (EF) and reserve (IR), kept by every node in the vault record. They
  change only by the rules of sections 6 to 9. No script, key or signature can spend them.
- **VE-2** A transaction's release is the payout of MELT, the amount of WITHDRAW, or the amount of EXECUTE action 4;
  otherwise 0. Value rule once active: `sum(inputs) + release >= sum(outputs)`, else `bad-txns-in-belowout`. The fee is
  `sum(inputs) + release - sum(outputs)`. The release is read from the payload (no context); the rules of sections 6 and
  9 then decide whether it is allowed.
- **VE-3** Supply: the coin supply is the UTXO set plus every vault's EF and IR. Coins lost in other `OP_RETURN` outputs
  stay lost. `getvaultsupply` and `gettxoutsetinfo` (field `vault_escrow`) report the escrow; a node checks at start
  that the registry's total equals the sum of its records.
- **VE-4** The released coin may go to any outputs, except for WITHDRAW and action 4 (VR-3).

## 6. Arithmetic and rounding

All values are integers. `muldiv(a, b, c)` is `floor(a × b / c)` computed exactly (the product may need 126 bits; the
nodes use 256-bit arithmetic, which is exact on 32-bit platforms too). `muldiv_up(a, b, c)` is `ceil(a × b / c)`.

```
face_down(u) = EF                       if u = C
             = muldiv(u, EF, C)          otherwise                 (melt: the holder gets at most this)
face_up(u)   = 0                        if C = 0
             = muldiv_up(u, EF, C)       otherwise                 (unmelt, remint: the payer pays at least this)
```

- **VR-1** Rounding favours the units that stay: a melt pays at most the floor, an unmelt or remint costs at least the
  ceiling, and remainders stay in the fund. The owner can therefore not take coin out by reminting and melting in a loop
  (Hans's footnote, kept). The last melt takes the whole fund, so EF = 0 whenever C = 0 (invariant **I-1**).
- **VR-2** Amounts of units fit the vault's units (`bad-vault-amount`, as `CheckAmountWithUnits`). total stays at most
  `MAX_MONEY`; EF + IR of a vault stays at most `MAX_MONEY` (`bad-vault-amount`).
- **VR-3** The rate part of a period is `muldiv(EF, |rate|, 10^9)`; |interest| is rounded down in both directions: the
  reserve pays a little less interest, the fund pays a little less demurrage.

## 7. Interest and demurrage

The terms are `period` (blocks), `rate` (signed, parts per 10^9 of EF per period), `fixed` (signed coin per period) and
`interest_script`. Positive means interest (reserve to fund), negative demurrage (fund to reserve). `start` is the height
of the block that minted the vault or last changed its terms; `settled` is the number of periods applied since `start`.

```
due(h)   = floor((h - start) / period)              periods whose boundary start + k × period is at or before h
step:    if C = 0: nothing
         positive: want = muldiv(EF, rate, 10^9) + fixed;      pay = min(want, IR);  IR -= pay;  EF += pay
         negative: want = muldiv(EF, -rate, 10^9) - fixed;     take = min(want, EF); EF -= take; IR += take
settle(h): while settled < due(h): step; settled += 1.   If a step moves nothing, settled = due(h) at once.
```

- **VI-1** Before a transaction of block h reads or changes a vault (any operation, a binding proposal or an execution),
  the vault is settled to h. A vault that nothing touches is settled lazily: its state at any height is `settle(h)` of
  its last stored state, which every node computes the same way. RPCs report the state settled to the tip and to the
  next block.
- **VI-2** "Moves nothing" is a fixed point: with the same EF, IR and C every later step moves nothing too, until a
  transaction changes one of them, and that transaction settles first. This bounds the work: one step per period at most,
  and none once the reserve (interest) or the fund (demurrage) is empty.
- **VI-3** When the reserve runs dry, interest stops: periods that pass while it is empty pay nothing and are never paid
  later. A RESERVE deposit restarts payments from the next boundary. When demurrage has emptied the fund, the units have
  face value 0 until a top-up. No step can make EF or IR negative.
- **VI-4** Changing terms (action 3) settles to h with the old terms, then sets the new terms, `start = h`, `settled = 0`.
- **VI-5** Interest moves coin between two escrows of the same vault, so the escrow total and the supply never change by
  interest or demurrage.

## 8. Operations

All rules use the vault's state settled to the block's height (VI-1) and the effect of earlier transactions of the same
block. "Owner" means: an input of the transaction carries the owner token (amount exactly 1 coin, held behind any base;
a P2AH input counts once it is authorised by P-4); otherwise `bad-vault-owner-token`. The owner token is sent on, as the
asset rules already demand.

Units: let `in` be the vault's units in the inputs and `out` in the `t` outputs. Required, else `bad-vault-units`:
`out = in + created - melted`, with created = the amount of MINT, UNMELT, REMINT and actions 1 and 2, melted = the amount
of MELT, both 0 otherwise. Other vault names in the same transaction are conserved exactly.

| op | who | conditions (reject) | effect |
|---|---|---|---|
| MINT | owner of `base!` | name not yet a vault or asset (`bad-vault-exists`), base issued (`bad-vault-base`); amount at least 1 (`bad-vault-amount`); fund and reserve 0 or more; exact burn: 500 coins to the issue address for a root base, 100 to the sub-asset issue address for a sub base (`bad-vault-burn`) | record created (section 10), total = C = amount, EF = fund, IR = reserve, start = h, settled = 0 |
| TOPUP | anyone | vault exists (`bad-vault-not-found`), C > 0 (`bad-vault-empty`), deposit at least 1 | EF += deposit |
| MELT | the holders whose units are inputs | 1 <= amount <= C; payout <= face_down(amount) (`bad-vault-payout`); if amount = C then payout = EF | EF -= payout, AQ += amount |
| UNMELT | owner | unmelt_by_vote = 0 (`bad-vault-vote-required`); 1 <= amount <= AQ (`bad-vault-amount`); deposit >= face_up(amount) (`bad-vault-deposit`) | EF += deposit, AQ -= amount |
| REMINT | owner | remintable = 1 if amount > 0 (`bad-vault-not-remintable`); deposit >= face_up(amount); total + amount <= MAX_MONEY; flags one-way (`bad-vault-flag`); units not lower (`bad-vault-units-lower`); new hash only with metadata_mutable (`bad-vault-metadata-immutable`); amount 0 must change something and has deposit 0 (`bad-vault-no-change`); exact burn: 100 coins to the reissue address if amount > 0, 1 coin if amount = 0 | EF += deposit, total += amount, flags, units, hash |
| RESERVE | anyone | vault exists; deposit at least 1 | IR += deposit |
| WITHDRAW | owner | 1 <= amount <= IR; interest is not positive (rate <= 0 and fixed <= 0) or C = 0, else `bad-vault-reserve-locked` (use a vote); outputs paying interest_script total at least amount (`bad-vault-withdraw-destination`) unless interest_script is empty | IR -= amount (released) |
| EXECUTE | owner | section 9.4 | the action |

- **VO-1** face_up and face_down use C and EF before the transaction. Over-payment stays in the fund; a holder may take
  less than face_down, the rest stays too.
- **VO-2** Deposits and payouts are coin outputs as usual; the payload output itself carries the deposit (VP-3).
- **VO-3** A vault exists from the block of its MINT on and is never deleted. When C = 0, its owner may unmelt (EF is 0,
  so at no cost) or remint, and may withdraw the reserve whatever the terms.

## 9. Holder votes

Votes use the payloads of asset voting version 1 (doc/asset-voting.md on feat/asset-voting): the proposal (`41 56 01 01
...`) and the ballot (`41 56 01 02 ...`). For a vault they become binding by the rules below; for other assets nothing
changes. A proposal or ballot that does not meet these rules is not an error: it is only not binding (VV-8).

### 9.1 What a vote can decide

| action | type | fields | needs |
|---|---|---|---|
| unmelt at face value | 1 | amount i64 | nothing (useful when unmelt_by_vote is set; without it UNMELT needs no vote) |
| remint at zero value | 2 | amount i64 | flags remintable and zero_remint_by_vote |
| new interest terms | 3 | period u32, rate i32, fixed i64, interest_script str | flag terms_by_vote |
| reserve withdrawal while interest is positive | 4 | amount i64 | (always available by vote) |

Nothing else: a vote cannot take units from holders, change the fund except as the action says, or change flags.
The owner still has to execute; holders cannot force an action (no covenant), but the owner cannot do these four
things without them.

### 9.2 Binding proposal

- **VV-1** An AV proposal is binding for vault `^N` if: it is in a block P where vault rules are active; its asset name is
  `^N` and the vault exists; it is official (an input spends `base!`, signed with ALL as AV section 3, or a P2AH input
  authorised by P-4); 2 options (bits 0-3 = 1), approval bit 0, signed-ballots bit 0; snapshot height S >= P; the AV
  heights are valid (E >= V = S + 60, E - V <= 525,600); quorum >= quorum_min and threshold >= threshold_min of the
  vault; and no other binding proposal of the vault is open (its E >= P). The document hash is the action hash (9.4).
- **VV-2** Option 0 is "yes, execute the action", option 1 "no", `ffff` abstains.
- **VV-3** The vault record keeps the open proposal: txid, P, S, E, quorum, threshold, action hash, epoch (a counter,
  one per binding proposal), the yes, no and abstain weights, and whether it was executed.

### 9.3 Snapshot and ballots

- **VV-4** Weights are holder balances of `^N` after block S, kept lazily: every node keeps each holder's balance of a
  vault asset (consensus state, not an index). The first time a holder's balance changes in a block above S during an
  epoch, the balance before the change is kept as its snapshot balance for that epoch. A holder untouched since S weighs
  its current balance. C after block S is kept the same way. So S may be any height from P on, and no history is read.
- **VV-5** An AV ballot (version 01, type 02) in a block h with S + 60 <= h <= E, naming the open binding proposal and the
  first 8 bytes of the hash of block S of this chain, counts for every holder of the transaction's inputs that is signed
  as AV section 3 requires (K and S holders) or is an authorised P2AH input (A holders), with that holder's snapshot
  weight. Weight 0 counts nothing. A later ballot of the same holder replaces the earlier one (its weight moves from the
  old choice to the new). Within a transaction each holder counts once; the first ballot output counts.
- **VV-6** Eligible supply = C after block S minus the snapshot balances of the burn addresses of section 14 of
  assets-v2-spec (and the chain's other burn addresses).
- **VV-7** Passed, in exact integers: cast = yes + no + abstain > 0; cast × 10000 >= eligible × quorum; yes > no; yes ×
  10000 >= (yes + no) × threshold.
- **VV-8** Proposals and ballots never make a transaction invalid. What isn't binding is advisory: the AV counters
  (`auditvote`) still count it with their own rules (address weights at S, signed ballots).

### 9.4 Execution

```
action hash = SHA256( 56 4c 54 01 08 || str(name) || action )      action = type u8 || its fields (9.1)
```

- **VV-9** EXECUTE in block h is valid if the payload's proposal is the vault's open or last binding proposal, h > E,
  h <= E + 525,600, not yet executed, it passed (VV-7), SHA256 of the action as above equals its document hash, the
  vault's flags still allow the action (9.1), and the owner moves `base!`. Otherwise `bad-vault-execute` (or the reason of
  the action's own rule).
- **VV-10** Action 1 is UNMELT without the vote flag check (deposit >= face_up). Action 2 creates the amount with any
  deposit (0 allowed), burns 100 coins to the reissue address, and needs total + amount <= MAX_MONEY. Action 3 is VI-4.
  Action 4 is WITHDRAW without the positive-interest check. Each executes once and exactly the amount voted.

## 10. State, undo, reorganisation

Per vault the record holds: name, flags, units, total, melted, fund, reserve, period, rate, fixed, interest_script,
start, settled, quorum_min, threshold_min, mint height and block hash, epoch, the open proposal (9.2), the C snapshot
(value, epoch). Per (vault, holder): balance, snapshot balance and its epoch, last ballot choice and its epoch. The
asset record of `^N` (getassetdata) holds total, units, reissuable (= remintable) and the metadata hash.

- **VS-1** Undo stores, per block, the complete prior vault record and holder entries it touched, in order (U-2 of
  assets-v2-spec). Disconnecting restores them exactly. Undo data is kept for every block (as feat/assets-v2 does).
- **VS-2** The registry, its undo data and its best block live in the asset database. At start a registry out of step
  with the chain state (crash, `-reindex-chainstate`, a release without vault_assets that connected blocks after
  activation) is undone to the fork and replayed, or rebuilt from the block files (as the mineable registry is).
- **VS-3** State digest lines (U-6 of assets-v2-spec), included in `getassetstatedigest`:

```
W|name|flags|units|total|melted|fund|reserve|period|rate|fixed|interest_script|start|settled|quorum_min|threshold_min|epoch|proposal|S|E|quorum|threshold|action_hash|yes|no|abstain|executed|snap_epoch|snap_c
H|name|holder|balance|snap_epoch|snap_balance|ballot_epoch|choice
```

  The record is printed as stored (not settled); holders with balance 0 and no snapshot or ballot are not printed.
- **VS-4** Required reorganisation tests (each compared by digest with a node that never reorganised): across the
  activation; over a block with each operation, a period boundary, the reserve running dry, a proposal, a ballot that
  replaces another, an execution of each action; 60 blocks deep with all of them; restart, `-reindex`,
  `-reindex-chainstate`, `-checklevel=4`.

## 11. Mempool, policy, fees

- **VL-1** Standard once active: a well-formed payload whatever `-datacarriersize` says (at most 258 bytes of script), one
  `OP_RETURN` per transaction as today.
- **VL-2** One unconfirmed vault operation per vault in the mempool (`vault-op-already-in-mempool`). Ballots and
  proposals are not operations. Deliberate: VL-3 checks an operation against the vault settled to the next block, and
  face values and the fund depend on the operations before it, so a chain of unconfirmed operations of one vault could
  not be checked (or removed after a period boundary) one by one. The reject names the pending txid (debug text, shown
  by `sendrawtransaction`);
  `getvaultinfo`/`listvaults` show it as `pending_txid`; the wallet refuses a second one with the same reason and the
  GUI disables the vault's operations while one is pending.
- **VL-3** All consensus rules for the next block apply at acceptance, with the vault settled to the next height. After
  every change of the tip the mempool checks its vault operations again against the new state and removes those that
  no longer pass (a period boundary may have lowered the face value, or the reserve may be gone), so block templates
  never contain a failing one. On a reorganisation to a tip where the next block is not active, they are removed.
- **VL-4** Payload outputs have no dust limit (they are not coins). Payout and change outputs follow the usual dust rule.
- **VL-5** The fee is VE-2's. The wallet takes the fee of MELT and WITHDRAW from the released coin when it can, so a
  holder with no other coin can still melt.

## 12. Interactions

| With | Rule |
|---|---|
| P2AH (token-controlled addresses) | `base!` held behind P2AH authorises vault operations when its input is authorised (P-4). Vault units may sit on A bases; their holder is the A script and it can vote when its input is authorised. Vault units are never keys. |
| P2SH | vault units on S bases, as any asset. S holders vote with signed inputs. |
| Restricted assets, tags, freezes | a vault name is never restricted; tags and freezes do not apply to it. |
| Mineable assets | `&^...` is not a name. A mineable asset's owner token may be the owner token of a vault base (`&A` and `^A` both use `A!`); the mineable fund holder rule is unchanged. |
| Metadata | MINT and REMINT carry the metadata hash; R updates (6.2) of a vault name are refused (VN-4). No permanent hash in version 1 (D-12). |
| Burn and remint (assets-v2 section 10) | not for vault names; MELT and REMINT are their own. |
| Messages | none of their own: the owner announces with the owner token or a channel. |
| Rewards, snapshots (`requestsnapshot`) | work on `^N` like any asset; rewards pay holders, they don't touch the fund. |
| Tolls (appendix A) | a vault name never has a toll: only root, sub, unique and restricted names do (tolls T-1), and vault names are issued by MINT, never by a `Q` or `R`. Transfers of vault units therefore pay none, even when the base asset is tolled; `updatetoll` on a vault name fails with `bad-asset-toll-none`. MINT, melts and the other operations move no tolled units (the owner token is never tolled). Evrmore's "% of face value" toll is not part of version 1. |
| Trade offers, HTLCs (asset-offers) | vault units trade and lock like any asset (key-hash offers; HTLCs hold them on a P2SH base). `decodeoffer` adds `face_value` and `melt_value` to a vault leg and warns when the coins side is below the melt value or a holder vote is open; `decodehtlc` adds `melt_value` to vault outputs. Units in an HTLC can't vote or be melted until claimed or refunded. |
| Replace-by-fee | not in these trees yet; a replacement of a vault operation would have to pass VL-2 and VL-3 like the original. |
| Reorganisations | section 10. |
| Coin supply | VE-3. |

## 13. Wallet and RPC (same names, arguments, results and errors on both chains)

| Call | Arguments | Result |
|---|---|---|
| `issuevault` | name qty fund ( options ) | txid |
| `topupvault` | name amount ( options ) | txid |
| `meltvault` | name qty ( to_address options ) | `{txid, payout}` |
| `unmeltvault` | name qty ( to_address options ) | `{txid, deposit}` |
| `remintvault` | name qty ( to_address options ) | `{txid, deposit}` |
| `fundvaultreserve` | name amount | txid |
| `withdrawvaultreserve` | name amount | txid |
| `getvaultinfo` | name | object below |
| `listvaults` | ( filter ) | array of the same |
| `getvaultsupply` | none | `{vaults, fund, reserve, escrow, height}` |
| `getvaultschedule` | name ( periods=12 ) | `{name, now, periods: [{period, height, change, fund, reserve, face_value}], reserve_empty_at}` |
| `proposevaultaction` | name action ( options ) | `{txid, action_hash, snapshot_height, end_height}` |
| `votevault` | proposal_txid choice ( options ) | txid |
| `getvaultvote` | name_or_proposal | tally object |
| `executevaultaction` | name action ( options ) | txid (the action is given again: the node keeps only its hash) |
| `vaultactionhash` | name action | hex |

- `options` of `issuevault`: `units` (0), `reserve` (0), `to_address`, `change_address`, `remintable` (true),
  `unmelt_by_vote` (false), `zero_remint_by_vote` (false), `terms_by_vote` (false), `metadata_mutable` (false),
  `ipfs_hash`, `period` (1440), `rate` (0; parts per 10^9 per period), `rate_percent` (alternative to rate, a decimal per
  period), `fixed` (0, coin per period), `interest_address`, `quorum_min` (5000), `threshold_min` (5001).
- `meltvault` options: `payout` (default face_down at the next block), `fee_from` `"payout"` (default) or `"wallet"`.
- **From a token-controlled address** (`meltvault`, `topupvault` and `votevault`): option `from_address` (a P2AH
  address the wallet watches) with `roots` (other holders' token outputs), `preimage`, `root_change`, `token_outputs`
  as in `createassetauthtx`, `fee_from` (`"address"` default; `meltvault` also `"payout"`, its default) and
  `broadcast` (true). Units, coins and change come from and go back to the address; a melt pays out to it unless
  `to_address` is given; a ballot spends the address's units back to it, or one of its coins if it has none left (it
  still weighs its snapshot balance). The wallet signs for the tokens it holds and returns `{psbt, complete,
  required_tokens, fee}` (and `payout` for a melt); the other holders sign the PSBT in turn (`walletprocesspsbt` with
  `allow_assetauth`, or the GUI's co-sign screen), then `finalizepsbt` and `sendrawtransaction`. When this wallet's
  tokens are enough it is sent at once and `txid` is added (unless `broadcast` is false). `decodepsbt` counts coin
  released from escrow as a negative fee. Proposing and executing with an owner token held at such an address are not
  offered (use the raw transaction path).
  `unmeltvault` and `remintvault` options: `deposit` (default face_up at the next block), new flags, `units`,
  `ipfs_hash`. Calls that compute amounts return them.
- `action` is an object: `{"type": "unmelt"|"zero_remint"|"terms"|"withdraw", "amount": ...}` or, for terms,
  `{"type": "terms", "period", "rate", "fixed", "interest_address"}`. `proposevaultaction` options: `snapshot_delay` (10
  blocks after the tip), `duration` (1440 blocks of voting), `quorum`, `threshold` (the vault's minima by default),
  `document` (ignored by consensus; for display).
- `getvaultinfo`: `name, base, owner_token, flags{...}, units, total, melted, circulating, fund, reserve, escrow,
  face_value (one unit, rounded down), face_value_exact {fund, circulating}, terms{period, rate, rate_percent, fixed,
  interest_address, start, settled, next_boundary}, settled_to (height), next_block{fund, reserve}, quorum_min,
  threshold_min, mint_height, mint_txid, proposal{...}|null, active`. `listvaults` filter: name prefix; `"mine": true`
  for vaults the wallet holds units or the owner token of.
- Errors: as assets-v2-spec section 13 (-8, -5, -4, -6, -26 with the consensus reason, -32600 "vault_assets is not
  active"). Read-only calls work before activation and return `active: false`.
- Decoding: `decodescript`, `decoderawtransaction`: a payload shows as `vault` with every field, and for EXECUTE the
  action and its hash.
- Qt: Manage Assets > Vaults (section 13.1 of gui-plan.md): list, details with face value and schedule, issue, melt,
  unmelt, remint, top up, reserve, proposals, ballots and execution; hidden until active.

## 14. Test vectors

`tools/vault_assets_vectors.json`, layout as assets-v2-spec section 18, groups:

| Group | Content |
|---|---|
| VNAME | vault names valid and invalid, per chain |
| VPAY | every operation encoded, and refusals (version, op, flags, trailing bytes, bounds, push form) |
| VFACE | face_down and face_up at the boundaries: 1 unit, C units, EF = MAX_MONEY, C = MAX_MONEY, products above 2^63 and 2^64 |
| VSETTLE | settlement sequences: interest, demurrage, fixed, rate + fixed, reserve running dry and refilled, C = 0, fixed points, 0 periods, many periods |
| VHASH | action hashes |
| VTALLY | vote passes or not at the quorum and threshold boundaries |

Vectors are run by the unit tests of both nodes and by the generator's own Python implementation.

## 15. Comparison with Evrmore's sketch (deviations)

| # | Evrmore's sketch (2022-07) | Here | Why |
|---|---|---|---|
| D-1 | RPCs `mintasset`, `monetizeasset`, `meltasset`, `unmeltasset`, `remintasset` | `issuevault`, `topupvault`, `meltvault`, `unmeltvault`, `remintvault` (plus reserve, schedule, votes) | `remint` is already burn+remint in assets_v2; one category name |
| D-2 | arguments: fund_address, fee_address, mint_burnfee_address, fee_amount, change_address, has_ipfs on melt/unmelt | the wallet chooses coins, fee and change; optional `options` | as every other wallet call; "fee_amount" is not a consensus field |
| D-3 | sub-vaults written `^MYNAME/^MYSUBNAME` | `^MYNAME/MYSUBNAME`, issued by `MYNAME/MYSUBNAME!` | one prefix, one grammar |
| D-4 | EF moved "from an address" into escrow, nodes track pseudo-addresses | the payload output's value is the deposit; escrow balances in the vault record; releases by VE-2 | no key, no address, no new output type; value rule changes in one place |
| D-5 | interest/demurrage "per day", paid "from/to the interest address" automatically | per `period` blocks (default 1440, a day at one block a minute); from and to a consensus-held reserve, withdrawn only to the interest address | consensus cannot spend an address's coin without a signature; with a reserve "the source runs dry" has one clear answer (VI-3) |
| D-6 | Interest_Rate and Interest_Amount as signed floats | rate in parts per 10^9 (int32), fixed in base units (int64), same sign | exact integers; mixed signs have no clear meaning |
| D-7 | Interest_Rate and Interest_Address fixed at mint | fixed at mint; changeable only by a holder vote if terms_by_vote | gives holders the say |
| D-8 | rounding: up for unmelt/remint, down for melt, last melt takes all | the same | kept |
| D-9 | unmelt/remint "if EF > 0 ... face value" | face_up with C; C = 0 means EF = 0 (I-1), so unmelt and remint cost nothing then | the same intent, without a division by zero |
| D-10 | Vault-Plus votes: a per-UTXO vote field in every transfer, permissive default, 51% | AV ballots with snapshot weights; 51% by default (threshold_min 5001), quorum_min 50% by default | no new transfer format; nobody votes "yes" by default; our existing format |
| D-11 | nothing about burns | vault units sent to a burn address stay in C | melting is the way out |
| D-12 | IPFS on every call | metadata hash on MINT and REMINT only; no permanent hash | v1 scope |
| D-13 | tolls as % of face value | not in version 1 | tolls have their own deployment |
| D-14 | `unmeltasset` with qty 0 prints AQ and EF | `getvaultinfo` | read and write apart |
| D-15 | monetize allowed at any time | refused when C = 0 | the next unmelter would get it for free |

## 16. Decisions (approved by the owner on 2026-12-04 at the defaults below)

Each one is pinned by the unit test `vault_owner_approved_defaults` and, where an RPC shows it, by `test_decisions` in
feature_vault_assets.py.

| # | Question | Approved |
|---|---|---|
| VD-1 | Deployment bit and protocol | bit 18, protocol 70032, separate from assets_v2 and requiring it |
| VD-2 | Escrow as balances (D-4) or as one escrow UTXO per vault (Drivechain-style) | balances: no contention between holders melting at once, no special UTXO |
| VD-3 | Interest source: consensus reserve (D-5) or no positive interest at all | reserve |
| VD-4 | Reserve withdrawable by the owner while interest is positive | no, only by a vote (WITHDRAW refused, action 4) |
| VD-5 | Period bounds | 60 to 525,600 blocks |
| VD-6 | Rate bound | 10% per period |
| VD-7 | Vote defaults quorum_min / threshold_min | 50% of eligible supply / 50.01% of yes+no |
| VD-8 | What votes may decide | the four actions of 9.1 |
| VD-9 | Lazy settlement (VI-1) or settlement of every vault at every boundary | lazy: same result, no per-block cost for idle vaults |
| VD-10 | MINT burn | as issuing the base type (500 / 100), remint as reissue (100), metadata-only 1 |
| VD-11 | Allow top-up when C = 0 | no (D-15) |
| VD-12 | Aliases with Evrmore's sketch names | no aliases; the names are listed in the help |
| VD-13 | Executing late | within 525,600 blocks after E |
| VD-14 | `^` and vote tokens | `^` first = vault, `^` inside = the vote form; vote tokens must keep it inside |

## 17. Risks, in plain words

**Economic**
- Face value is only as good as the fund. A vault with a big fund and few units looks valuable; anybody can see the
  fund, but traders may confuse market price with face value.
- Interest is paid from a reserve that the issuer chooses to fill. "5% per period" means nothing once the reserve is
  empty; wallets must show how many periods the reserve covers (`getvaultschedule`). The protocol does not promise more.
- Demurrage slowly moves the holders' coin to the interest address. Holders must see it before they buy.
- Remint at zero value (by vote) lowers every unit's face value: it is a cash-out for the group, decided by holders, and
  it can be abused by whoever holds most units. The quorum and threshold limit this but don't prevent it.
- Escrowed coin leaves circulation. Large vaults reduce the liquid supply; that is visible but may surprise people.
- Rounding: dust stays in funds forever when vaults die; negligible but real.

**Legal (not legal advice)**
- A token that can be redeemed for coin at a stated value, and especially one that pays interest, looks in many places
  like a deposit, a debt security, a money-market fund or an e-money instrument. Issuers may need licences, prospectuses
  or registration, and may break securities, banking or e-money law by offering them to the public.
- Paying interest to anonymous holders raises tax and anti-money-laundering questions for the issuer.
- The protocol and its developers only provide the mechanism; still, shipping "interest-bearing" in the user interface
  invites the reading that the software offers investments. Wording in Qt and docs: "vault", "face value",
  "interest set by the issuer, paid from a reserve the issuer funds", no "yield" or "earn".
- Votes are not shareholder meetings in law; a "DAO cash-out" doesn't settle anybody's legal claims.
- Build and test on regtest and devnet only; legal review before any main-net activation; the feature has its own
  deployment so that each chain can decide.

## 18. Change log

- 2026-12-04: draft 1.
- 2026-12-04: melt, top-up and votes from a token-controlled address (`from_address`, section 13), signed in turn by
  the holders of its tokens through PSBT.
- 2026-12-04: the owner approved VD-1..VD-14 at their defaults (section 16); every default is pinned in tests, the
  sketch names are in the help (VD-12). Interactions with tolls, offers and HTLCs written down (section 12) and tested in
  feature_vault_assets_interop.py on feat/vault-assets-interop (feat/vault-assets + feat/tolls + feat/asset-offers).
