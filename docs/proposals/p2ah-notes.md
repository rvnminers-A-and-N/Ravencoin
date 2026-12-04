# P2AH: notes

What P2AH is on Ravencoin, where it stands, whether Evrmore has an
equivalent, and whether porting it to Evrmore makes sense. Checked on
2026-11-29.

## Sources

- RavenProject/Ravencoin PR #1283, "Feature/p2ah asset auth", opened by
  Tylerlhess on 2026-05-31 against `develop`. Open, not merged. Head at
  the time of writing:
  `4c6d711720acf2569c4df7c90e1e69ff00a20037` (10 commits, +7023/-103).
  PR text: "Implementation of pure P2AH with only it needed for
  consensus. No need for asset P2SH like previously thought."
- Comments on #1283: the author on 2026-05-31 (a default wallet flow
  bug in chained signing, not a consensus issue); shuu-beep on
  2026-08-25 (reviewed head 68942773, found several issues, offered a
  patch). A commit by "jeongho", 5b893937c "Fix P2AH authorization,
  activation, and indexing" (2026-08-26), is in the branch, followed by
  4c6d71172 "Add typed null-data for restricted P2AH and harden hop
  funding" (2026-09-14).
- EvrmoreOrg/Evrmore PR #12, "p2ah using opcodes", opened by the same
  author on 2025-12-05 against Evrmore's `develop`. Open, not merged.
  Head `37bb121511a5d152115f0d5ca1a273ad0c258454`. PR text: "Here is the
  implementation of P2AH using op_codes instead of shoehorning it into
  assets existing code."
- Nothing on P2AH in RavenProject/rips (last push 2022-10-01; RIPs
  0001-0020 and 0100) or in the Ravencoin source at v4.8.0
  (`22549129888d02e0e08fcdb9f96f3c699167e774`).

Line references below are to PR #1283 at `4c6d711`.

## What it is

P2AH stands for **pay-to-asset-hash**. The code says so in the
deployment comment (`src/consensus/params.h`: `DEPLOYMENT_P2AH, //
Deployment of pay-to-asset-hash (P2AH)`) and in `src/script/standard.h`
line 83 (`TX_ASSET_AUTH = 12, //!< pay-to-asset-hash (P2AH): spendable
by moving committed owner assets`). The RPC category is `assetauth`.

An output locked to a P2AH address can be spent only by a transaction
that also moves the owner tokens (`NAME!`) it names. Holding the owner
token is the key; the P2AH output itself carries no signature.

- **Script.** A 25-byte scriptPubKey,
  `OP_DUP OP_HASH160 <20-byte hash> OP_EQUAL OP_NIP`
  (`CScript::IsPayToAssetAuthHash`, src/script/script.cpp line 361).
  The hash is the Hash160 of a serialized `CAssetAuthPreimage`
  (`nRequired` and a sorted, unique list of up to 15 owner asset names,
  src/assets/assettypes.h line 319, `MAX_ASSET_AUTH_NAMES` line 308): an
  m-of-n set of owner tokens. Because the base script is exactly 25
  bytes, asset transfer data can follow it at byte 25, where
  `CScript::IsAssetScript` already looks for it. So assets can sit on a
  P2AH address without touching the byte-25 rule, which is why the PR
  says asset P2SH is not needed.
- **Spending rule.** `CheckTxAssetAuthInputs` (src/assets/assets.cpp
  line 1852), called from `Consensus::CheckTxAssets`
  (src/consensus/tx_verify.cpp line 668) once the deployment is active.
  Each P2AH input's scriptSig reveals the preimage, which must hash to
  the committed value. Owner tokens that enter the transaction from
  ordinary (signature-protected) inputs are "authorization roots". A P2AH
  input is authorized when at least `nRequired` of its named owner
  tokens are roots, or are held by another P2AH input that is itself
  authorized; the code computes this as a worklist fixpoint, so chains
  (key moves `A!`, which authorizes a P2AH holding `B!`, which
  authorizes a P2AH that `B!` controls) work and cycles with no
  key-protected root fail. Asset balance rules make every owner token in
  the inputs reappear in the outputs, so "moving" a token means spending
  it and sending it on, typically back to the same place.
- **Signatures.** A new flag, `SCRIPT_VERIFY_REQUIRE_SIGHASH_ALL`
  (src/script/interpreter.h line 121), set for every transaction that
  spends a P2AH input (src/validation.cpp line 1615): all signatures in
  it must be exactly `SIGHASH_ALL`, otherwise a miner could rewrite the
  outputs of a transaction whose P2AH inputs carry no signature.
- **Addresses and indexes.** A new address type (base58 version byte 40,
  'H', on main net; 43, 'J', on testnet and regtest; src/chainparams.cpp
  lines 212, 450, 689), destination type `CAssetAuthID`, and address
  index type 3.
- **Restricted assets.** The last commit adds a typed null-data form
  (`OP_RVN_ASSET` push21(type || hash), `IsNullAssetTxDataScript` in
  src/script/script.cpp) so that a P2AH holder can be tagged and frozen.
- **RPCs** (src/rpc/assetauth.cpp): `createassetauthaddress`,
  `getassetauthinfo`, `verifyassetauth`, and in the wallet
  `addassetauthaddress`, `listassetauthutxos`, `spendassetauth`.
- **Activation.** BIP9 deployment `DEPLOYMENT_P2AH`, bit 12
  (src/chainparams.cpp lines 171, 348, 580). Main net: start Jan 1 2100,
  "effectively never", 1714 of 2016. Testnet: 2026-01-01 to 2027-01-01,
  1310 of 2016. Regtest: always available, 108 of 144.

It is a soft fork. To a node that does not know the rule, the script is
a hash lock: anyone who pushes the preimage can spend it, and the
preimage is just a list of owner asset names, which are public. New
nodes add the owner-token requirement once the deployment is active.
Before that, the PR only keeps P2AH outputs out of the mempool
(`bad-txns-assetauth-not-active`, src/consensus/tx_verify.cpp line 714);
blocks with them are not refused. Anything sent to a P2AH address before
activation is spendable by anyone who knows the names.

## Status

**Proposed, not merged, not activated.** PR #1283 is open against
`develop`, has had one outside review with fixes merged into the branch,
and has no main net schedule (start date 2100). It is not in v4.8.0 and
not in `develop` as of this writing (`develop` equals v4.8.0).

## Does Evrmore have it?

**No, not in any release.** Evrmore v1.1 (tag at
`0a7ba5aed4f322eaa54af2a11a7658ce6e4ab41b`) and Evrmore `develop`
(`88fc8c74c`) contain no P2AH or asset-authorization code. Evrmore has
assets on P2SH, active since its genesis block, so multisig and HTLC
custody of assets already works there; that covers part of what P2AH is
used for on Ravencoin.

There is an open Evrmore PR, #12, by the same author, with a different
design. From a read of its diff (not built or run here):

- new opcodes `OP_P2AH_BASE` 0xc1, `OP_P2AH_MULTISIG` 0xc2,
  `OP_P2AH_CHAIN_SIGNING` 0xc3, `OP_P2AH_RESTRICTED` 0xc4,
  `OP_P2AH_EPHEMERAL` 0xc6 (0xc5 reserved), treated as no-ops by
  `EvalScript` and used as markers in the scriptPubKey;
- new destination `CAssetID`, address prefixes 'A'/'a' on main net and
  'Z'/'z' on testnet and regtest, five new output types
  (`TX_ASSETHASH_*`), deterministic per-root-asset P2AH addresses,
  "ephemeral" assets with a 0.1 EVR burn;
- P2AH asset scripts run through the P2SH branch of `VerifyScript`;
- no new versionbits deployment in `chainparams.cpp`.

Those opcodes are invalid in every Evrmore release, so outputs using
them could not be spent by current nodes; spending them under new rules
is not a soft fork, and the diff has no activation mechanism. That PR is
a different and much larger change than Ravencoin's #1283.

## Should Evrmore get it?

Not now. Reasons:

1. **The main reason for P2AH's shape does not apply to Evrmore.** On
   Ravencoin it is built around the byte-25 rule so it can be a soft fork
   without asset-on-P2SH, which is a hard fork for Ravencoin. Evrmore
   already has assets on P2SH, so multisig and HTLC custody of assets do
   not need P2AH there.
2. **What is left is the feature itself:** funds and assets controlled
   by owning an asset's owner token, with m-of-n sets and chaining. That
   is new and useful for both chains (an asset project's treasury
   follows whoever holds `NAME!`). But it is still a proposal on
   Ravencoin, under review, with fixes landing as late as September
   2026. Porting an unmerged, unactivated design invites two diverging
   versions.
3. **If Ravencoin merges and schedules #1283**, port that version, not
   Evrmore PR #12, so both chains share one script form, one preimage
   serialization and one set of RPCs. Evrmore-specific work: pick a free
   deployment bit (Evrmore uses bit 6 for `transfer_overflow`; Ravencoin's
   #1283 uses 12); pick base58 version bytes that do not collide with
   Evrmore's (33 'E', 92 'e' on main net); check that Evrmore's
   `IsAssetScript`, which treats any script starting `OP_HASH160 <20>
   OP_EQUAL` as P2SH, classifies `OP_DUP OP_HASH160 <20> OP_EQUAL
   OP_NIP` + transfer correctly (it does on a read: byte 0 is `OP_DUP`,
   so it falls through to the byte-25 path); and decide whether the
   typed null-data form for restricted assets should apply to Evrmore's
   P2SH holders as well, since Evrmore has the same "cannot tag or freeze
   a P2SH holder" gap.
4. **Before anyone activates it anywhere**, someone should scan each
   chain for existing outputs of the exact shape `OP_DUP OP_HASH160
   <20> OP_EQUAL OP_NIP` (with or without asset data): new rules would
   apply to spending them.

## Relation to the assets-on-P2SH proposal

P2AH and assets-on-P2SH (docs/proposals/assets-on-p2sh.md) answer
different questions. P2AH gives "whoever holds owner token X may spend
this"; it does not give hash locks, timelocks or key multisig over an
asset, so it does not give atomic swaps or ordinary multisig custody.
Assets-on-P2SH gives those, matches Evrmore, and is a hard fork on
Ravencoin. They can coexist: the deployments use different bits (12 for
P2AH, 13 for P2SH assets on the `rip-assets-p2sh` branch), and the
script forms do not overlap (P2AH starts with `OP_DUP`, the P2SH asset
form with `OP_HASH160`).

One interaction to fix if both land: the `rip-assets-p2sh` branch makes
asset data after a 25-byte prefix that is not P2PKH non-standard (policy
only; see "Misattribution" in the proposal). A P2AH base script is such
a prefix, so the branch's `IsStandard` and `IsAssetScript` script-type
check would need to recognise the P2AH prefix as a third known kind.
