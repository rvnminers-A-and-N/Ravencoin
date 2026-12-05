# Opt-in replace-by-fee (BIP 125)

Status: approved by the owner (2026-12-04): BIP 125 opt-in signalling on both chains, wallet default off
(`-walletrbf=0`), `bumpfee`, a Qt check box on Send and "Increase fee" in the transaction list. Rule A-1 below
(assets: a one-per-mempool asset operation is replaced only by the same operation) was approved as final the same day.
The default of `-mempoolreplacement` is 1 (decision R-2, in a commit of its own, for the owner to confirm): without
it replacements would not travel across the network.

Policy only: no consensus change, no deployment, nothing a block must follow. A node with replacement and a node
without it (a released 4.8.0 / 1.1.0, or `-mempoolreplacement=0`) accept the same blocks; they may hold different
mempools until the next block. The code is Bitcoin Core's from 0.12 to 0.16: the BIP 125 mempool rules (PR 6871,
Peter Todd), `-walletrbf` (PR 8601, Luke Dashjr), `bumpfee` (PR 8456, mrbandrews), `CFeeBumper` (PR 9681, Jonas
Schnelli), the Qt check box and fee bump (PRs 9592 and 9697, Jonas Schnelli), and `estimate_mode` with economical
estimates for replacements (PR 10589, Alex Morcos). Ravencoin carried all of it but switched it off ("Default RBF to
off", PR 286; "Hide RBF", 7c0440501). This branch switches it back on and adds what assets need.

## 1 Signalling and the mempool (as BIP 125)

- A transaction signals if any input has `nSequence <= 0xfffffffd`. A mempool transaction can be replaced if it
  signals itself or when an unconfirmed ancestor in the mempool signals (BIP 125's inheritance; `bip125-replaceable`
  reports the same). Bitcoin Core checked only the transaction itself (CVE-2021-31876), and so did 4.8.0 with
  `-mempoolreplacement=1`; this branch fixes that.
- The replacement pays a higher absolute fee than everything it evicts together and a higher fee rate than each
  transaction it conflicts with, plus its own relay (`-incrementalrelayfee` times its size) on top. It spends no new
  unconfirmed input. At most 100 transactions are evicted (the conflicts and their descendants).
- `-mempoolreplacement` (default **1** now; Ravencoin had 0) turns it off: such a node keeps the first transaction it
  saw.

## 2 Assets (rules of the mempool)

The mempool holds one unconfirmed transaction per asset name being issued (`Asset with this name is already in the
mempool`), per asset being reissued (`bad-tx-reissue-chaining-not-allowed`), per (qualifier, address) tag addition or
removal (`bad-txns-adding-tag-already-in-mempool`, `bad-txns-remove-tag-already-in-mempool`) and per restricted asset
being frozen or unfrozen globally (`bad-txns-global-freeze-already-in-mempool`, `...-unfreeze-...`). These are the
"slots" (`GetMempoolAssetSlots`, validation.cpp). A replacement:

- doesn't count the slots held by the transactions it evicts (its conflicts and their descendants,
  `CTxMemPool::setBeingReplaced`) against itself, so the replacement of an issue issues the name in the original's
  place, and the replacement of a reissue reissues the asset;
- **A-1 (approved):** may take such a slot only with **the same operation on the same asset, name or address**: the same name
  issued again, a reissue of the same asset, the same tag in the same direction on the same address, a global freeze by
  a global freeze. Anything else is refused with `replacement-changes-asset-operation`, which names the slot and both
  operations (for example `global $GOLD: freeze in the transaction replaced, unfreeze in the replacement`). The asset
  name carries its type (`NAME`, `NAME/SUB`, `NAME#U`, `$NAME`, `#NAME`, `~NAME`), so "same name" is "same name and
  type". Dropping the operation (a cancel: the replacement only moves coins) is allowed and frees the slot; issuing
  a different name frees the first name;
- passes every other check as a new transaction: a slot held by a transaction it does not evict is still refused,
  and refused **before** anything is evicted. (In 4.8.0 the tag and global-freeze duplicates were checked after the
  transaction had been added to the mempool; with replacement that would evict the original and then refuse the
  replacement. The check now runs with the conflict checks, and stays where it was as well.)

Asset data outputs (tags, freezes, verifier strings) and messages are outputs like any other: `bumpfee` keeps them,
and a hand-made replacement is checked like a new transaction (a restricted transfer still needs the verifier, a
frozen address stays frozen).

## 3 Wallet and RPC

- `-walletrbf` (default **0**): whether the wallet's transactions signal. Per transaction: `replaceable` (last
  argument) on `sendtoaddress`, `sendfromaddress`, `sendmany`, `transfer`, `transferfromaddress`,
  `transferfromaddresses`, `createrawtransaction`; key `replaceable` of the options of `fundrawtransaction`. The other
  wallet calls (issue, reissue, tags, freezes, messages, qualifier and restricted assets) follow `-walletrbf`.
- `gettransaction`, `listtransactions`, `listsinceblock`: `bip125-replaceable` (`yes`, `no`, `unknown`).
- `bumpfee "txid" ( options )`: replaces a wallet transaction that signals with one paying more (`confTarget`,
  `totalFee`, `replaceable`, `estimate_mode`). It lowers the **RVN change** only, and adds no inputs: asset outputs
  (asset change included), burns, asset data outputs and OP_RETURNs stay as they are. A transaction without RVN change
  is refused: `Transaction has no RVN change output to pay the higher fee from (asset outputs are never reduced)`.
  The replacement is tried against the mempool (test accept) before the wallet keeps it, so one that would be refused
  never stands in the wallet for the original.
- Fixed on the way: `sendtoaddress`, `sendmany` and `sendfromaddress` read `conf_target` and `estimate_mode` from the
  wrong positions since the RPC lost its `replaceable` argument.

## 4 Qt (feat/qt-rbf)

Send and Transfer Assets: an "Allow fee increase" check box (default from `-walletrbf`). Transaction list: "Increase
fee" in the context menu of an unconfirmed transaction of the wallet that can be replaced; it shows the old and the new
fee and asks for confirmation.

## 5 Tests

- `test/functional/feature_rbf.py` (Bitcoin Core's BIP 125 suite, fees scaled for this chain) and
  `wallet_bumpfee.py`, both back in the run;
- `feature_rbf_assets.py`: wallet signalling and argument positions, BIP 125 rules, bumps of an issue, reissue, sub and
  unique issue, transfer, message, qualifier, restricted issue and transfer, tag, address freeze, global freeze; A-1
  refusals (tag add vs remove, global freeze vs unfreeze); a held slot refused without evicting; names taken, freed and
  cancelled; no RVN change refused;
- `feature_rbf_old_peers.py`: a node that keeps the first transaction between two that replace, or a real released
  node (`RVN_OLD_RAVEND` / `EVR_OLD_EVRMORED`);
- `src/test/rbf_tests.cpp`: signalling and `IsRBFOptIn`.

## 6 Other features

The rule is the same everywhere: a feature's one-per-mempool state is a slot in `GetMempoolAssetSlots` (rule A-1), a
replacement is checked afresh against the tip like any new transaction, and `bumpfee` changes nothing but the coin
change. What each feature needs, and where it lands:

| Feature | Interaction | What replacement must do | Where |
|---|---|---|---|
| assets_v2 updates, mineable registrations, token-controlled addresses | one update per asset, one registration per name; spends co-signed by several holders | slots `asset N` = `update operation <n>` and `name N` = `mineable registration`; `bumpfee` pays from the coin change back to the token-controlled address, and refuses a spend co-signed by others | `feat/rbf-assets-v2` |
| Tolls | a replacement is checked against the tip's toll terms | `bumpfee` keeps toll outputs (they are not change); a raw replacement that drops or lowers a toll is refused (`bad-txns-toll-insufficient`) | with the tolls branch |
| Offers and HTLC swaps | an offer is a partly signed transaction; a maker's cancel is a double spend of the offered input; an HTLC refund is a double spend of the claim | decision O-1, section 8 | feat/rbf-offers |
| PSBT | the sequence numbers are in the unsigned transaction | `replaceable` option on `walletcreatefundedpsbt` and `createpsbt`; `bumpfee` refuses a transaction whose inputs are not all the wallet's | follow-up on the PSBT branch |
| Vote tokens | one registration per name, one claim per vote and holder | both become slots; their mempool lookups skip the transactions being replaced | when vote tokens merge |
| Vault assets | one operation per vault in the mempool | slot `vault ^NAME` = the operation kind; the replacement is checked at the tip | when vault assets merge |
| Post-quantum outputs | change stays on a post-quantum address | `bumpfee` only lowers the existing change output; the size estimate must know post-quantum signatures | when post-quantum outputs merge |
| Lightning swap services (RvnLight / EvrLight) | the service pays a Lightning invoice after it sees the on-chain funding transaction | funding transactions must not signal (pass `replaceable=false`, whatever `-walletrbf` says); the watcher refuses, or waits for the confirmation of, a funding transaction that signals | in the service, not in the node |
| Wallet handoff (Sisyphus wallet) | it assumed that unconfirmed transactions on these chains can't be replaced | true for 4.8.0 / 1.1.0 and for `-mempoolreplacement=0`; with this branch it must read `bip125-replaceable`, or the inputs' sequence numbers, per transaction | in the wallet, not in the node |

## 7 With assets_v2 (feat/rbf-assets-v2)

- Slots added: `asset N` holds a version 2 update as `update operation <n>` (a replacement must make the same operation;
  a version 1 reissue is a different operation), and `name N` holds a mineable registration as `mineable
  registration` (`mineable-registration-already-in-mempool` skips the transactions being replaced). Version 2 asset
  outputs (P2SH and P2AH forms) are asset outputs for `bumpfee` (`IsAnyAssetScript`).
- Token-controlled addresses: `spendassetauth`, `createassetauthtx` and `walletassetauthop` take `replaceable` in their
  options. With no wallet change, `bumpfee` pays from the coin change that goes back to the token-controlled address
  (its own script). A spend co-signed by others (P-6) is not ours alone: `bumpfee` refuses it ("inputs that don't
  belong to this wallet"); the co-signers make a new one.
- Tests: `feature_rbf_assets_v2.py` (updatemetadata bumped; a version 1 reissue may not replace an update; a spend from
  a token-controlled address bumped).

## 8 Offers and HTLCs (feat/rbf-offers, decision O-1)

The defaults live in one place, `wallet/offerwallet.h`, so they are easy to change.

| Transaction | Signals by default | Why | Override |
|---|---|---|---|
| Offer take (`takeoffer`) | no, whatever `-walletrbf` says | a take that signals can be replaced by the maker spending the offered input with a higher fee, i.e. cancelled after the taker paid | `replaceable: true`. A stuck take is sped up with CPFP on the taker's change (Qt "Speed up (CPFP)") |
| Offer whose input the maker signed with a signalling sequence (Raven Trader Pro signs sequence 0) | yes, whatever the taker sets | the maker's signature covers that sequence | taken by default with a warning in decodeoffer and takeoffer (owner item 50): if the maker replaces the pending take, the taker loses only the trade |
| HTLC claim (`claimhtlc`, swaps) | yes while more than `-htlcclaimmargin` (default 12) blocks are left before the refund opens; for time locks the margin is 12 block times of the median time | until the refund opens only the claimer can spend the contract, so signalling costs nothing | `replaceable: false` at any time; `replaceable: true` is refused inside the margin |
| Pending claim when the margin starts | replaced by the wallet with a final (non-signalling) claim paying the old fee rate + 2x the incremental relay fee | otherwise a refund could evict it by fee once the refund opens | a locked wallet can't sign: it logs, the claim keeps signalling |
| HTLC refund (`refundhtlc`) | yes | the refunder may want to bump it | `replaceable: false` |

`bumpfee` still refuses takes and claims (inputs that aren't the wallet's); CPFP always works. Tests:
`wallet_offers_rbf.py` (take doesn't signal even with `-walletrbf=1`; a maker's higher-fee cancel of a pending take is
refused, and accepted when the take opted in; a sequence-0 legacy offer is taken with a warning (wallet_offers.py test_legacy); refunds signal; claims inside the margin don't and can't; time locks;
a pending signalling claim is replaced by a final one when the margin starts; a refund built by a node that never saw
the claim can't evict it).

