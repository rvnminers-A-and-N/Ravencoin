<pre>
  RIP: (unassigned)
  Title: Assets on P2SH outputs
  Author: Austin L.
  Status: Draft
  Type: Standards Track (Consensus)
  Created: 2026-11-29
  License: MIT
  Implementation: Sisyphus/ravencoin, branch rip-assets-p2sh (based on v4.8.0)
</pre>

## Abstract

Allow asset outputs (transfer, issue, ownership and reissue scripts) to
be locked by a pay-to-script-hash script. The asset data follows the
23-byte P2SH script directly, as it does on Evrmore. Spending such an
output runs the redeem script, as for any P2SH output. The change is
activated with a BIP9 versionbits deployment, `p2sh_assets`, the same
way earlier asset rules were activated.

## Motivation

Today an asset can only sit behind 25 bytes of script, which in
practice means P2PKH. That rules out:

- **Atomic swaps.** An HTLC (hash lock, two keys and a timelock) does
  not fit in 25 bytes, so assets cannot be swapped trustlessly against
  RVN, BTC, EVR or each other on-chain. Swaps today need a custodian or
  an off-chain key-sharing scheme.
- **Multisig custody.** Exchanges, project treasuries and escrow
  services cannot hold assets in an m-of-n script. Every asset sits on a
  single key.
- **Anything else that needs a script:** timelocked vesting, recovery
  paths, payment channels.

Evrmore, a Ravencoin fork, has had assets on P2SH since its genesis
block. Wallets and swap software written for Evrmore work on Ravencoin
only if Ravencoin uses the same script form.

Upstream already did this work once: "Core Protocol Development Proposal
001", PR #873 (merged into `develop` in April 2021, testing tracked in
issue #990). It shipped in 4.7.0 test builds with a deployment scheduled
for 2023 on main net, but it is not in any release: the branch
`p2sh-protocol-update` holds it and `develop` was later reset to the
release line. This proposal brings that work forward to 4.8.0, fixes the
problems found while doing so, and specifies it.

## Current behaviour (v4.8.0)

References are to v4.8.0, commit
`22549129888d02e0e08fcdb9f96f3c699167e774`.

1. **Assets are recognised by position.** `CScript::IsAssetScript`
   (src/script/script.cpp line 245) returns true only if the script is
   longer than 31 bytes, byte 25 is `OP_RVN_ASSET` (line 248: "OP_RVN_ASSET
   is always in the 25 index of the script if it exists"), `rvn` follows
   at byte 27 or 28, and then one of `t`, `q`, `o`, `r`. Nothing checks
   what the first 25 bytes are.
2. **Any other output with `OP_RVN_ASSET` is invalid.** In
   `CheckTransaction` (src/consensus/tx_verify.cpp lines 527-543), for a
   transaction that is not an issuance, every output that is not an asset
   script by rule 1 but contains `OP_RVN_ASSET` anywhere other than byte 0
   is refused with `bad-txns-op-rvn-asset-not-in-right-script-location`
   (line 540). `Consensus::CheckTxAssets` repeats the check (lines
   868-889; `bad-txns-bad-asset-script` before restricted assets). Both
   run for every block transaction, so this is consensus. A P2SH script
   is 23 bytes, so the asset data starts at byte 23 and the output is
   refused.
3. **The redeem script would not run anyway.** `VerifyScript` runs the
   BIP16 step only if `scriptPubKey.IsPayToScriptHash()`
   (src/script/interpreter.cpp line 1605), which requires the script to
   be exactly 23 bytes (src/script/script.cpp line 221). `EvalScript`
   treats `OP_RVN_ASSET` as the end of the script (src/script/script.h
   line 578, interpreter.cpp line 1118), so the condition on an asset
   output is whatever comes before it.
4. **Destinations are read at fixed offsets.** `Solver`
   (src/script/standard.cpp line 77), `ExtractDestination` (line 237),
   `ParseAssetScript` (src/assets/assets.cpp lines 4442 and 4493) and so
   the asset database and the address index take bytes 3-22 of any asset
   script as a key hash (address type 1).
5. **Sigops.** `GetP2SHSigOpCount` (src/consensus/tx_verify.cpp line 131)
   counts redeem-script sigops only for 23-byte P2SH outputs.
6. **SegWit.** The witness rules are on (`nSegwitEnabled = true`,
   src/chainparams.cpp line 124), but Ravencoin has no native SegWit
   address format and the asset database is keyed by address.

### The 25-byte gap and misattribution

Because rule 1 never looks at the first 25 bytes, any 25 bytes followed
by an asset transfer form a valid, and today standard, asset output.
Nodes, wallets and explorers credit it to the key hash in bytes 3-22,
even when those 25 bytes are not P2PKH and that key cannot spend it (or
anyone can). See sisyphus-wallet docs/ravencoin-asset-scripts.md for
worked regtest examples, including an HTLC built around the transfer that
mines but can never be spent.

## Specification

### Deployment

| | |
|---|---|
| Name | `p2sh_assets` |
| Enum | `Consensus::DEPLOYMENT_P2SH_ASSETS` |
| Bit | 13 |
| Main net | start and timeout to be set (placeholders 2100-01-01 / 2101-01-01 in the branch); threshold 1714 of 2016 (85%) |
| Testnet | to be set; threshold 1310 of 2016 |
| Regtest | start 0, no timeout, 108 of 144 |

Bit 11 was used by PR #873 but is now `transfer_overflow`. Bit 12 is
used by the P2AH proposal (PR #1283), so this deployment takes 13.

All rules below apply when the deployment is `ACTIVE` for the block being
validated (for the mempool: for the next block).

### Script forms

An output script is an asset script in one of two forms:

- **P2SH form (new):** byte 0 `OP_HASH160`, byte 1 `0x14`, bytes 2-21
  the script hash, byte 22 `OP_EQUAL`, byte 23 `OP_RVN_ASSET`, then the
  usual push of `rvn` + type + data, with `rvn` at byte 25 or 26.
- **Legacy form (unchanged):** `OP_RVN_ASSET` at byte 25 and `rvn` at
  byte 27 or 28, after any 25 bytes.

The P2SH form is tried first. If it does not parse, the legacy form is
tried. The two cannot both parse for the same script (the `rvn` marker
positions contradict), so every script that v4.8.0 treats as an asset is
still an asset with the same type and data offset, and every script that
parses in the P2SH form was invalid under v4.8.0.

A legacy-form script whose first 25 bytes start `OP_HASH160 0x14 ...
OP_EQUAL` keeps its legacy meaning. Evrmore classifies that case as P2SH
(see Differences); here it is left alone so no existing output changes
meaning.

### Consensus rules

1. **Validity.** An output in the P2SH form is an asset only in a block
   after activation, and so is a coin: what a coin is depends on the
   height that created it, not on the tip. Before activation the P2SH
   form is a script like any other, exactly as for v4.8.0
   (`AssetP2SHReading`, `GetP2SHAssetsHeight`, `IsP2SHAssetsCoin`): it is
   refused in a transfer or a coinbase (v4.8.0's location rule; the
   transfer as `bad-txns-p2sh-assets-not-active`), but accepted as an
   extra output of an issue transaction, which v4.8.0 does not check for
   the place of the asset opcode. Such an old coin stays a plain script
   after activation: no asset, no P2SH evaluation
   (`SCRIPT_ASSET_P2SH_OLD_COIN`), no P2SH sigops. `CheckTransaction`
   reads without context, as before activation; `CheckTxAssets`, which
   knows the block, checks again with the P2SH form after activation.
2. **All asset operations.** Transfer, new asset, ownership token and
   reissue scripts may use the P2SH form, as on Evrmore.
3. **No restricted assets on P2SH.** An output in the P2SH form that
   carries a restricted asset (`$NAME`) is invalid
   (`bad-txns-p2sh-restricted-asset`). Qualifier tags and freezes are
   written against a 20-byte key hash (null asset data `OP_RVN_ASSET
   <20 bytes> ...`, src/script/script.cpp line 331), so a P2SH holder
   could be neither tagged nor frozen. Qualifier assets (`#TAG`) are
   allowed.
4. **Script evaluation.** For a P2SH-form output, `VerifyScript` performs
   the BIP16 step exactly as for a plain P2SH output: the scriptSig must
   be push-only, the output script (evaluated up to `OP_RVN_ASSET`, i.e.
   `OP_HASH160 <h> OP_EQUAL`) must succeed, and then the redeem script
   (the last push) is deserialized and run against the remaining stack.
   A P2SH-wrapped witness program goes through the same nested-witness
   step as for plain P2SH (it is inside the same branch of
   `VerifyScript`); no test covers that case yet.
5. **Sigops.** Redeem-script sigops of P2SH-form inputs are counted in
   `GetP2SHSigOpCount` and `CScript::GetSigOpCount(scriptSig)` like
   those of plain P2SH inputs.
6. **Destinations.** The destination of a P2SH-form output is the
   `CScriptID` (the `r...` address on main net). The asset database
   records balances, and the address index records type 2, under it.

Native P2WSH outputs are not given an asset form. There is no SegWit
address encoding on Ravencoin and the asset database keys holders by
address, so a native P2WSH holder would have no identity in the asset
database or for restricted-asset rules. P2SH-wrapped witness scripts give
the same script capabilities (untested for assets, see rule 4).

### Policy, wallet and index changes (no consensus effect)

- `Solver` returns the script type in front of the asset data:
  `TX_PUBKEYHASH`, `TX_SCRIPTHASH`, or `TX_NONSTANDARD` for any other 25
  bytes.
- `IsStandard` refuses asset outputs whose prefix is `TX_NONSTANDARD`
  ("misattribution" fix: such outputs stay valid but are not relayed).
  `AreInputsStandard` and `IsWitnessStandard` treat P2SH-form inputs like
  plain P2SH inputs.
- `ExtractDestination` keeps returning bytes 3-22 as a key hash for
  `TX_NONSTANDARD` prefixes, because the asset database (consensus) uses
  it; changing that would be a separate soft fork. The RPC output
  (`decoderawtransaction`, `getrawtransaction`) reports a new field,
  `asset_script_type` (`pubkeyhash`, `scripthash` or `nonstandard`), and
  an empty `addresses` list for `nonstandard`; the address index does not
  index them; `IsMine` returns no.
- Wallet: `IsMine` follows the redeem script for P2SH-form outputs;
  signing strips the asset data and signs as P2SH (`ProduceSignature`,
  `CombineSignatures`); `signrawtransaction` accepts a `redeemScript` for
  them.

Nodes that run `-addressindex` should reindex after upgrading, since
outputs with a nonstandard prefix are no longer indexed and older
entries would otherwise remain.

## Backwards compatibility

This is a **hard fork** for nodes that do not upgrade: v4.8.0 refuses any
block with a P2SH-form asset output
(`bad-txns-op-rvn-asset-not-in-right-script-location`). It uses BIP9
signalling the way Ravencoin has for earlier asset rule changes, some of
which also made previously refused scripts valid (for example
`transfer_script`, `DEPLOYMENT_TRANSFER_SCRIPT_SIZE`, which changed how
transfer scripts are read). Every node must upgrade before the
deployment can safely activate, and the threshold is set high (85%) for
that reason.

Before activation, upgraded nodes follow v4.8.0 exactly for every
existing script: the legacy form is unchanged and the P2SH form is a
plain script, refused or accepted where v4.8.0 refuses or accepts it.
No existing output changes its spending rules, and coins created before
activation keep them after. test/functional/feature_assets_v2_before.py
(`--deployment=p2sh_assets,assets_v2` on this branch, extended) checks this against a real
v4.8.0 node given in `RAVEND_BASE`.

The policy change (non-standard prefix) applies at once, without
activation; it only affects relay of new transactions.

### A soft-fork alternative

The byte-25 rule could also be met with a 25-byte P2SH-like prefix, for
example `OP_HASH160 <20 bytes> OP_EQUAL OP_NOP OP_NOP`, followed by the
asset data at byte 25. Old nodes already accept that output; to them it
is a hash lock that anyone who reveals the redeem script can spend, which
is how BIP16 itself was deployed. New nodes would run the redeem script
after activation. Trade-offs:

- soft fork, no forced upgrade;
- not the Evrmore form, so swap and wallet code needs a Ravencoin
  variant (on a read of Evrmore's `IsAssetScript`, Evrmore would in fact
  run the redeem script for this form too, because it marks any script
  starting `OP_HASH160 <20> OP_EQUAL` as P2SH);
- before activation such outputs are anyone-can-spend once the redeem
  script is known, so wallets must not create them early;
- old nodes and explorers credit the asset to bytes 3-22 until they
  upgrade.

The P2AH proposal (PR #1283) takes this route for a different purpose;
see docs/proposals/p2ah-notes.md. The branch implements the Evrmore form;
the choice is open.

## Differences from Evrmore

| Point | Evrmore | This proposal | Why |
|---|---|---|---|
| Script form | `OP_HASH160 <20> OP_EQUAL OP_EVR_ASSET ...` | same with `OP_RVN_ASSET` | compatibility |
| Activation | always on (`AreP2SHAssetsAllowed()` returns true) | BIP9 `p2sh_assets` | Ravencoin has existing chain and nodes |
| Prefix `OP_HASH160 <20> OP_EQUAL` + 2 bytes + asset at byte 25 | treated as P2SH (redeem script runs) | legacy form, unchanged | must not change the meaning of scripts valid under v4.8.0 |
| P2SH form whose `rvn` marker does not parse at byte 25/26 | not an asset (the byte-25 form is not tried) | byte-25 form is tried | same reason |
| Redeem-script sigops | not counted for P2SH asset inputs | counted | block sigop limit should cover them |
| Restricted assets on P2SH | allowed | refused | no way to tag or freeze a P2SH holder |
| Nonstandard 25-byte prefixes | standard, credited to bytes 3-22 | valid, non-standard, not indexed, reported with no address | misattribution |
| Mempool address-index delta for P2SH asset outputs | n/a | positive (PR #873 had the sign inverted) | bug fix |

Swap and wallet software that builds P2SH asset outputs for Evrmore
produces outputs that are valid on Ravencoin under this proposal, and
the other way round, except for restricted assets.

## Test plan

On the implementation branch:

- C++ unit tests, src/test/assets/asset_p2sh_tests.cpp: classification of
  the P2SH, P2PKH and nonstandard forms, including the ambiguous
  prefixes; `Solver`, `IsStandard`, `ExtractDestination`,
  `ParseAssetScript`; `VerifyScript` running the redeem script (right
  secret, wrong secret, wrong redeem script, non-push scriptSig); sigop
  counting; the activation gate and the restricted-asset refusal in
  `CheckTxAssets`; the location rule still refusing other forms.
- Functional test test/functional/feature_assets_p2sh.py, three nodes
  (one with main-net relay policy and the address index, one with
  regtest policy, one whose deployment never starts):
  refusal before activation; activation by signalling; the non-upgraded
  node refusing the first block with a P2SH asset; an HTLC holding an
  asset (wrong-secret claim refused, claim, early refund refused as
  non-final, refund after the locktime); a 2-of-3 multisig holding an
  asset, signed by two wallets; attribution in `decoderawtransaction`,
  `listassetbalancesbyaddress`, `getaddressbalance` and
  `getaddressutxos`; restricted assets refused; nonstandard prefix
  refused by policy, accepted by consensus, not credited by the address
  index.
- test/functional/feature_assets_p2sh_wallet.py: the PR #873 functional
  test (wallet issue to P2SH, 1-of-2 and 2-of-3 transfers, RPC console
  path, mutated signature).
- `make check` and the existing asset functional tests.

- test/functional/feature_assets_v2_before.py --deployment=p2sh_assets,assets_v2
  (extended; needs `RAVEND_BASE`, a v4.8.0 program): the P2SH form in a
  coinbase, a transfer and an issue transaction before activation, the
  same verdicts as the real v4.8.0 node, and the coins spent before and
  after activation alike.

Not done yet: a reorg back across the activation height in a functional
test, a P2SH-P2WSH asset
spend, and a main net scan for existing legacy-form outputs whose prefix
is not P2PKH.

## Reference implementation

Sisyphus/ravencoin, branch `rip-assets-p2sh`, on top of `v4.8.0`. It
starts from upstream PR #873 (friendofjeroz and co-authors) cherry-picked
onto v4.8.0, with Evrmore's implementation (github.com/EvrmoreOrg/Evrmore)
used as the reference for the script form, and then the changes listed
under "Differences from Evrmore".

## Credits

- Upstream Core Protocol Development Proposal 001, PR #873, and the
  testers on issue #990.
- Evrmore (EvrmoreOrg/Evrmore), whose P2SH asset implementation this
  follows for the script form and wallet handling.
