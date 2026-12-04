# Names on Ravencoin and Evrmore, phase 1 (no fork)

Status: proposal, implemented on this branch (feat/names). The same text and rules apply to Ravencoin and Evrmore.
Idea from Avian's AIP-9 (names are ordinary assets, the owner-token holder is the fallback address). Avian's code is MIT
(credit: Avian Network developers); the AIP text has no licence, so it was read for the idea and nothing of its wording or
formats is reused.

Same rules, RPCs and Qt on both chains. The only difference is the suffix: `.RVN` on Ravencoin, `.EVR` on Evrmore
(`"." + CURRENCY_UNIT`, so testnet and regtest use the same suffix as main net).

## 1. Which assets are names

| Kind | Form | Example | Asset type | Who can create it |
|---|---|---|---|---|
| name | `LABEL.RVN` | `ALICE.RVN` | root asset | anyone (root burn: 500 coins) |
| sub-name | `LABEL.RVN/PART[/PART...]` | `ALICE.RVN/PAY` | sub-asset | the holder of `LABEL.RVN!` (sub-asset burn: 100 coins) |

- **N-1** LABEL and every PART are `A-Z 0-9 _` only: no `.` inside, no `_` at either end, no `__`. The whole root is at most 30
  bytes (assets-v2-spec G-2), so LABEL is at most 26. The asset grammar allows dots in roots; names don't, so `PAY.ALICE.RVN`
  (a root anyone could issue) is **not** a name and never resolves. This closes the "looks like a sub-name of ALICE" trick.
- **N-2** Input is case-insensitive and trimmed (`alice.rvn` → `ALICE.RVN`). Display is the canonical upper-case form.
- **N-3** Any registered asset of that form is a name, also one issued before this proposal (no reserved parent, no registry).
  Existing `*.RVN` / `*.EVR` assets on main net become names the moment wallets understand them; their owner-token
  holders decide where they point. The list at height 4653395 (Ravencoin, 8 names) and 2137921 (Evrmore, 3) is in names-mainnet.md; contrib/names/list_name_assets.py makes it again.
- **N-4** No reserved parent asset. Considered (e.g. names under `NAMES/...`) and refused: it makes one holder the gatekeeper
  of all names and costs a sub-asset per name anyway. Phase 2 can add a cheaper path without a gatekeeper (section 9).
- **N-5a** (approved by the owner 2026-12-04) Registering a sub-name spends the parent's owner token (asset rules). `registername` sends it back to the address
  that held it (unless a change address is given) and, when the parent has a valid record, puts that record in the same
  transaction (C-2), so the parent keeps pointing where it did. With another change address the record ends, as on any move.
- **N-5** `registername` issues the name with 1 unit, 0 decimals, not reissuable, no IPFS field. Records don't need a reissue
  (section 3), so nothing is lost. Names issued with `issue` and other values are names too.
- **N-6** Reserved roots (G-3) stay as they are: `RVN.RVN` is a name on Ravencoin (`RVN` alone is reserved, `RVN.RVN` is
  not). The Evrmore list reserves `EVR` and friends only as whole roots too.

## 2. Resolution

A name resolves to:
1. the `address` entry of its **record**, if a record counts (section 3); else
2. the address holding the **owner token** `NAME!` (the "holder").

- **R-1** Only confirmed state counts (the UTXO set at the tip). An unconfirmed move of `NAME!` gives a warning, not a change.
- **R-2** `NAME!` is exactly one unit, so there is exactly one holder. A P2SH or token-controlled (P2AH, assets_v2) holder is
  returned as it is, with a warning that a script controls it. Its holders set the record together: `setnamerecord` with
  `{"from_address": ...}` returns the transaction with the fee paid and signed by the calling wallet and the owner-token input
  left for the co-holders (`signrawtransaction` with the returned `prevtxs`, then `sendrawtransaction`).
  This is a raw transaction rather than a PSBT because feat/assets-v2, the base of feat/names, has no PSBT (feat/psbt is a
  separate branch); a PSBT form can follow once they are merged. Tested with a 2-of-2 P2SH holder; a token-controlled (P2AH)
  holder goes the same way but has no test yet.
- **R-3** Indexes: a node resolves without any index the names whose current owner-token output (confirmed, unspent in the
  chain) is in one of its wallet's transactions: names it holds, names whose owner token an unconfirmed transaction of the
  wallet spends, and names it sold (the sale's output to the buyer). Other names need `-assetindex` (to find the
  holder); their records also need `-addressindex` (to find the owner-token output). Without it the holder is returned with
  `record_status: unknown_needs_addressindex` and a warning. No UTXO-set scan is done.
- **R-4** The record and the holder are read the same way on every node; two nodes with the same tip and the indexes give
  the same answer (functional test).
- **R-5** A reorganisation is handled by the indexes and the UTXO set: resolution follows the active chain (test: undoing a
  sale brings back the old holder and its record).

## 3. Records

A record is carried by the transaction that created the **current** owner-token output, as one OP_RETURN output:

```
OP_RETURN <push: "NMR" 0x01 entries...>          at most 80 bytes after the push opcode (relay limit 83)
entry = type (1 byte) | length (1 byte) | value
  0x01 ADDR   21 bytes: kind (0 key hash, 1 script hash, 2 token-controlled address) + 20-byte hash; an address of this chain
  0x02 XADDR  "CHAIN:address", CHAIN = 2..10 of A-Z 0-9 (BTC, SIS, LTC, ...), address printable ASCII, no spaces
  0x03 HASH   34 bytes IPFS CIDv0 multihash (12 20 ...) or 32 bytes txid: a longer record (JSON, section 3.2)
  other types: skipped and shown as unknown_entry_types (forward compatible)
```

- **C-1 (the holder rule)** A record counts only if that transaction **spent the previous `NAME!` output from the same address it
  pays the new one to** (the holder sent the owner token to itself). The node checks it with the block's undo data. So:
  - a sale ends the record at once: the buyer's output was not made by a self-move, so the buyer's name points to the buyer;
  - a seller can't attach a record to the sale, not even in a swap where the buyer pays from the receiving address in the
    same transaction (the rule looks at the input that spent `NAME!`, not at any input);
  - moving `NAME!` to another address of the same wallet also ends the record (the rule sees addresses, not wallets);
  - a reissue moves `NAME!` and so ends the record unless it carries a new one.
  This closes AIP-9's gap where the old owner's record outlives a sale.
- **C-2** One record output and owner tokens of at most one name per transaction, else ignored (`ignored_ambiguous`). Owner
  tokens of assets that are not names don't count, nor do owner tokens created in the transaction (the owner-token output of
  an issuance, script type "o"): so a sub-name's issuance can carry its parent's record (N-5a).
- **C-3** An issuance carries no record (`registername` then `setnamerecord`): an issue transaction has no `NAME!` input.
- **C-4** An empty record (`"NMR" 01` and nothing else) is valid and means "no record": the name points to the holder.
- **C-5** Bad bytes: `ignored_bad_format`. Pruned block or undo data: `unverifiable` (holder returned, warning).
- **C-6** Setting a record costs only the transaction fee: no burn, no reissue, and it works for non-reissuable names. (AIP-9 needs
  a reissue, so a non-reissuable name can never change its record; that problem doesn't exist here.)
- **C-7** Works on today's rules on both chains: an asset transfer with one OP_RETURN output is standard and valid on 4.8.0
  and 1.1.0. assets_v2 is not needed; with assets_v2 active a P2SH or P2AH holder works the same (ADDR kind 2 encodes an A address).

Test vectors: `src/test/data/names_vectors.json`, the same bytes on both chains (`{S}` stands for the suffix; address
entries are given as kind and hash160), checked by `names_tests/names_vectors`: name syntax, look-alike pairs, non-ASCII
refusals with their error text, record encode/decode, bad formats with the decode error, unknown entry types.

### 3.1 Record states (RPC `record_status`)
`none`, `valid`, `ignored_not_set_by_holder`, `ignored_ambiguous`, `ignored_bad_format`, `unverifiable`, `unknown_needs_addressindex`.

### 3.2 Longer records (HASH entry)
The node never fetches IPFS. A HASH entry points to a JSON document for wallets that want more:
`{"version": 1, "name": "ALICE.RVN", "addresses": {"RVN": "...", "BTC": "...", "SIS": "..."}, "profile": {"display": "...",
"url": "...", "avatar_ipfs": "Qm..."}}`. Wallets must show that it came from IPFS and was not checked by the node, and must
not use an address from it without the same confirmation as section 6. No inline images on chain (AIP-9 stores avatar bytes; this doesn't).

### 3.3 With assets_v2 (where active)
The asset's own metadata hash (Q/R, `updatemetadata`) is **not** a record: it describes the asset, can be set by a reissue
or update while the name is for sale, and a metadata update costs a burn. `resolvename` shows it as `ipfs_hash` only.
Phase 2 decides whether a typed record field joins the assets_v2 payload (section 9).

## 4. Expiry
None in phase 1. A name lives as long as its asset; it changes hands only with `NAME!`. Lost keys lose the name. Phase 2
can add renewals only with a fork and only for names created after it (section 9).

## 5. Transfers
- Selling or giving a name = transferring `NAME!` (`transfer NAME! 1 address`). The name asset itself (1 unit) is not needed
  to control anything; wallets send both together by default so the buyer's asset list shows the name.
- The new holder's wallet sees the name in `listnames` once the transfer has one confirmation; resolution switches at once.
- A record must be set again by the new holder (C-1).
- Swaps (PSBT offers, feat/asset-offers) work unchanged; the buyer's wallet should show that any record in the offer
  transaction will be ignored.

## 6. Sending to a name (wallets)
- **W-1** RPC: `sendtoaddress` and `transfer` accept a name; they refuse to send unless the new last argument
  `expected_address` equals the address the name resolves to at that moment. The error text names the resolved address and
  the warnings, so a console user sees it before confirming. A mismatch sends nothing.
- **W-2** Qt: the pay-to field accepts a name; under it the resolved address, where it comes from (holder or record) and the
  warnings are shown live; the send confirmation repeats "NAME → address (source)" and needs an explicit tick
  "I checked the address" before Send is enabled. The resolution is re-checked right before signing; if it changed, nothing is
  sent and the user is told.
- **W-3** The wallet stores the name with the transaction (`to` and `name` in the wallet record) and, in Qt, the name as the
  label of the address book entry, so a later look-alike can be compared with names already used.
- **W-4** Warnings a wallet must show (all from `resolvename.warnings`): look-alike names exist; the owner token moved fewer than
  60 blocks ago (#1306's recommended confirmations); an unconfirmed transaction moves the owner token; a record came with the
  owner token from another address and is ignored; the record could not be checked (index or pruning); the holder is a script or
  token-controlled address. Qt shows the look-alike warning in red with the differing characters marked.
- **W-5** Payment links (`raven:ALICE.RVN?amount=1`, `evrmore:ALICE.EVR?...`) and the QR codes made from them may carry a
  name. The wallet that opens one fills the pay-to field with the name; the look-up and the ticked confirmation are the same
  as for a typed name. Qt's Names page makes such a request ("Payment request").

## 7. Look-alikes (display and warnings)
Names are ASCII upper case, so the confusable set is small:
- **H-1** Skeleton: `0→O`, `1→I`, `L→I`, `5→S`, `2→Z`, `8→B`, `6→G`, `RN→M`, `VV→W` (left to right). Two names with the same
  skeleton are look-alikes (`ALICE.RVN` / `AL1CE.RVN`, `MONEY.RVN` / `RNONEY.RVN`).
- **H-2** `resolvename` lists registered look-alikes (`confusable_with`): every label with the same skeleton (at most 512
  lookups, then `confusables_truncated`), for the label and for the last part of a sub-name.
- **H-3** Not-a-name text that looks like one: input with Cyrillic, Greek, full-width or letter-like characters is refused with
  "N characters ... look like it; the text looks like ALICE.RVN" (e.g. Cyrillic А in `АLICE.RVN`). Qt says the same under
  the field.
- **H-4** Registration is not blocked by look-alikes in phase 1 (consensus can't, policy shouldn't): Qt warns the registrant
  that a look-alike exists; on the console `resolvename` of the free name lists them in its "not registered" error. Phase 2
  could refuse a new name whose skeleton is taken.
- **H-5** Qt also compares with the labels of the address book (names sent to before): "You sent to ALICE.RVN before; this is AL1CE.RVN".

## 8. RPCs (identical on both chains; category `names`)
| Call | Arguments | Result |
|---|---|---|
| `resolvename` | name | object: name, owner_token, address, source (`owner`/`record`), holder, holder_is_mine (with a wallet), owner_outpoint, owner_height, confirmations, pending_move, record_status, record_detail, record (if valid), reissuable, ipfs_hash (asset field), confusable_with, confusables_truncated, warnings |
| `getnamerecord` | name | name, record_status, record_detail, record_txid, record, holder |
| `encodenamerecord` | record object | script (hex), bytes |
| `decodenamerecord` | hex (script or bytes) | record object |
| `listnames` (wallet) | none | array of resolvename objects for the owner tokens the wallet holds (1 confirmation) |
| `registername` (wallet) | name, to_address, change_address | txid (string) |
| `setnamerecord` (wallet) | name, record object (`{}` clears) | txid (string) |
| `sendtoaddress` | new 8th argument `expected_address` | as before |
| `transfer` | new 8th argument `expected_address` | as before |

Record object: `{"address": "...", "xaddr": {"BTC": "..."}, "ipfs_hash": "Qm..."}` or `"txid"` instead of `ipfs_hash`;
unknown keys refused (-8). Errors: -5 not a name / not registered (with look-alikes) / refused send (text has the resolved
address); -1 needs `-assetindex`; -4 wallet doesn't hold `NAME!`; -8 bad record.
Also fixed on the way: `sendtoaddress` read `conf_target` and `estimate_mode` one argument too far (4.8.0 bug; feature-findings.md).

## 9. Phase 2 (fork, later; own deployment after assets_v2)
- A typed record field in the assets_v2 payload (or a new `N` output) with consensus enforcing C-1, so SPV and light wallets
  can trust a record without undo data; frozen together with the E-9 format work so it costs no second format.
- Look-alike refusal at consensus (skeleton uniqueness for new `*.RVN` roots), with the table frozen in the spec.
- A cheaper name issue (burn of e.g. 10 coins for `*.RVN` roots of 1 unit), since names are 1 unit and need no supply.
- Optional expiry/renewal for names created after activation only (never for existing assets).
- Reverse records (address → name) proven by a signature, so explorers can show names next to addresses.
- ElectrumX/electrs: a `blockchain.name.resolve` call fed by the same rules (feat/electrum can add it in phase 1 already,
  using the holder and record rules; it needs the owner-token output, which ElectrumX has).

## 10. Choices made, and why
- D-1 Suffix per chain (`.RVN`/`.EVR`), not a shared one; the other chain's suffix is just an ordinary asset there.
- D-2 Records live in an OP_RETURN of a self-move of `NAME!` (C-1), not in the asset's IPFS/metadata field. Reasons: no burn,
  works for non-reissuable names and on today's rules, ends with a sale automatically, the node can read it without IPFS.
- D-3 No dots in labels or parts (N-1).
- D-4 Resolution needs indexes for names the wallet doesn't hold; no UTXO scan fallback.
- D-5 Owner token moved < 60 blocks ago: warn, don't refuse.
- D-6 Look-alikes: warn (RPC, Qt), don't refuse, in phase 1.
- D-7 `expected_address` as the explicit confirmation in RPC (a new last argument), no separate "confirm" call.
- D-8 Sub-name registration carries the parent's record forward in the same transaction (N-5a, C-2); approved 2026-12-04.

## 11. Differences from AIP-9 (for the credit note)
Same idea (asset names, owner-token fallback, records for other chains). Different: record carrier and the holder rule
(AIP-9: reissue sets a record that survives a sale), no CBOR profile on chain, no avatar bytes, look-alike rules, explicit
confirmation of the resolved address in RPC and GUI, no deployment needed in phase 1 (AIP-9 uses deployment bit 12, never
active on Avian main net). RPC names follow this chain family (`resolvename` rather than `resolveavn`).
