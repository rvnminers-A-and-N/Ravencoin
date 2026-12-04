# Asset holder votes, versions 1 and 2

Holders of an asset vote on a proposal. How much a holder's vote weighs is what
the holder had after one block, the snapshot. Everything is made of ordinary
transactions or signed messages. No consensus rule changes, and old nodes relay
and mine it.

A result is a function of the block chain (and, for signed ballots, of the list
of ballots). `contrib/assetvote/assetvote.py` computes it without any code of
the node; `src/test/data/asset_vote_vectors.json` has test vectors. Ravencoin
and Evrmore use the same formats, RPCs and vectors. What differs is the asset
marker (`rvn`, `evr`), the addresses, the burn addresses, the prefix of signed
messages, and that before `assets_v2` assets can sit on P2SH on Evrmore only
(section 3.1).

Sections 1 to 9 describe version 1. Version 2 is version 1 with token-controlled
(P2AH) addresses as holders; section 10 lists every difference.

A vote decides nothing by itself. It can't change consensus rules, freeze or
move anything; miners' version bits are a separate thing.

## 1. Payloads

A payload is the data of an output whose script is exactly `OP_RETURN` and one
minimal push (a direct push up to 75 bytes, `OP_PUSHDATA1` from 76 to 80).
Integers are little endian.

Proposal, 50 to 80 bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | `41 56` ("AV") |
| 2 | 1 | version, `01` |
| 3 | 1 | type, `01` |
| 4 | 1 | bits 0-3: options minus 1 (1 to 15); bit 4: approval; bit 5: signed ballots; bits 6-7: 0 |
| 5 | 4 | snapshot height, from 1 |
| 9 | 4 | end height, above the snapshot height, below 2^31 |
| 13 | 2 | quorum, 1/10000 of the eligible supply, up to 10000 |
| 15 | 2 | threshold, 1/10000 of the votes that did not abstain, up to 10000 |
| 17 | 32 | SHA256 of the document |
| 49 | 1-31 | asset name: a root, sub, restricted, qualifier or sub-qualifier name, or the name of a root or sub asset and `#` for all its unique assets |

Ballot, 46 bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | `41 56` |
| 2 | 1 | version, `01` |
| 3 | 1 | type, `02` |
| 4 | 32 | txid of the proposal, internal byte order |
| 36 | 8 | first 8 bytes of the hash of the snapshot block, internal byte order |
| 44 | 2 | choice |

Choice: the number of the option from 0, or `ffff` to abstain. In an approval
vote: one bit per option, or 0 to abstain.

Other versions and types are ignored. Types `03` (delegation) and `04`
(commitment to a set of signed ballots) are reserved.

A transaction makes at most one proposal, the first valid one by output number.
Its txid is the proposal's name. It is official if one of its inputs spends the
owner token of the asset (`NAME!` for `NAME`, `$NAME` and `NAME#`) and is signed
as in section 3. Everybody can make proposals; tools should show which are
official.

The document is any file. Its SHA256 is taken over its bytes as published.
Recommended is JSON with `title`, `text`, `options` (a list of labels in the
order of the numbers) and, if the vote is to lead to a payment, `actions` (see
section 7). The channel messages of the owner can point to the proposal: the
message field takes the txid.

## 2. Heights

P is the height of the block with the proposal, S the snapshot height, E the end
height. Voting opens with block V = max(P, S) + 60. Ballots count in blocks V to
E. A count is final when the chain has block E + 60. A proposal is invalid if
E < V, E - V > 525600 or |P - S| > 525600. 60 is the depth past which nodes do
not reorganise; it is part of the format and does not follow `-maxreorg`.

## 3. Holders and signatures

The holder of an output is the key hash of a P2PKH script or the script hash of
a P2SH script, with or without asset data behind it. Other scripts have no
holder. Asset data behind a P2SH script is read where section 3.1 says so.

An input counts as signed by its holder if its scriptSig is push-only and, among
its pushes and the witness items, there is at least one signature and every
signature ends in hash type `01` (ALL). A signature is an item that has the DER
shape of BIP66 with one byte behind it. So an offer signed
`SINGLE|ANYONECANPAY` can't be completed with a ballot for its maker.

A ballot transaction (not a coinbase) is the ballot of all holders with a signed
input. It need not spend the asset; any coin of the address will do, so assets
that moved since the snapshot vote too. Its first ballot output for
the proposal counts. The last ballot of a holder counts, by height, then by
position in the block.

### 3.1 Outputs made with `assets_v2`

What an output is depends on the block that made it, as for the node itself. Let
V be the height of the first block of the chain with `assets_v2` active (none
while it isn't). An output of a block at height V or more is read with
`assets_v2`; an older one never is, whatever its bytes, and whenever it is spent
or counted. V is the same for every block of a chain that has one, so a count
does not depend on when it is made.

Read with `assets_v2`:

- asset data behind a P2SH script (`a9 14 <20> 87 c0 ...`) belongs to the script
  hash, on Ravencoin too. Without it that is so on Evrmore only; on Ravencoin
  such bytes are no asset and have no holder;
- the version 2 records count, behind any script:

      <marker> 51 02 <flags> <name length> <name> <amount, 8 bytes> ...             issue (Q)
      <marker> 52 02 <operation> <flags> <name length> <name> <amount, 8 bytes> ... update (R)

  Name and amount are encoded as in the other records. The units of an issue
  and the units an update adds are the holder's of that output. A record with
  another version byte is none.

This applies to snapshots (the outputs counted), to ballots (the outputs a
ballot spends, each read as its own block made it) and to the owner token of an
official proposal. The reference counter takes V as `--assets-v2-height`.

Freezes of a restricted asset (section 4.1) have two more forms in a block with
`assets_v2`, with a type byte in front of the hash:

    c0 15 02 <20 byte script hash> <1 byte push> <name length> <name> <flag>
    c0 15 03 <20 byte hash of a token-controlled address> <1 byte push> ...

They change the state of the script-hash holder and of the token-controlled
holder. The form `c0 14` stays the key hash. In a block without `assets_v2`
these bytes are nothing.

## 4. Snapshot

The unspent asset outputs of the asset after block S, added up per holder.
Outputs made before the activation height of assets are none; outputs made with
`assets_v2` are read as section 3.1 says. The eligible
supply leaves out burn addresses, outputs without a holder and, for a restricted
asset, what was frozen after block S (section 4.1); those don't vote.
For unique assets each one weighs 1.

A node reads them from its chain state and undoes the blocks after S. It needs
no index, and the blocks after S must not be pruned. The reference counter adds
up all blocks from the first one with the asset to S instead.

`snapshot_hash` is the SHA256 of one line `address amount\n` per eligible
holder, sorted by address, the amount in 1/100000000.

### 4.1 Frozen units

Only for a restricted asset `$NAME`. A change is an output of a transaction in a
block, with data for exactly that name and flag 0 (unfreeze) or 1 (freeze):

    c0 14 <20 byte key hash> <1 byte push> <name length> <name> <flag>    one holder
    c0 50 50 <1 byte push> <name length> <name> <flag>                    everything

(the data is read from byte 23 or 4 on; bytes behind the flag are ignored, as
nodes do). The state after block S is the flag of the last change in the blocks
up to S, in chain order, and not frozen if there is none. A change in block S
itself counts; one in block S + 1 doesn't.

Frozen units are: all of them after a global freeze, otherwise those of the key
hashes frozen then. Their holders' ballots have the status `frozen`. What
happens after S changes nothing, neither an unfreeze nor a freeze. Tags and the
verifier are not looked at: a holder that lost its tag still votes.

Consensus checks each change against the state after the parent block, so it
has to differ from that, and all changes of one holder in a block are equal.
The state before a block is therefore the opposite of the changes in it. A node
starts from the freezes it keeps for validation (with or without `-assetindex`)
and goes back from the tip to S. If a change doesn't fit the state, it reports
an error and no result.

A count of a restricted asset needs one of:
- a node at the tip, with its asset databases, and the blocks and undo data
  after S; or
- all blocks from the issue of `NAME` to S (the reference counter).

## 5. Signed ballots

The signature is that of `signmessage` over the text

    AssetVote1 <proposal txid> <snapshot block hash> <address> <choice> <sequence>

with single spaces, choice and sequence in decimal, sequence below 2^32. A P2SH
holder shows a standard multisig redeem script and at least m signatures by
different keys of it; parts by different signers are joined. Signatures that fit
no needed key are passed over.

The valid ballot with the highest sequence counts. If a holder signed two
different choices with that sequence, none of the holder's ballots counts.

Nothing proves when a signed ballot was made or that a list is complete. Use
signed ballots where a collector is trusted to publish all of them, and let
voters check that theirs is there.

## 6. Count

- cast = weight of all counted ballots, abstentions included;
- quorum is met if cast > 0 and cast × 10000 >= eligible supply × quorum;
- an option passed if quorum is met, its weight is above 0 and
  weight × 10000 >= (cast − abstained) × threshold;
- the winner is the option with the most weight, none if two share it;
- the vote passed if its winner passed.

All of it in exact integers. The count as text, lines ending in `\n`:

    assetvote-tally 1
    genesis <hash of block 0>
    proposal <txid> <P> <hash of block P>
    asset <name>
    snapshot <S> <hash of block S>
    window <V> <E>
    supply <total> <eligible> <frozen>
    holders <number> <snapshot_hash>
    vote <address> <weight> <choice> <txid or sequence>     (counted ballots, sorted by address)
    option <number> <weight> passed|not-passed              (each option)
    abstain <weight>
    cast <weight> <number of ballots>
    quorum yes|no
    winner <number>|none
    result passed|not-passed

`tally_hash` is the SHA256 of the text. Two counts agree if their hashes do.

## 7. From a vote to a payment

The chain does not act on a vote. Who holds the keys of the treasury (a multisig
address, or the tokens of a P2AH vault) does:

1. The document has `actions`: for each, the treasury address, the outputs
   (address, amount) and the option that triggers it.
2. After block E + 60 each signer runs `auditvote` on an own node and compares
   the `tally_hash`.
3. If the vote passed with that option, the signers sign a transaction with
   these outputs, and with an `OP_RETURN` output with the `tally_hash`. They
   refuse any other.

The signers can still refuse or ignore a vote; that shows on the chain.

## 8. RPC

| RPC | Arguments | |
|---|---|---|
| `getvotesnapshot` | asset_name block_height (verbose) | holders after any block |
| `createvoteproposal` | asset_name document_hash options (end_height settings) | wallet |
| `getvoteproposal` | proposal (height) | |
| `listvoteproposals` | (asset_name from_height to_height) | |
| `castvote` | proposal choice (addresses height) | wallet, ballots on the chain |
| `signvoteballot` | proposal choice address (sequence height) | wallet, signed ballots |
| `createvoteballot` | proposal choice (address sequence height) | data or message for other signers |
| `verifyvoteballot` | proposal ballot (height) | |
| `tallyvote` | proposal (ballots height) | |
| `auditvote` | proposal (ballots expected_hash height) | every ballot and the text |
| `decodevotedata` | hex | |

`height` is the block of the proposal. A node without `-txindex` needs it once
all outputs of the proposal transaction are spent.

`createvoteproposal` fills in a quorum of 10% (0 turns it off), a threshold of
50% and 43200 blocks of voting. These are the wallet's suggestions; the format
has no defaults.

`castvote` makes all transactions before it sends the first, unless an address
has to be paid a coin. If a holder has a ballot that is not in a block yet, the
new one spends from it, so that it comes later whatever a miner does; if that is
not possible, it refuses.

### 8.1 The Voting page of the wallet window

The same functions, without an index. Proposals are found by reading blocks when
the user asks for it; later blocks are read as they come, and what was found is
kept in the settings. Nothing is fetched: the document is checked against a file
the user has, or opened at the IPFS gateway after a warning. A gateway finds it
only as CIDv1 `raw` of the same SHA256, that is, one raw block of up to 256 KiB.

The sequence number of a signed ballot made there is the time. A count is kept
up to date with the new blocks; "Audit" reads everything again.

## 9. Limits

- Holdings, addresses and (on the chain) votes are public. Votes can be bought,
  and a ballot proves how somebody voted.
- A custodian votes with what it holds for others. One address has one choice;
  a custodian can split by holding customers' assets at several addresses
  before the snapshot.
- Lost coins count in the eligible supply; set the quorum accordingly.
- With a snapshot in the past the proposer knows the distribution; with one in
  the future others can buy or borrow for it.
- An issuer of a restricted asset can freeze holders before the snapshot and so
  take their votes. It shows on the chain: compare `frozen_supply`.
- Tags do not affect a vote: a holder that lost its tag still votes.
- A miner can leave out ballots; voting should stay open long enough.
- A light wallet can check its own ballot, but not that a count is complete.

## 10. Version 2: token-controlled holders

A token-controlled address (P2AH, part of `assets_v2`) is spent by moving its
tokens, not with a key. Version 1 gives its outputs no holder and leaves them
out of the eligible supply. Version 2 counts them. It is version 1 with exactly
these differences:

1. The version byte of the payloads is `02`; the layouts are those of section 1.
   A version 2 proposal is one only in a block with `assets_v2` (height V or
   more, section 3.1). A ballot counts for a proposal only if it has the
   proposal's version.
2. An output made with `assets_v2` whose script is `76 a9 14 <H> 87 77`, alone or
   with asset data behind it, has the holder "token-controlled H". Its address
   is the chain's P2AH address of H. The same bytes made before V have no holder.
3. Such holders are in the snapshot and the eligible supply like the others.
4. A ballot transaction is the ballot of a token-controlled holder if it spends
   one of its outputs made with `assets_v2`. The input has no signature and none
   is looked for: a block has it only if enough of the address's tokens move in
   the same transaction, and then every signature in the transaction is ALL. The
   other inputs vote for their holders as in section 3, so the addresses that
   hold the tokens, and those that pay a fee, cast the same ballot.
5. There are no signed ballots for token-controlled holders. In a proposal with
   signed ballots they are in the eligible supply and cannot vote.
6. A proposal is official also if the owner token is spent from a
   token-controlled address.
7. The first line of the tally text is `assetvote-tally 2`.

The freeze forms of section 3.1 apply to both versions. In version 1 a frozen
token-controlled address changes nothing, as it has no holder.

New proposals are version 2 once `assets_v2` is active for the next block, in
RPC and in the wallet window; before that they are version 1, and version 2 is
refused. Version 1 stays available: the setting `"version": 1` of
`createvoteproposal`, or the unticked box in the form, for software that does
not know version 2.

RPC: `createvoteproposal` has the setting `"version"`;
`getvotesnapshot` takes the version as its fourth argument (default as for new
proposals); proposals,
snapshots and decoded data show `version`, holders show `type`. `castvote`
votes for a token-controlled address when the wallet can move enough of its
tokens: one transaction per address, built like `spendassetauth`, that spends
coin of the address (or one of its asset outputs) back to it. With co-holders:
`createvoteballot` for the data, `createassetauthtx ADDRESS {"data": "hex"}`
while the address pays the fee, and every holder signs.
