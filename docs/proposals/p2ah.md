<pre>
  RIP: (unassigned)
  Title: Pay to asset hash (P2AH)
  Authors: Tyler Hess (Tylerlhess), Austin L.
  Status: Draft
  Type: Standards Track (Consensus, hard fork, part of assets_v2)
  Created: 2026-11-30
  License: MIT
  Implementation: branch feat/p2ah (v4.8.0, assets on P2SH, assets_v2)
</pre>

## Abstract

A P2AH output is spent by moving asset tokens, not by a signature of its
own. Its script commits to a set of owner tokens (`NAME!`) and unique assets
(`ROOT#TAG`) and a threshold m of n. A transaction that spends it must have
m of those tokens among its inputs. Whoever holds the tokens controls the
output: it is a **token-controlled address**. Selling the token sells what is
at the address, replacing an officer is a token transfer, and the address stays
the same.

## Credit

P2AH, its script, its preimage, the authority rule with chains, the rule on
hash types, the RPCs and most of the tests are by **Tyler Hess (Tylerlhess)**,
Ravencoin PR #1283 and, earlier, Evrmore PR #12. The strict decoder, the
linear authority check, the parent-block state and the address index are by
**jeongho (shuu-beep)** in #1283. Their commits carry their names in this
branch. The address computed from an asset name, an NFT as the key, and
delegation come from Evrmore PR #12.

What this version changes is listed under "Differences from #1283".

## Specification

The rules are those of the joint `assets_v2` text for Ravencoin and Evrmore
(sections 2, 3, 7, 8). In short:

### Activation

`assets_v2`, BIP9 bit 14, 1815 of 2016. Not scheduled on main net or testnet;
always started on regtest. Whether a rule applies to a block is decided from
its **parent**, for the mempool from the tip. Nothing else is read: no
latch, no name lookup.

**Address and holder records go by the height of the output.** Created before
activation, it is credited to the key hash of the same 20 bytes, for ever;
created after, to the P2AH holder. Credits and debits use the same address, and
no reindex is needed.

**Which coins the spending rule covers is fixed per chain before release**
(`Consensus::Params::fAssetAuthEarlyCoins`): all of them from activation on if
the chain has no unspent output of the form, otherwise only those created after
activation, so that old hash locks keep their meaning. Evrmore has none
(scanned 2026-11-30: yes), and neither has Ravencoin's main net (4,653,023 blocks,
scanned 2026-12-03): **on** for both main nets. Testnets aren't scanned yet: off.
Regtest can test both (`-assetauthearlycoins`).

### Output

```
A      = 76 a9 14 <H: 20> 87 77        OP_DUP OP_HASH160 <H> OP_EQUAL OP_NIP
coin   = A
asset  = A c0 push("rvn" || letter || data) 75
```

After activation an output with `c0` right after A must be exactly that form,
with data that re-encodes to the same bytes (`bad-asset-v2-envelope`). A
script that starts with A and continues otherwise is not P2AH, and neither is
A inside a redeem script or a witness script.

### Preimage and scriptSig

```
preimage  = m (1 byte) || n (1 byte) || n x ( length (1 byte) || name )
H         = RIPEMD160(SHA256(preimage))
scriptSig = the shortest push of the preimage; witness empty
```

`1 <= m <= n <= 15`; names are valid owner or unique names of at most 31
bytes, strictly ascending by byte; at most 482 bytes in all. A first byte of
`10` or more is reserved. Nothing else is accepted, because P2AH inputs are
not signed and any second encoding would let anybody change the txid.

| Reason | When |
|---|---|
| `bad-txns-assetauth-bad-scriptsig` | not one shortest push |
| `bad-txns-assetauth-witness` | witness not empty |
| `bad-txns-assetauth-bad-preimage` | preimage not valid |
| `bad-txns-assetauth-hash-mismatch` | another preimage |
| `bad-txns-assetauth-insufficient-owner-movement` | not authorised |

### Authority

`held(i)` is the owner or unique name on input i with the amount of exactly
one. Start with `held(i)` of all inputs that are not P2AH. A P2AH input with m
of its names in the set is authorised and adds its own `held`. Repeat. Every
P2AH input must be authorised in the end. Chains work in any order of inputs,
rings never start. Assets created in the transaction don't count. One token
may authorise any number of inputs. Asset conservation makes a token that is
in the inputs be in the outputs.

### Signatures

In a transaction with a P2AH input, every non-empty ECDSA signature that is
checked, on any input, ends in exactly `01` (`SIGHASH_ALL`). P2AH inputs have
no signature, so the others must fix all inputs and outputs. It also means
that a standing offer signed `SINGLE|ANYONECANPAY` that sells `NAME!` cannot
be used to empty P2AH(`NAME!`).

### Tags and freezes

```
c0 14 <20> push(data)            key hash (as today, the only form for it)
c0 15 02 <20> push(data)         script hash
c0 15 03 <20> push(data)         P2AH
```

After activation `c0 15` and `c0 21` outputs are valid only in these forms
(`bad-txns-null-data-typed`; `c0 21 04 <32>` is reserved). The checks are those
of the key hash form, with one addition: one transaction adds tags in one form
(`bad-txns-null-asset-data-typed-and-untyped-tags`), because the burn is one
output of an exact amount and the context-free check counts untyped tags only.
Before activation the bytes mean nothing, and an old output does not become a
tag later. Restricted assets may be held by P2AH and P2SH holders, and
verifiers see them by their own address.

A tag or freeze names the **token-controlled address**, not the people who hold its tokens.

### Addresses

Version byte 40 (`H...`) on main net, 43 (`J...`) on testnet and regtest (23,
`A...`, on Evrmore main net). Address index type 3.

### Mempool

Before activation: outputs of the form and typed data are refused
(`assets-v2-not-active`). After a reorganisation below the activation height
they are dropped. Transactions that spend old hash locks are treated as today.

## Differences from #1283

| #1283 | Here | Why |
|---|---|---|
| own deployment, bit 12, soft fork in part | `assets_v2`, bit 14 | restricted assets on P2AH need the hard fork |
| any script with the 25 byte prefix | the base, or base and one valid asset encoding | other scripts keep their meaning |
| spending rules for every coin of the form | by a per chain switch; holder records by height | history keeps its meaning |
| owner tokens | owner tokens and unique assets | delegation without giving the owner token away |
| any push opcode | shortest push, empty witness | txid malleability |
| typed data parsed always, types 1 to 3 | after activation, types 2 and 3 | history; one encoding per holder |
| tip state in places | the block's parent everywhere | |
| wallet's own fee change goes to the token-controlled address | change goes back to its source | |
| `hash` printed reversed | script byte order | |
| deposits not checked | self-lock, rings and unissued names refused | nobody could undo them |
| one wallet holds all tokens | `createassetauthtx`, consent in `signrawtransaction` | several holders |

Not taken from #1283: its Boost updates and the removal of the
`fAssetsIsActive` latch (useful, separate review), the `contrib/` soak
scripts, `feature_chain_accumulator.py` and
`feature_asset_rapid_transfers.py`. From Evrmore #12: markers, ephemeral
assets, locks and whitelists are left out; a unique asset serves as a
temporary key.

## User guide

```
$ raven-cli getassetauthaddress ACME              # the address of whoever holds ACME!
$ raven-cli addassetauthaddress 2 '["ACME#CEO","ACME#CFO","ACME#CTO"]'
```

**Keep the preimage** of a token-controlled address with more than one name. It is not in the
seed. It becomes public at the first spend. `listassetauthaddresses` shows all
preimages the wallet knows. The address of a single token needs no backup: the
wallet watches it as soon as it holds the token. Run `rescanblockchain` once to
see what is at the address of a token you just bought or a preimage you just
added.

Spend with your own tokens:

```
$ raven-cli spendassetauth Haddr '{"Raddr": 25}'
$ raven-cli spendassetauth Haddr '{"Raddr": {"transfer": {"GOLD": 3}}}' "" "" '{"fee_from":"wallet"}'
```

| | Goes to |
|---|---|
| token held by a key | a fresh address (`root_change`: `same`, or addresses) |
| token behind a script, or of another holder | the same script |
| token at another token-controlled address (chain) | the same address |
| `token_outputs` | where you say |
| coin and assets of the address left over | the same address (or `change_address`) |
| wallet coin left over | a wallet address, never the token-controlled address |

The fee comes from the token-controlled address, or from the wallet if the
address has no coin for it or `fee_from` says so (`"address"` or `"wallet"`;
`"vault"` is still accepted for `"address"`, deprecated).

With several holders, one of them builds the transaction and all sign the
same one:

```
$ raven-cli createassetauthtx Haddr '{"Raddr": 25}' '{"roots":{"BETA!":{"txid":"...","vout":1}}}'
$ raven-cli signrawtransaction HEX PREVTXS null ALL true     # each holder
$ raven-cli verifyassetauth HEX
$ raven-cli sendrawtransaction HEX
```

Signing a transaction that moves your token approves every input at a token-controlled address in it
that names the token. The node refuses by default and lists what would be
spent; the last argument (`allow_assetauth`) is your consent. Inputs that your
own node does not know count as possible token-controlled addresses. Older software cannot show
this: don't sign transactions of other people that move an owner or unique
token with it once P2AH is active.

A token that is itself at a token-controlled address still works:

```
$ raven-cli walletassetauthop Haddr reissue '{"asset_name":"ACME","qty":10,"to_address":"R..."}'
```
(`issue`, `issueunique`, `reissue`, `update`, `tag`, `untag`, `freeze`, `unfreeze`,
`freezeall`, `unfreezeall`, `message`)

Limits: a lost token is a lost address, so put a cold token in the set. A
delegated unique can't be taken back unless the address needs another token too.
No time locks. Names and threshold are public after the first spend, and the
address of one token can be looked up by anybody. Anyone can send to it.
The commitment has 160 bits, so a counterparty who helps to choose the names
could with about 2^80 work prepare two sets, as with multi-party P2SH.

## Compatibility

Hard fork, with `assets_v2`. A 4.8.0 node accepts P2AH coin, plain assets and
typed outputs as hash locks and data. It stops at the first block in which a
restricted asset goes to a tagged P2AH (or P2SH) holder. It shows assets on
P2AH at the `R...` address of the same 20 bytes, so explorers must upgrade
before activation. Hardware wallets see an unsigned foreign input.

Disk: the wallet gets `assetauthpre` records, which older versions ignore.
A wallet that holds owner or unique tokens gets watch-only entries once P2AH
is active.

## Tests

- `src/test/assets/p2ah_tests.cpp`: the P2AH vectors of the joint text
  (`src/test/data/p2ah_vectors.json`), coin heights, kinds of keys, sizes and
  pushes, hash types on key, multisig, P2SH, v0 and wrapped v0 inputs, the
  strict envelope, index entries.
- `src/test/assets/assetauth_tests.cpp`, `null_asset_data_tests.cpp`: from #1283.
- `test/functional/feature_p2ah.py`: see its header. With
  `P2AH_OLD_RAVEND=/path/to/v4.8.0/ravend` the third node is a real 4.8.0.
- `feature_assetauth*.py`: from #1283.

## Slices for review

| # | Slice | Size | Consensus | Needs |
|---|---|---|---|---|
| 1 | Preimage, script class, address, keystore, unit tests and vectors | small | no | - |
| 2 | `assets_v2` deployment, `GetAssetAuthHeight`, `IsAssetAuthCoin` | small | no | - |
| 3 | Address reading by context (`fAssetAuth` in `*FromScript`, coins, undo) | medium | yes | 1, 2 |
| 4 | Authority check, hash type flag, envelope | small | yes | 3 |
| 5 | Policy, mempool, reorganisation | small | no | 4 |
| 6 | Typed null data | small | yes | 3 |
| 7 | Address index type 3 | small | no | 3 |
| 8 | P2SH asset branch: third 25 byte kind, restricted assets | small | yes | 6 |
| 9 | Create, decode and verify RPCs | small | no | 4 |
| 10 | Wallet: preimages, watching, deposits, `spendassetauth` | large | no | 9 |
| 11 | Wallet: `createassetauthtx`, consent in `signrawtransaction` | medium | no | 10 |
| 12 | Wallet: `walletassetauthop` | medium | no | 10, 6 |
| 13 | GUI | large | no | 10 |
| 14 | Mineable claims and fund shares to P2AH, with the mineable branch | small | yes | 4 |
| 15 | Fuzz targets (preimage, envelope, typed data), differential run, testnet | medium | no | all |

14 and the deployment are in feat/assets-v2 ([assets-v2.md](assets-v2.md)); 13 and 15 are open.

## Open questions

1. Scan the testnets for outputs of the form; set `fAssetAuthEarlyCoins` there.
2. A reserved hash type as explicit consent instead of the wallet's question
   (question 8 to Tylerlhess).
3. Restricted assets on P2SH are lifted here with `assets_v2`, while assets on
   P2SH still have their own deployment in the branch below.
4. The joint text refuses mempool spends of base A before activation; this
   branch leaves them as they are, so that old hash locks can move.
5. LOCKED_IN for 22 windows and protocol version 70031 belong to the
   deployment slice and are not here.
