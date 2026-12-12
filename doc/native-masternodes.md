Native masternodes and ChainLocks
=================================

Raven Core can run native masternodes. Masternodes sign ChainLocks: a ChainLock is a signature by most of a
masternode signing set over one block at one height. A node that holds a valid ChainLock for a block does not
reorganize away from that block, so a chain that is locked cannot be replaced by a longer chain of more work.

This build has ChainLocks only. It has no masternode payments, no governance and no InstantSend. The payout and
voting fields of a registration are recorded for later use.

Deployment
----------

The rules are a BIP9 soft fork on version bit 21, `native_masternodes` in `getblockchaininfo`'s `bip9_softforks`.

| Network | Start | Window / threshold | Collateral | Minimum signing set |
|---|---|---|---|---|
| main | not scheduled | 2016 / 1613 | 1000 RVN (to be set with the project) | 50 |
| test | not scheduled | 2016 / 1613 | 1000 RVN (to be set with the project) | 50 |
| regtest | always active | 144 / 108 | 1000 RVN | 1 |

On regtest, `-vbparams=native_masternodes:0:999999999999` makes the deployment go through signalling instead.

Before activation, special transactions are not accepted into the mempool (`special-tx-not-active`, not a ban
reason), a special transaction mined by someone else is treated as an ordinary transaction, and ChainLocks in
coinbases are ignored.

Setting up a masternode
-----------------------

A masternode needs a reachable `ip:port` (the node's P2P port), a collateral of exactly the collateral amount in one
P2PKH output, and a BLS operator key.

1. Make an operator key on any node: `bls generate` returns `secret`, `public` and `pop`. `pop` is a proof of
   possession of the key; registration checks it, so a key cannot be registered by anyone who does not hold it.
   `bls fromsecret "secret"` gives `public` and `pop` again.
2. Register from the wallet that pays the collateral:

        protx register_fund "collateralAddress" "ip:port" "ownerAddress" "operatorPubKey" "operatorPoP" "votingAddress" operatorReward "payoutAddress"

   This makes the collateral output in the registration itself (a ProRegTx). To use a collateral output you already
   have, use `protx register_prepare` with the output, sign the returned `signMessage` with the collateral address
   (`signmessage`), and send the result with `protx register_submit "tx" "sig"`.
3. Start the masternode with the operator secret:

        ravend -masternodeblsprivkey=<secret>

   or `masternodeblsprivkey=<secret>` in `raven.conf`. Keep this key on the masternode only. The owner key and the
   collateral stay in the wallet that registered it.
4. `masternode status` shows the state: `NOT_CONFIGURED` (no key), `WAITING_FOR_PROTX` (no registration with this
   key yet), `READY`, `DROPPED` or `REVOKED`, with the list entry in `dmnState`.

Spending the collateral removes the masternode from the list. The wallet does not spend a registered collateral by
itself.

Provider transactions and RPCs
------------------------------

| RPC | Transaction | Who |
|---|---|---|
| `protx register_fund`, `register_prepare`, `register_submit` | ProRegTx (type 1) | the collateral owner |
| `protx update_service "proTxHash" "ip:port" "operatorKey" ( "operatorPayoutAddress" )` | ProUpServTx (type 2) | the operator |
| `protx update_registrar "proTxHash" "operatorPubKey" "operatorPoP" "votingAddress" "payoutAddress"` | ProUpRegTx (type 3) | the owner |
| `protx revoke "proTxHash" "operatorKey" ( reason )` | ProUpRevTx (type 4) | the operator |
| `protx sign_operator "hexstring" "operatorKey"` | signs a funded ProUpServTx or ProUpRevTx template | the operator |
| `protx list`, `protx info "proTxHash"` | | anyone |
| `masternode status`, `masternode signingset ( height )` | | anyone |
| `getbestchainlock` | | anyone |

`update_service` and `revoke` take the operator secret and sign in the node; the fee is paid by the node's wallet.
Tools that keep the operator key elsewhere build the transaction themselves: a transaction with the special version,
the payload output (below) with a zero `inputsHash` and a zero signature, funded with `fundrawtransaction`. The
operator then sets `inputsHash` (SHA256d of the input outpoints) and signs the payload's sign hash under the operator
domain; `protx sign_operator` does this step for a key it is given. The payload keeps its size, so the fee from
funding stays right. Sign the inputs last.

`update_registrar` with a new operator key takes the masternode out of the signing sets until the new operator sends
`update_service`. A revoked masternode never signs again; register a new one.

### Transaction format

This section is the reference for the format; wallets, explorers and indexers should follow it.

**Telling a special transaction apart.** A transaction is special when the low 16 bits of `nVersion` are 3 and the
high 16 bits (the type) are not 0: `type = nVersion >> 16` when `(nVersion & 0xffff) == 3`. Types: 1 ProRegTx,
2 ProUpServTx, 3 ProUpRegTx, 4 ProUpRevTx. Any other `nVersion` is an ordinary transaction, whatever its outputs.

**The payload output.** The payload is carried in one output of the transaction:

    nValue        = 0
    scriptPubKey  = OP_RETURN <push>
    push          = "MNPL" (4d 4e 50 4c) || payload

- `<push>` is exactly one data push (a direct push of 1 to 75 bytes, `OP_PUSHDATA1`, `OP_PUSHDATA2` or
  `OP_PUSHDATA4`) and it ends the script. A script with anything after the push, or whose push does not start with
  `MNPL`, is not a payload output.
- The output may be at any position in `vout`. The node's RPCs put it where the template has it, or last before the
  change.
- The payload is at most 10000 bytes (`MAX_SPECIALTX_PAYLOAD`, the bytes after `MNPL`).
- After activation a special transaction must have exactly one payload output, with value 0
  (`bad-txns-payload-missing`, `bad-txns-payload-multiple`, `bad-txns-payload-value`, `bad-txns-payload-oversize`),
  and the payload must decode as its type (`bad-protx-payload`). An `MNPL` output in an ordinary transaction is just
  an `OP_RETURN` and means nothing.
- Policy: the payload output of a special transaction is exempt from the `OP_RETURN` size and count limits; any other
  `OP_RETURN` in it is held to them.

**Serialization.** Otherwise the transaction is an ordinary one. Nothing follows `nLockTime`, the txid and the
signature hashes are the usual ones, and the payload output is part of the size the fee is paid on. So
`fundrawtransaction`, `decoderawtransaction`, `signrawtransaction` and released nodes handle special transactions
unchanged. (An earlier draft of this branch put the payload after `nLockTime`, as Dash's DIP2 does. That layout
breaks parsers of released nodes and must not be used.)

**Payloads.** The layouts are those of DIP3, with BLS12-381 keys (48 bytes) and signatures (96 bytes), in Bitcoin
serialization (little-endian integers, `CompactSize` lengths, `CService` as 16 bytes IPv6 or IPv4-mapped plus a
big-endian port):

| Type | Fields |
|---|---|
| ProRegTx | `uint16 version` (1), `uint16 type` (0), `uint16 mode` (0), `COutPoint collateral` (a null txid with index n: output n of this transaction), `CService addr`, `20 bytes keyIDOwner`, `48 bytes pubKeyOperator`, `20 bytes keyIDVoting`, `uint16 operatorReward` (1/100 percent, 0 to 10000), `script payout`, `32 bytes inputsHash`, `96 bytes operatorPoP`, `vector<byte> sig` (collateral signature, CompactSize length; empty for a collateral in this transaction) |
| ProUpServTx | `uint16 version` (1), `32 bytes proTxHash`, `CService addr`, `script operatorPayout`, `32 bytes inputsHash`, `96 bytes sig` |
| ProUpRegTx | `uint16 version` (1), `32 bytes proTxHash`, `uint16 mode`, `48 bytes pubKeyOperator`, `20 bytes keyIDVoting`, `script payout`, `32 bytes inputsHash`, `96 bytes operatorPoP`, `vector<byte> sig` (owner signature) |
| ProUpRevTx | `uint16 version` (1), `32 bytes proTxHash`, `uint16 reason`, `32 bytes inputsHash`, `96 bytes sig` |

`inputsHash` is SHA256d of the transaction's input outpoints in order. A payload's sign hash is SHA256d of the payload
serialized without its last field (`sig`); `operatorPoP` is inside the hash. A `script` is a CompactSize length and
the script bytes. Operator signatures use the domain tag
`MN-OPERATOR-V1_BLS_SIG_BLS12381G2_XMD:SHA-256_SSWU_RO_POP_`, proofs of possession the IETF PoP tag
`BLS_POP_BLS12381G2_XMD:SHA-256_SSWU_RO_POP_` over the 48-byte public key. `src/evo/providertx.h` is the code of
record for the field order.

**Coinbase ChainLock.** A coinbase may carry one ChainLock output: value 0, `OP_RETURN <push: "clsg" || CLSIG>`,
where CLSIG is `int32 height`, `32 bytes blockHash`, `32 bytes baseBlockHash`, `CompactSize n` (signing-set size, at
most 400), `(n + 7) / 8` bytes of signer bitmap (bit i of byte i/8 for member i), `96 bytes aggregate signature`. Coinbases are never special transactions.

ChainLocks
----------

- **Signing sets.** Heights are grouped in periods of 24 blocks. A period's set is chosen by the block 8 before the
  period starts: the first `min(400, list size)` valid masternodes by `SHA256(proRegTxHash || baseBlockHash)`. A set
  smaller than the network's minimum signs nothing.
- **Signing.** Every masternode in the set signs the block two below its own fully validated tip. Shares travel as
  `clsigshare` messages; any node aggregates them. More than 60% of the set makes a ChainLock (`clsig`): height, block
  hash, base block hash, a bitmap of the signers and one aggregate BLS signature.
- **Enforcement.** A node with a valid ChainLock for block B at height H connects no other block at H and marks
  competing chains as conflicting. Above H the chain still follows work. Without a ChainLock (a set below 60%, a
  partition, initial sync) the chain follows work as before.
- **Coinbase ChainLocks.** A miner includes the best ChainLock it knows in its coinbase (an `OP_RETURN "clsg"`
  output). It is checked when present, and nodes that start from disk or sync learn locks from the chain.
- **Pools (`getblocktemplate`).** Once the deployment is active the template has a `chainlock` object:
  `script` is the coinbase ChainLock output of the template's own coinbase (value 0, add it to the coinbase as it is),
  `height` and `blockhash` name the locked block. `script` is empty when no lock fits the block (the chain already
  carries the best one). The output is optional, but a coinbase carries at most one, and only a lock newer than the
  one the chain carries: a repeated, second or damaged lock makes the block invalid (`bad-cbclsig-height`,
  `bad-cbclsig-encoding`, `bad-cbclsig-sig`). A newer lock makes a new template at once, so pools that poll
  `getblocktemplate` pick it up without waiting for a new tip. The script is 173 to 224 bytes: its length
  is a CompactSize in the coinbase serialization. `test/functional/feature_gbt_chainlock.py` builds blocks from the
  template fields alone.
- **Validity first.** A ChainLock never makes a block valid. A ChainLock for a block this node finds invalid is logged
  and not enforced, and it suspends locks at that height and below until a ChainLock arrives on the chain the node
  follows (`getbestchainlock` shows the suspension). This is how a fixed release rolls back an invalid chain that the
  old release signed, as in the KE-23 recovery.
- **`-chainlocks=0`** makes a node follow work only. Like `invalidateblock` (which may override a lock and logs that
  it does), it is local to the node; no key can switch ChainLocks off for the network.

Drops and revival
-----------------

Coinbase ChainLocks record who signed. A masternode that is in the signing set of 8 locked periods in a row and signs
none of them is dropped (`droppedHeight`, `missedPeriods` in `protx info`; `masternode status` says `DROPPED`). A
dropped masternode is out of the signing sets. The operator revives it with `protx update_service` (the same or a new
address), which clears the drop. There is no other penalty and no ban in this build.

Old nodes
---------

The deployment is a soft fork. Nodes without it (Raven Core 4.8.0 and earlier) stay served:

- Upgraded nodes keep them connected and relay blocks and transactions to them. They are disconnected only for
  invalid data, as before.
- Special transactions and coinbase ChainLocks are ordinary transactions and outputs to them, so they follow the
  upgraded chain.
- They ignore `clsig` and `clsigshare` messages, so they do not enforce locks and can reorganize to a longer chain
  that upgraded nodes reject. Use an upgraded node where reorganization resistance matters.

`test/functional/feature_native_mn_old_node.py` checks this against a released binary (`OLD_NODE_BINARY=<path to
ravend 4.8.0>`): blocks with special transactions and coinbase ChainLocks before and after activation and a reorg
across the activation height, with no disconnect and no ban.
