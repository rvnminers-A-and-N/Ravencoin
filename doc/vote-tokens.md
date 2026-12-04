# vote_tokens: consensus vote tokens `BASE^PART` for Ravencoin and Evrmore

| | |
|---|---|
| Status | Draft 1. Nothing is scheduled on main net or testnet. |
| Date | 2026-12-04 |
| Type | Hard fork (consensus), its own deployment `vote_tokens`, on top of `assets_v2` |
| Chains | Ravencoin (branch feat/vote-tokens = feat/assets-v2 + feat/asset-voting) and Evrmore (same on its combined branch) |
| Sources | Ravencoin whitepaper section 9; RIP-6 "Voting" (one line, "as outlined in roadmap"); roadmap/voting/README.md (issuevote, vote, expiring UTXOs, 43,200 blocks, exempt list, issue_percent_vote); the design notes on asset holder votes; the assets_v2 specification; doc/asset-voting.md (phase 1) |
| Vectors | src/test/data/vote_token_vectors.json (same file on both chains), written by contrib/assetvote/gen_vote_token_vectors.py |

Words as in assets-v2-spec.md 1.3 (MUST, `M`, `c0`, K/S/A, `str()`, `push()`, holder, active). Integers little-endian. Amounts in base
units (10^-8). "Same on both" means the same bytes after the marker, the same rules, reject reasons and RPC contract; section 16
lists the only differences.

## 0. Summary

The holder of `BASE!` registers a vote `BASE^PART` on a source asset (`BASE`, `$BASE`, every unique `BASE#...`, or `&BASE`) with a
snapshot height S, an end height E and 1 to 15 options. Nobody receives anything at S. Every asset coin of the source that existed
after block S is a claim right of its holder: when such a coin is spent in a block after S and up to E, its amount is credited to
its holder in the vote's rights table, whoever spends it and for whatever reason. A holder turns rights into vote tokens with any
transaction that has an input of the holder and creates more `BASE^PART` than it spends (a claim). The tokens move like any asset
(delegation by transfer) and are cast by sending them to the option's tally address, derived from the vote's name and the option
number and spendable by no one. Every node keeps the tally of each option as part of consensus state. After E no vote token can
move or be created; from E + 61 on, every block removes up to 1,000 of the expired vote token coins and rights rows, with undo.

Why claims and not a distribution: section 5.

## 1. Scope

In scope: registration, claim rights, claims, transfers, tally addresses, expiry and pruning, state, undo, mempool, RPC, wallet,
Qt, activation. Out of scope: votes weighted by the coin itself (V-5), secret ballots, votes that act on chain (a vote never
changes a rule, moves or freezes anything; P2AH councils execute, as in doc/asset-voting.md 7), vault assets as a source until their
own specification says how (section 9.5).

Phase 1 (doc/asset-voting.md, no fork) stays as it is. A proposal is phase-1 (OP_RETURN ballots or signed ballots) or
token-based (this document); wallets and Qt offer both and say which is which (section 14).

## 2. Activation

| Parameter | Ravencoin main | Evrmore main | Testnets | Regtest |
|---|---|---|---|---|
| name, bit | `vote_tokens`, **17** | same | same | same |
| window, threshold | 2016, 1815 | same | 2016, 1815 | 144, 108 |
| start | not scheduled (2100-01-01) | same | not scheduled | 0 |
| `locked_in_periods` (A-2 of assets_v2) | 22 | same | 22 | 1 |

- **VA-1** The rules of this document apply to block B if and only if `vote_tokens` is ACTIVE for B **and** `assets_v2` is ACTIVE for B,
  both computed from B's parent (assets_v2 A-4). Mempool: the same for the block after the tip.
- **VA-2** Before that, a block is valid if and only if it is valid without this document: a registration payload is an `OP_RETURN`
  without meaning, and every transfer of a `^` name fails as it fails today (no such asset). A coin from before activation never
  becomes a vote token or a claim right of a vote registered later only because of its form; rights come from section 6 only.
- **VA-3** The deployment is independent of assets_v2: it may lock in earlier, but its rules start only with both (VA-1). On main
  and test it stays LOCKED_IN for 22 periods like assets_v2 (about a month to upgrade); regtest 1. Bit 17 is free
  on both chains (Ravencoin 6-11 spent, 12-13 claimed by open proposals, 14 assets_v2; Evrmore 6 spent); 15 (pq_v2), 16 (tolls) and 18
  (vault assets) are proposed by the other drafts.
- **VA-4** No P2P version gate of its own (open decision D-10). A node without the deployment stops at the first block with a claim
  (it sees outputs of an asset that doesn't exist), not at the registration (plain data for it).

## 3. Names and sources

```
vote token  = base "^" part         base: a root or sub-asset name; part: 1*( A-Z 0-9 . _ ); 31 bytes in all (today's VOTE rule)
source      = base                  the asset itself (root or sub)
            | "$" base              its restricted asset (base is a root)
            | base "#"              every unique asset base#tag, each with weight 10^8
            | "&" base              its mineable asset (assets_v2 section 9)
authority   = base "!"              for every source
```

- **VN-1** The vote token name is valid by today's VOTE grammar (G-6 of assets_v2, unchanged), and its base is the bare name of the
  source (the source without `$`, `&` or the trailing `#`): `bad-vote-name`.
- **VN-2** The source exists as of the parent block plus earlier transactions of the block: for `base`, `$base` and `&base` an asset
  record (for `&base` a registered schedule); for `base#` the record of `base` (`bad-vote-source-not-found`). A source of another form
  (qualifier, channel, owner, unique, vote, `^` vault): `bad-vote-source`.
- **VN-3** The vote token name was never used: no asset record exists for it and no registration earlier in the block
  (`bad-vote-already-exists`). Names are not reused after expiry; the record stays.
- **VN-4** Vote tokens are never keys of P2AH (P-10), never mineable, never reissued, updated, reminted or tagged: `r`, `R`, `q`, `Q` and
  typed or untyped tag data for a `^` name are refused (`bad-vote-update`; existing reasons where they already refuse).
- **VN-5** `^NAME` (leading caret, Evrmore's announced vault assets) does not match the vote grammar (a base must come first), so the two
  name spaces cannot collide.

## 4. Registration

One output `OP_RETURN push(payload)`, value 0. Magic `56544b4e` ("VTKN"), the same bytes on both chains.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `56 54 4b 4e` |
| 4 | 1 | version `01` |
| 5 | 1 | flags: bit 0 document hash present; bit 1 phase-1 proposal link present; bits 2-7 zero |
| 6 | 1 | options n, 1 to 15 |
| 7 | 1 | units of the vote token, 0 to 8 |
| 8 | 4 | ratio numerator, 1 to 2^32 - 1 |
| 12 | 4 | ratio denominator, 1 to 2^32 - 1 |
| 16 | 4 | snapshot height S; 0 means "the block that contains the registration" |
| 20 | 4 | end height E, 1 to 2^31 - 1 |
| 24 | 2 | quorum, 1/10000 of the eligible votes, 0 to 10000 (read by the tally, not enforced) |
| 26 | 2 | threshold, 1/10000 of the votes cast, 0 to 10000 (same) |
| 28 | 1 + k | `str(vote token name)` |
| . | 1 + m | `str(source)` |
| . | 34 | if flag bit 0: document hash field `12 20 <32>` (CIDv0 digest) or `54 20 <32>` (txid), as assets_v2 H-1 for legacy letters |
| . | 32 | if flag bit 1: txid of a phase-1 proposal (internal byte order) |

Size: 30 + k + m (+ 34) (+ 32); at most 30 + 31 + 31 + 34 + 32 = 158 bytes. The push is minimal (`4c` + one byte above 75).

Example (vote `ACME^BOARD` on `ACME`, 3 options, units 0, 1:1, S = 0, E = 50000, quorum 10%, threshold 50%, no hash):

```
6a 2c 56544b4e 01 00 03 00 01000000 01000000 00000000 50c30000 e803 8813 0a 41434d455e424f415244 04 41434d45
```

- **VR-1** A transaction (not a coinbase) with an output whose script is `OP_RETURN` followed by a push that starts with the magic is a
  registration attempt. Once active it must be exactly the canonical script of a payload that decodes and re-encodes to the same bytes
  (`bad-vote-payload`), the only attempt in the transaction (`bad-vote-multiple-registrations`), of value 0 (`bad-vote-payload-value`),
  and the transaction issues, reissues, updates, remints or registers nothing else (`bad-vote-combined-with-issuance`).
- **VR-2** Field ranges as in the table: `bad-vote-payload`. n from 1 to 15; units 0 to 8 (`bad-vote-units`); numerator and
  denominator not 0 (`bad-vote-ratio`).
- **VR-3** Heights, with P the height of the block: S' = (S = 0 ? P : S); P <= S' <= P + 525,600 and S' + 60 <= E <= S' + 525,600
  (`bad-vote-heights`). The record stores S'.
- **VR-4** Names: VN-1 to VN-3.
- **VR-5** Authority: an input spends `base!` (amount 10^8) and an output carries `base!` (`bad-vote-missing-owner-token`,
  `bad-vote-owner-token-not-sent-on`). The owner token may be held on K, S or A; P2AH rules apply as for any spend.
- **VR-6** Burn: one output pays exactly 100 coins (D-3) to the vote token burn address (section 13) on a K base
  (`bad-vote-burn`). Other outputs to it don't count.
- **VR-7** Open votes: a vote is open in block h if E >= h. At most 4 votes (D-4) on the same source may be open in block P, the new
  one included, counting registrations earlier in the block (`bad-vote-too-many-open`). This bounds the work per spent coin (6.3).
- **VR-8** Ratio bound: for `base`, `$base` and `&base`, the source's total (for `&base` its scheduled total) times the numerator, divided
  by the denominator, is at most `MAX_MONEY` (`bad-vote-ratio`). Claims are bounded again (VC-6).
- **VR-9** Effect: an asset record `BASE^PART` (total 0, the payload's units, not reissuable, the document hash as its IPFS/txid hash,
  record version 1) and a vote record (section 8). The owner token's output is not tracked: authority is only needed to register.
- **VR-10** Phase-1 link: recorded and shown. The node does not check that the proposal exists or passed (D-13); `auditvote` does.

## 5. Distribution: claims, and why

Three ways were compared:

| | A. one output per holder at S (whitepaper, roadmap) | B. rights table written at S | **C. claims by spending (chosen)** |
|---|---|---|---|
| Work in one block | one output per holder (100,000 holders: ~9.5 MB, several blocks' worth); issuer pays | one row per holder, all at S, under `cs_main` | per spent source coin, at most 4 rows (VR-7); bounded by the block |
| Needs a per-holder balance in consensus | yes, at S | yes, at S | no: the coin's own height says it existed at S |
| UTXO growth | every holder, wanted or not (spam) | none until claims | only holders who claim, and they pay |
| Exactness | exact | exact | exact (6.4) |
| Reorg at S | distribution forks | table forks | rights come per block with undo |
| Old node sees | nothing usable | nothing | stops at the first claim |

A and B need every node to know every holder's balance at S. Nodes don't: per-address balances exist only with `-assetindex`, which
consensus can't require, and computing them is the quadratic snapshot that phase 1 avoided. C needs only what validation has: each
spent coin's script, asset and creation height (`Coin.nHeight`, also in the undo data). A coin created at height <= S and spent at
h > S was unspent after block S, so it belongs to the snapshot; spending it can happen only once.

## 6. Claim rights

### 6.1 Holder

The holder of a coin is its base script (assets_v2 S-9): K (25 bytes), S (23) or A (25), the same for coins with and without asset
data. A coin of any other form has no holder: it neither earns nor proves rights. Burn addresses are K holders whose keys nobody has,
so their rights are never claimed (no exempt list is needed, W-6).

### 6.2 Credit

- **VC-1** For every input of a non-coinbase transaction in block h, with spent coin c of asset N, amount a and holder H, and for every
  vote v whose source matches N (`N = source`, or source `base#` and N is a unique `base#...`): if S_v < h <= E_v and c.nHeight <= S_v,
  then `rights[v][H].credited += a`. Inputs are taken in transaction order, then input order. It does not matter who signs the spend,
  why the coin moves, or where its asset goes.
- **VC-2** Coins that carry the source but have no holder (6.1) earn nothing. Coins created by the registration's own block count if
  that block is at or before S.

### 6.3 Work bound

Per spent asset coin at most 4 vote lookups and 4 row updates (VR-7). A block can spend at most a few thousand asset coins, so the
added work per block is bounded by its size, not by the number of holders.

### 6.4 Exactness

For a holder H, the vote tokens H can ever claim are `floor((sum of the source amounts H held after block S) x num / den)`, rounded down
to the vote token's units: coins spent in (S, E] are credited when spent, coins still unspent are credited when the claim spends them,
coins spent after E no longer matter (claims closed). Units moved to another holder after S stay with the first holder's rights;
the receiver's coin is newer than S and earns nothing. So nothing is counted twice and nothing is lost before E.

## 7. Claims, transfers, casting

### 7.1 Minting

For each vote token name V touched by a transaction in block h: `minted(V) = sum of V in outputs - sum of V in inputs`.

- **VC-3** minted < 0 is the existing conservation failure (`bad-tx-inputs-outputs-mismatch`). minted = 0 is a plain transfer.
- **VC-4** minted > 0 is a claim. Allowed only if S < h <= E (`bad-vote-claim-window`). The authorised holders are the holders of the
  transaction's inputs (any coin, with or without asset data), distinct, in order of their first input. Credits of VC-1 for this
  transaction are applied first, so spending a snapshot coin and claiming its rights is one transaction.
- **VC-5** Taken in that order, each authorised holder H contributes `min(available(H), remaining)` where
  `available(H) = floor_units(rights[v][H].credited x num / den) - rights[v][H].claimed`, computed in 128 bits, `floor_units` rounding
  down to a multiple of 10^(8 - units). Their `claimed` grows by the contribution. If the authorised holders can't cover the whole
  minted amount: `bad-vote-claim-exceeds-rights`. The minted amount must be a multiple of 10^(8 - units) (`bad-vote-claim-amount`).
- **VC-6** The vote's total minted stays at most `MAX_MONEY` (`bad-vote-mint-overflow`).
- **VC-7** Restricted source: a holder that is frozen for `$base` (its own freeze, or the global freeze) as of the parent block plus
  earlier transactions contributes 0 (D-7). The claim fails only if the others can't cover it.
- **VC-8** Signatures: in a transaction that has an output carrying a vote token (claim, transfer or cast), every checked non-empty
  ECDSA signature on every input ends in `01` (SIGHASH_ALL); the same script flag as P-6 of assets_v2 (D-8). Otherwise a standing
  `SINGLE|ANYONECANPAY` offer of a snapshot coin could be completed with a claim that hands its maker's rights to the taker.

### 7.2 Transfers and delegation

- **VT-1** Vote tokens are `t` outputs (legacy envelope on K, strict envelope on S and A) like any asset, with the optional message and
  expiry fields. Transfer is delegation: whoever holds them may cast them, split them or pass them on, until E.
- **VT-2** In a block h > E no input may spend a vote token of that vote and no output may carry it (`bad-vote-expired`).
- **VT-3** A coinbase never carries a vote token (assets_v2 C-12).

### 7.3 Tally addresses and casting

```
tally(V, i) = K( RIPEMD160(SHA256( "VOTETALLY" || str(V) || u8(i) )) )      i = 0 .. n-1
```

- **VT-4** Casting is a transfer of V to `tally(V, i)`. The tally of option i is the sum of V sent to that script in blocks <= E.
  Every node keeps it (section 8). Nobody has a key whose hash is a SHA256/RIPEMD160 image of a text, so tallies only grow and a
  cast vote is final. A claim may pay a tally address directly (claim and vote in one transaction).
- **VT-5** Partial votes: any amount, to several options, in any number of transactions. Tokens never cast count as "not voted".
- **VT-6** The same 20 bytes on both chains; the addresses differ only by the version byte.

### 7.4 Expiry and pruning

- **VT-7** From block E + 61 on (D-6), each block removes vote token coins of expired votes from the UTXO set: votes in byte order of
  their names, coins in outpoint order (txid in internal byte order, then index), then the vote's rights rows in byte order of the
  holder script, at most 1,000 entries per block over all votes. The removal is part of the block's effect: the block's vote undo
  holds every removed coin and row, and disconnecting the block puts them back.
- **VT-8** A removed coin is spent by nothing (it was unspendable since E + 1). The vote record (with its tallies) stays forever.
- **VT-9** Bound: a vote's coins are at most the outputs its claims and transfers created, all paid by fees; they live at most until
  E + 61 + ceil(entries / 1000). Rights rows: at most one per holder that spent a snapshot coin or claimed.

## 8. State

Per vote (the vote record):

```
name, source, version, flags, options n, units, num, den, S, E, quorum, threshold, document hash, link,
P (registration height), registration block hash, registration txid,
minted (vote token supply), claimed_rights (sum of claimed), credited (sum of credited),
tally[0..n-1], live coins (count), pruned (bool)
```

Rights rows `(V, holder script) -> (credited, claimed)`. Live coin index `(V, outpoint) -> coin` for VT-7. Open votes by source.

- **VS-1** Undo per block: the complete prior record of every vote touched, the prior value (or absence) of every rights row touched,
  every live coin index entry added or removed, and every coin removed by VT-7. Undo never infers a prior value from the block.
- **VS-2** The state after a block is a function of the chain up to it: reorganisation, restart, `-reindex`, `-reindex-chainstate`
  and a crash between the writes (detected at start, repaired by undo and replay from block and undo files) give the same state.
- **VS-3** `getassetstatedigest` (U-6) adds, once a vote exists:

```
U|name|source|S|E|units|num|den|options|quorum|threshold|hash|link|P|minted|credited|claimed|tally0,tally1,...|coins|pruned
X|name|holder hex|credited|claimed
```

- **VS-4** Invariant (checked by the tests at every block): minted = sum of live vote coins of V + sum of pruned ones; sum of tallies
  <= minted; claimed <= floor(credited x num / den).

## 9. Interactions

### 9.1 Restricted assets
Source `$base`: rights by holder as 6. Freezes as VC-7 (state at the claim, not at S: deviation from phase-1 V-4, D-7). Verifier
and tags are not looked at, as in phase 1. The vote tokens themselves are not restricted: no verifier, no freezes (D-7).

### 9.2 P2SH and P2AH holders
A P2SH holder claims by spending any coin of its script (redeem script and signatures, all SIGHASH_ALL). A P2AH holder claims by a
P2AH input, which needs its tokens moved (P-4); P-6 already demands ALL signatures. Vote tokens may sit on K, S or A bases.

### 9.3 Mineable source
Claims of `&base` in coinbases are coins of their block's height (C-13): they count if created at or before S. Immature coins can't
be spent before maturity; they can still be claimed later in the window.

### 9.4 Burn and remint (assets_v2 section 10)
Coins at the burn-mint holder can't be spent, so their rights are never claimed. Units reminted after S are new coins: no rights.
Vote tokens are never counted by R-1 and never reminted.

### 9.5 Vault assets (`^NAME`, Evrmore's announcement; vault-assets-spec.md when written)
Reserved: a source starting with `^` is refused until the vault deployment defines it. The intended form is source `^base` with
authority `base!` and token `base^part`; the per-coin credit rule works for any asset whose coins have a holder and a height.

### 9.6 Phase 1
Independent. A phase-1 proposal may lead to a vote token (link field) or the other way round; neither checks the other.

## 10. Fees and policy

- **VP-1** Registration: 100 coins burned (D-3) plus the normal fee. Claims, transfers, casts: normal fees; vote token outputs have no
  dust limit (like other asset outputs, value 0).
- **VP-2** Standard: a well-formed registration whatever `-datacarriersize` says (up to 158 bytes of payload, 161 of script), one
  `OP_RETURN` per transaction.
- **VP-3** Not active for the next block: registrations and any `^` output are refused (`vote-tokens-not-active`, non-standard).
- **VP-4** One unconfirmed registration per name (`vote-registration-already-in-mempool`). One unconfirmed claim per (vote, holder)
  (`vote-claim-already-in-mempool`), so that two claims can't both be accepted against the same rights.
- **VP-6** A claim is checked against the tip's state after its unconfirmed ancestors in the mempool, parents first, as a block
  has to take them. A claim may therefore use a credit that an unconfirmed parent gives: for example, a claim of `ACME^A` spends the
  snapshot coin back to the holder, and a claim of `ACME^B` spends the returned coin; both wait in one mempool and fit in one block.
  `claimvotetokens` builds such chains itself. It sees the rights after the whole mempool. For a holder whose claim of the same vote
  is already waiting, it says so and names that transaction ("Nothing to claim now: a claim of ... is waiting in the mempool (txid):
  one unconfirmed claim per vote and holder"). The rest can be claimed once that claim confirms. A holder that has already claimed
  everything (confirmed or not) gets "Nothing to claim: ... or all claimed".
- **VP-5** A transaction that moves or mints a vote token whose E is below the next block's height is refused
  (`vote-token-expired`) and removed from the mempool when the tip passes E (also after a reorganisation).

## 11. Rule index

Per transaction, in block order, after the existing asset checks: VR-1 to VR-10 (registration, against the state before plus earlier
transactions), VC-1 (credits), VC-3 to VC-7 (claims), VT-2 (expiry), VC-8 (in the script checks). End of block: VT-7 (pruning,
against the state before the block). All failures are `REJECT_INVALID`, DoS 100.

## 12. RPC (same names, arguments, results and errors on both chains)

| Call | Arguments | Result |
|---|---|---|
| `issuevotetoken` | source part options ( end_height settings{snapshot_height=0, document_hash, ratio="1:1", units=source's, quorum=1000, threshold=5000, proposal_txid, change_address, broadcast=true} ) | `txid name tally_addresses` (the form of phase 1's createvoteproposal) |
| `votetokenregistrationscript` | the same as issuevotetoken | `name payload script burn_address cost authority tally_addresses registration` |
| `getvotetoken` | vote_name | the record: source, heights, window state, ratio, units, options with tally addresses, minted, credited, claimed, coins, pruned, link |
| `listvotetokens` | ( source include_expired=true ) | array of the same |
| `getvotetokentally` | vote_name ( with_snapshot=false ) | per option: address, amount, share; minted, cast, not_cast; final (tip >= E + 60); with_snapshot: eligible from the phase-1 snapshot code, quorum met, passed; winner; tally text and `tally_hash` |
| `getvotetokenrights` | vote_name address | credited, claimed, available now; `unspent_snapshot` (the address's coins created at or before S, from the chain state) and `claimable` |
| `claimvotetokens` | vote_name ( to_address amount addresses options ) | `txid minted`: spends the wallet's snapshot coins (sending them back to the same holder), mints all available rights (or `amount`), to `to_address` or a new wallet address. With `options.from_address` (a token-controlled address): `psbt complete required_tokens fee minted (txid)` |
| `castvotetoken` | vote_name option ( amount claim=true options ) | `txid minted tally_address`: sends held vote tokens (and, with claim, newly claimed ones in the same transaction) to tally(V, option) |
| `listvotetokenbalances` | ( vote_name ) | the wallet's vote tokens per vote with rights and window state |

Delegation is the existing `transfer`/`transferfromaddress`. Errors: -8 parameter, -5 unknown vote/address, -6 funds, -4 wallet,
-26 the node's own check with the consensus reason, -32600 before activation ("vote_tokens is not active"). Read-only calls work
before activation and say `"active": false`. `decodescript`/`decoderawtransaction` show `vote_token_registration` for the payload.
`getassetdata BASE^PART`: amount = minted, plus `vote_token: true`.

## 13. Addresses

Vote token burn addresses (assets_v2 AD-4, text padded with X):

| Network | Address | hash160 |
|---|---|---|
| Ravencoin main | `RXissueVoteTokenXXXXXXXXXXXXU53xFL` | f62e63b94b02feb2635afeece03cb28c8bab6bae |
| Evrmore main | `EXissueVoteTokenXXXXXXXXXXXXVythgd` | 9fce23b6021f71867187575665eb3387c45bce30 |
| Testnet, regtest (both) | `n1issueVoteTokenXXXXXXXXXXXXXYLbuR` | dda3d217af6ceb15df086bf36bb9f757a6864a52 |

`IsBurnAddress` includes them. Tally addresses: VT-4, shown with the chain's K version byte.

## 14. Wallet and Qt

- Wallet: claims spend the wallet's snapshot coins back to the same script; vote token coins of an expired vote are never selected and
  are shown as expired; casting asks for the option and amount; delegation is a transfer with a warning that it can't be taken back.
- A token-controlled address (P2AH) as holder: `claimvotetokens` and `castvotetoken` take `options` `{from_address, roots, preimage,
  root_change, token_outputs, fee_from=address|wallet, broadcast}`. The transaction is a spend of the address (as `createassetauthtx`
  builds it): a claim sends the address's snapshot coins back to it (or spends one of its coins, for credited rights only); a cast
  moves its tokens to the tally address; with claim, both in one transaction. It is checked against the vote token rules of the next
  block and returned as a PSBT signed for this wallet's tokens; the other holders sign in turn (`walletprocesspsbt` with
  `allow_assetauth`), then `finalizepsbt` and `sendrawtransaction`. If this wallet's tokens are enough it is sent at once. Without
  `from_address` the wallet leaves such addresses alone and says so (feature_vote_tokens_p2ah.py).
- Qt (extends the voting page of feat/qt-voting): "New proposal" asks for the kind: **Ballots (no fork)**, phase 1, or **Vote tokens
  (consensus)**, with a short explanation of each (ballots: free to start, weight from the snapshot, votes can be changed; tokens: the
  owner pays 100 coins, holders claim tokens and may pass them on, a cast vote is final, the node counts). Proposal list shows both kinds
  with a "Kind" column; a token vote's page shows rights, claim, cast (option, amount), delegate (transfer), tally per option with the
  addresses, the window and expiry. Hidden until `vote_tokens` is active.

## 15. Deviations from the whitepaper and the roadmap

| # | Whitepaper / roadmap | Here | Why |
|---|---|---|---|
| W-1 | "automatically issuing a VOTE token to every holder", "distribute them 1:1" | holders claim; nothing is sent unasked | section 5: unbounded work, spam, UTXO bloat, per-holder balances that consensus lacks |
| W-2 | "an exact number of VOTE tokens" | exactly the claimed amount exists; rights show the rest | same; unclaimed votes never occupy the UTXO set |
| W-3 | ballot JSON lists tally addresses, maybe vanity burn addresses | tally addresses derived from name and option | provably unspendable, so a cast vote is final and the node can count |
| W-4 | same qty and units as the base token | ratio and units in the payload; wallet default 1:1 and the source's units | flexibility; default equals the roadmap |
| W-5 | `issue_percent_vote` (100 tokens, percentages) | no such mode; the tally gives shares | percentages fall out of the count without rounding remainders |
| W-6 | exempt address list, burned at once | none | burn addresses can't claim anyway; a list would be issuer power over holders (V-8) |
| W-7 | expired UTXOs "can be expired and removed", audited at removal | unspendable after E, removed from E + 61 by consensus, 1,000 per block, with undo; VS-4 is the audit | bounded work, reorg safe |
| W-8 | `issuevote BASETOKEN NAME ipfs_hash lastblocktovote [exempt]`, `vote VOTETOKEN address [qty]` | `issuevotetoken`, `castvotetoken`, `claimvotetokens` | phase 1 already uses `castvote`; claims are new |
| W-9 | lastblocktovote default 43,200 blocks from now | E: wallet default S + 43,200; no format default | as phase 1 V-6 |
| W-10 | vote description by messaging | document hash in the payload; wallets may also send a channel message | consensus needs nothing from messages |
| W-11 | only the base token | also `$base`, all uniques `base#`, `&base` | DAOs, shareholders and collections |
| W-12 | RIP-6 "Active", height TBD | own deployment, not scheduled | |

## 16. Per-chain differences (complete list)

Marker and opcode name (assets_v2 16), address version bytes and burn addresses (13), Evrmore's always-active older asset rules. The
payload, tally hash text, reject reasons, RPCs and vectors are identical.

## 17. Open decisions (recommended default in bold)

| # | Question | Default |
|---|---|---|
| D-1 | Distribution: per-holder outputs, rights table at S, or claims | **claims (section 5)** |
| D-2 | Snapshot in the past (S < P) | **no; S = 0 means the registration's block** (with S < P a holder who moved in (S, P) would lose rights) |
| D-3 | Registration burn | **100 coins**, own burn address |
| D-4 | Open votes per source | **4** |
| D-5 | Window | **S + 60 <= E <= S + 525,600; S <= P + 525,600**; wallet default E = S + 43,200 |
| D-6 | Pruning | **from E + 61, 1,000 entries per block, consensus with undo** |
| D-7 | Restricted source | **freeze state at the claim; vote tokens unrestricted** |
| D-8 | Signature rule | **SIGHASH_ALL everywhere in a transaction with a vote token output** |
| D-9 | Tally addresses | **derived, K form, `VOTETALLY` preimage** |
| D-10 | P2P version gate | **none** (old nodes fork off at the first claim; assets_v2's 70031 gate already separates pre-assets_v2 nodes) |
| D-11 | Options | **1 to 15** |
| D-12 | Quorum/threshold | **in the payload, read by the tally RPC only** |
| D-13 | Issue by a passed phase-1 proposal | **owner token always required; proposal txid recorded, not checked** (consensus can't count phase 1 cheaply; a P2AH council holding `base!` executes a passed proposal) |
| D-14 | Unique-set weight | **10^8 per unique (one vote unit at 1:1)** |
| D-15 | Vault source | **reserved until the vault spec** |
| D-16 | Qualifier source | **no** (no owner token) |
| D-17 | Wallet auto-claim before sending a source asset | **no**; rights are credited on any spend anyway |

## 18. Risks of vote tokens and the answers

| Risk | Answer here |
|---|---|
| A token can be sold, with the vote (4, 7) | Yes, by design (delegation). Limits: a cast vote can't be resold (tally addresses unspendable); VC-8 rules out trustless `SINGLE\|ANYONECANPAY` offers for vote tokens; issuers who want no market use phase 1 |
| "and after the vote was cast for the seller's holding" | A holding earns once: the snapshot coin is spent by the credit; buyers' coins are newer than S |
| Issuer pays an output per holder, ~95 bytes x holders, everyone stores it, spam to all holders (4) | No outputs at S. Only claimers create outputs and pay for them; removed after E (VT-7, VT-9) |
| Expiry needs a new UTXO rule (4) | Yes: VT-2 and VT-7, own deployment, bounded per block, with undo; tested over reorgs, restart, reindex, checklevel 4 |
| Gives nothing that phase 2 lacks except transfer as delegation (4) | Also a tally that every node computes the same (no chain pass per count), readable by light wallets as address balances, and the whitepaper's model. Chosen deliberately |
| Changing a vote impossible once sent (4) | Kept: final by design; holders may wait until near E |
| Reorg at S: distribution would fork (4) | Nothing happens at S; rights come per block with undo (VS-1) |
| Restricted: token must be restricted too; frozen can't vote (4) | Frozen holders can't claim (VC-7); tokens unrestricted (D-7), so delegation may leave the tagged set: stated in the wallet |
| Light wallet: balance of the option addresses only (4) | That is now the full answer: the tallies are those balances, and `getvotetokentally` gives the node's consensus numbers |
| Review cost large: mass issue, expiry, pruning (4) | No mass issue. Expiry and pruning are small, separate rules; separate deployment so assets_v2 does not wait |
| Borrowed or bought for the snapshot (7) | S >= P is needed for exactness; default S = P (same block), so borrowing needs the registration in advance; S in the future is the issuer's choice and shows on chain |
| Coin weight is plutocracy; exchanges vote customers' holdings (7) | Unchanged; an exchange can now pass tokens to customers (best case of the table in 4) |
| Miners can censor ballots (7) | Claims and casts are ordinary transactions; long windows (default 43,200) |
| Issuer freezes holders before S (7, V-4) | Freezes at claim time; any freeze shows on chain; `getvotetokentally with_snapshot` shows the frozen supply at S |
| Lost coins count against the quorum (4) | Same as phase 1: quorum against eligible supply at S; set it accordingly |
| Public, provable, buyable (7) | Same; nothing private in either phase |
| Any holder could propose and look official (V-2) | Only `base!` registers, so every token vote is official; community proposals stay phase 1 |

## 19. Test plan (both chains)

Unit: payload encode/decode with vectors (valid, each invalid reason), tally address derivation, VC-5 arithmetic (ratio, units,
128-bit), credit rule truth table, pruning order. Functional (`feature_vote_tokens.py`): before activation (payload is data, `^`
refused, an old node agrees); registration rules one by one; credits on spend; claims by K, S and A holders; frozen holder; delegation;
casting; partial votes; tally against a recount from blocks; expiry; pruning over many blocks; reorganisations across S, claims, E and
pruning blocks, compared by state digest with a node that never reorganised; restart; `-reindex`; `-reindex-chainstate`;
`-checklevel=4`; a crash between writes; a real v4.8.0 / v1.1.0 node that follows until the first claim. Qt: offscreen tests of the
kind choice and the token page; real-window screenshots under screenshots/vote-tokens/.

## 20. Known limits of the implementation

- The address index (`-addressindex`) follows the pruning: a pruned coin leaves `getaddressutxos`, and the history gets a
  spending entry at the pruning block (the coin's own outpoint, after the block's last transaction), so `getaddressbalance`
  drops to 0; disconnecting the block puts both back. The wallet marks expired tokens; `listmyassets` leaves them out.
- An asset coin from before assets_v2 on the base `OP_DUP OP_HASH160 <20> OP_EQUAL OP_NIP` is credited to the key hash of the
  same 20 bytes (VoteTokenHolder), as ExtractDestination and the asset database read it. The address index files it there too
  (type 1, P2PKH): `getaddressbalance`/`getaddressutxos` of that address show it, with its spend and the undo
  (feature_vote_tokens_oldshape.py). After assets_v2 the base is a token-controlled address (type 3).
- The wallet's `claimvotetokens` signs with every holder it controls; a holder that only has credited rights (its snapshot coin
  spent, no coin left) first gets 0.01 coin from the wallet, in a separate transaction, so it has an input to sign with.
- The Qt page shows the activation box (BIP9 state of vote_tokens, plus assets_v2) instead of the votes until both are active.
