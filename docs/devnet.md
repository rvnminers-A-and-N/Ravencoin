# The development network (`-devnet`)

Devnet is a fourth network beside main, testnet and regtest. It has the rules of
the main network with every deployment active, and is mined with SHA256d, so
that a laptop, a CI job or a cheap SHA256 miner can make blocks without a GPU
and without a DAG.

| Network | Proof of work | Use |
|---|---|---|
| main | X16R, X16RV2, KAWPOW | |
| testnet | the same | pools, miners, activation of new rules |
| regtest | X16R, X16RV2 | one machine, blocks on demand |
| **devnet** | **SHA256d, the whole chain** | wallets, exchanges, asset software, many machines |

It takes the place of the idea of
[#1259](https://github.com/RavenProject/Ravencoin/pull/1259), which put SHA256
on testnet with an option per node, from a time on. Nodes with different
settings then see different hashes, and even header sizes, for the same block.
On devnet there is **no option for the algorithm and no time from which it
applies**: it is a constant of the network (`Consensus::Params::powAlgo`), as it
is on the testnet of Evrmore. Main, testnet and regtest are as they were.

## Use

    ravend -devnet
    raven-cli -devnet getblockchaininfo        # "chain": "devnet"
    raven-cli -devnet generatetoaddress 1 <address>
    raven-qt -devnet                            # own settings and icon colour, "[devnet]" in the title
    raven-tx -devnet ...

or `devnet=1` in `raven.conf`. `-devnet` together with `-testnet` or `-regtest`
is an error. Settings under a `[devnet]` header (at the end of the file), or
written as `devnet.name=value`, are used on devnet only and come before those
outside it; the command line comes before both. (The other networks have no
such sections; `doc/raven-conf.md` says they do.)

There are no seeds. The first node stands alone; others get `addnode=<host>`.

## Parameters

| | Value | Reason |
|---|---|---|
| Name in RPC, `-getinfo`, BIP70 | `devnet` | `testnet` in `getinfo` stays false |
| Message start | `52 56 4e 44` ("RVND") | refused by every other network, which closes the connection |
| P2P / RPC port | 28767 / 28766 | main + 20000; not used on either chain, below the ephemeral ports of Linux |
| Data directory | `devnet1` | the number goes up with a reset |
| Genesis block | `0000ce592b3f3c7fd11e100890a824d62a78fff03e667b1b1c6ad78b28497f76` | |
| Merkle root | `07ebe051caac225398eb4586ee1758a718c580900ca8e5244e34984f40054a27` | own coinbase text, output `OP_RETURN` |
| Genesis time, nonce, bits | 1795996800 (2026-11-30 00:00 UTC), 47941, `1f00ffff` | |
| Key address | 90, "d" | |
| Script address | 125, "s" | |
| Private key (WIF) | 226, "a" (compressed) or "8" | |
| Extended public key | `04080135`, "rdub" | |
| Extended private key | `0407fcf9`, "rdrv" | |
| BIP44 coin type | 1 | SLIP-44 has one for all test networks |
| Burn addresses | `dX...` | the names of the main network with the prefix of devnet |
| Subsidy, halving, burn amounts, 60 s blocks, maturity, reorganization limit | main network | software sees what it will see there |
| Non-standard transactions | off, `-acceptnonstdtxn` allows them | as testnet |
| Tip age that counts as synced | 30 days (others 24 h), `-maxtipage` | see "After a rest" |
| Checkpoints, minimum work, assumed-valid block, DNS seeds, fixed seeds | none | a devnet may be reset |

The unit test `devnet_tests` holds a table of the identifiers of all networks of
Ravencoin and Evrmore, and fails if one of a devnet is used twice. Evrmore's
devnet has its own (`EVRD`, 28820/28819, "v", "w", "b", `edub`, `edrv`).

## Proof of work

A block has the 80 byte header of Bitcoin (version, previous block, merkle root,
time, bits, 32 bit nonce). Its hash, which is both its id and its proof of work,
is SHA256d of these 80 bytes, for the genesis block and all others. The KAWPOW
fields (height, 64 bit nonce, mix hash) are not part of the header, not hashed,
not sent and not stored.

`CBlockHeader` does not know the chain parameters, so `SelectParams` copies the
algorithm to one global, next to the existing `nKAWPOWActivationTime`.
`IsKAWPOWBlockTime()` is now the only place that decides whether a header is a
KAWPOW header; block serialization, the block index on disk, validation, DGW,
`generatetoaddress` and `getblocktemplate` all ask it. Making the devnet
parameters without selecting them (the help text does) changes nothing.

The version of a block is at least `0x30000000`, as on main with assets active.

## Difficulty

The retarget is DarkGravityWave v3, the code of the main network, over 24 blocks
(the window of the original) instead of 180. The lowest difficulty, which the
first 24 blocks have, is 65536 hashes: a fraction of a second on one core. One
core of 1 MH/s settles at about 1000 times that.

DGW alone does not recover when the hash rate leaves: the target is the one of
the tip however long nobody finds a block. (The rule of testnet for blocks of
lowest difficulty is not reached with DGW either: it is tied to
`fPowNoRetargeting`.) So devnet adds one rule, `nPowEasingDelay`:

> If a block is more than 5 minutes later than its parent, its target doubles for
> every minute, or part of one, beyond that, up to the limit.

- A chance gap of more than 5 minutes is 1 in 90 blocks. It then costs a factor
  of 2 to 8 for one block, not a reset; the mean stays at 62 seconds.
- In a simulation (200 runs each; `devnet_difficulty_simulation_test` repeats it
  with the code of the node) of a hash rate that falls to 1 MH/s from the one
  of the difficulty, the pace was back after about an hour:

  | Fall by | Next block, at most | Ten blocks, median (max) |
  |---|---|---|
  | 1000 | 17 min | 46 (59) min |
  | a million | 27 min | 51 (71) min |
  | a billion | 37 min | 60 (74) min |

- After a rest of days the next block is at the limit. There is no schedule that
  the chain would catch up with: about 85 blocks come fast, within 4 minutes, until
  the difficulty is back (1 MH/s).
- When a large miner comes, the difficulty goes up by a factor of three over the
  average of 24 blocks with each block: 70 fast blocks for a factor of 1000, 160
  for a million, in 3 to 4 minutes.
- A new chain with 1 MH/s has its first 101 blocks, which make the first coinbase
  mature, in about 12 minutes.
- A miner can set the time of a block up to 12 minutes ahead and have an easier
  block (2^7), but not again before the clock has caught up. Devnet coins have no
  value; a public devnet that is disturbed is reset (below).

Because the target depends on the time of the block, `getblocktemplate` does not
list `time` under `mutable` on devnet.

## getblocktemplate and stratum

- `getblocktemplate` is the one of Bitcoin: `bits`, `target`, `curtime`,
  `noncerange` of 32 bits, `submitblock` with a full block. `pprpcheader` and
  `pprpcepoch` are not in it, `pprpcsb` has nothing to submit, `getkawpowhash`
  still computes KAWPOW.
- A server sends ordinary SHA256 stratum v1 (`mining.notify` with coinbase parts
  and merkle branches, `mining.submit` with a 32 bit nonce). Difficulty 1 is the
  one of Bitcoin, 2^32 hashes; CPU miners want a share difficulty of 0.00002 to
  0.01. A pool must select SHA256d by the network, not by the coin.
- A job keeps its `curtime`: no rolling of `ntime`. Ask for a new template every
  10 seconds or so; once a block is late the target changes every minute.
- Version rolling (BIP320) changes bit 28, which all blocks here must have set.
  Restrict the mask to `0x0fffe000`.
- A lone node has no peers, and `getblocktemplate` then answers "not connected";
  start it with `-bypassdownload=1` (an existing option). `generatetoaddress` and
  `setgenerate` always work.
- `headerhash`, `mixhash` and `nonce64` in `getblock` have no meaning here, as
  for the blocks before KAWPOW.

## Solo mining, step by step

This is a complete setup on one machine, without a pool and without any outside
connection: two nodes, `contrib/devnet/solo_stratum.py` (a small stratum server
over `getblocktemplate`, Python 3 without other packages), and a SHA256d miner.
It was run like this with sisyphus-miner (commit `16d9a4c9`, CPU), which needed no
change; any SHA256 miner for stratum v1 should do. `feature_devnet_solo.py` tests the server
with a miner of its own.

1. Two data directories, `a` and `b`, each with a `raven.conf`. This one is for
   `a`; in `b`, swap the two addresses.

        devnet=1
        server=1
        [devnet]
        bind=127.0.0.1
        rpcbind=127.0.0.1
        rpcallowip=127.0.0.0/8
        addnode=127.0.0.2
        connect=0
        listen=1
        dnsseed=0
        discover=0
        listenonion=0
        upnp=0
        bypassdownload=1

   The whole of 127.0.0.0/8 is this machine (on Linux), so both nodes can have the
   default ports. With real hosts, use their addresses, and leave out `connect=0`.
   `bypassdownload=1` lets a node without peers give out templates.

2. Start the nodes and get an address for the rewards:

        ravend -datadir=a -daemon
        ravend -datadir=b -daemon
        raven-cli -datadir=a getnewaddress
        raven-cli -datadir=a getpeerinfo

3. Start the server. It reads the RPC cookie of the node, listens on 127.0.0.1
   only, and stops at once if the node is not on devnet.

        contrib/devnet/solo_stratum.py <address> --cookie=a/devnet1/.cookie --port=3333

4. Start the miner:

        sisyphus-miner --algo sha256d --pool stratum+tcp://127.0.0.1:3333 \
            --address <address> --worker cpu --threads 2

5. Look at it: `raven-cli -datadir=a getmininginfo`, and the same height on `b` with
   `-rpcconnect=127.0.0.2`.

The server makes every share a block: its share target is the target of the
block. It gives each connection its own extranonce, includes the transactions of
the mempool, allows version rolling with the mask `0x0fffe000`, refuses shares
with another `ntime`, and sends a new job when the tip, the target or the
transactions change, at the latest after 30 seconds. "job not found", "stale" and "inconclusive"
are normal while blocks come faster than a second, as at the start of a chain.

A miner that does not know `mining.set_target` takes the difficulty, which says the same to 9
digits or more. The first blocks need 0.0000153; a miner that cannot go below
some difficulty finds fewer blocks at the start, and `generatetoaddress` can make
those.

## Deployments

Each one is set to `BIP9Deployment::ALWAYS_ACTIVE` (the start time -1 that
Bitcoin Core uses): active from block 1 without signalling, `"since": 0` in
`getblockchaininfo`. That is assets, messaging and restricted assets, transfer
script size, enforced values, coinbase assets, the transfer overflow check, and
the test dummy. Segwit, CSV and BIP34/65/66 are on as on main.

A new deployment is added to the list in `CDevNetParams` like the others. To
rehearse signalling instead, give it a start time there, for a window of 144
blocks and a threshold of 108, and reset the chain, or use regtest with
`-vbparams`, or testnet. There is no option to change it per node.

## After a rest

Nodes that think they are behind do not hand out headers or templates. With a
limit of 24 hours, a devnet that rested for a day and whose nodes were restarted
would not serve a new node. Hence the 30 days. After a longer rest, or on a new
chain whose genesis block is older, make one block on the node with the longest
chain:

    raven-cli -devnet generatetoaddress 1 <address>

or start the nodes with `-maxtipage=315360000`.

## Running a public devnet

Nothing of this is done or needed for private use.

**Seed nodes.** Two or three small machines (1 core, 1 GB) at different
providers, with a fixed address each, `devnet=1`, `listen=1`, `txindex=1`,
`maxtipage=315360000` and `addnode` of each other, port 28767 open and RPC on
loopback only. Until there is a DNS seeder, publish `addnode=devnet1.<domain>`
lines. Later add `vSeeds` in `CDevNetParams`; this is not a consensus change.

**Base hash rate.** One seed runs a miner of one core, at a low priority, so that
there are blocks when no developer is mining. With one 1 MH/s core there is a
block a minute. Any SHA256 machine will take the chain over; that is the price
of SHA256, and the easing rule brings the chain back when it leaves. If it
becomes a nuisance, the next step is signed blocks (BIP325): a challenge in the
network parameters. That is a new chain and not part of this change.

**Resets.** Reset on a schedule, say twice a year, announced two weeks before, or
when the chain is disturbed or a planned rule changes before it is final. To
reset: new text and time of the genesis block, a nonce for it, data directory
`devnet2` and one changed byte of the message start, so that old nodes are
refused. Old data stays in `devnet1`. Ports and address prefixes stay. A wallet
keeps its keys (copy `wallet.dat`) but not its coins.

**Faucet.** A small web service beside a node, with a wallet of its own:
`sendtoaddress` of 2000 coins (enough to issue some assets) per address and day,
a limit per IP address, RPC over loopback or cookie only. The base miner pays to
the faucet's address; at 5000 coins a block it does not run dry. It must refuse
to start unless `getblockchaininfo` says `devnet`. Keep no data beyond the limit
counters.

**Explorer.** Electrum and Blockbook servers need the prefixes above and SHA256d
for the 80 byte header, the same as for Bitcoin.

**Monitoring.** Height and tip age of each seed, equal tips on all seeds, faucet
balance.
