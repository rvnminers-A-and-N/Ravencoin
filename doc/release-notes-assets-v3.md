assets_v3: consumable assets, asset timelocks, percentage tolls, CIDv1 messages
==============================================================================

A new deployment, `assets_v3` (version bit 20), is in this release. Its rules are in `docs/proposals/assets-v3.md`; it
is the same on Ravencoin and Evrmore. It is active from the start on regtest and devnet and **not scheduled** on
testnet and main net: until a release sets its start, nothing below changes what those networks accept. Its rules apply
only to blocks for which `assets_v2` and `tolls` are active too.

Consensus and policy
--------------------

- **Consumable assets.** Root, sub, unique and restricted assets can be issued consumable (flag bit 5 of version 2
  issue data). Units of such an asset sent to the network's consume address are consumed for good: the asset record
  counts them in `consumed_total`, `circulating` drops by them, and a consumption pays no toll. Non-consumable assets
  can't be sent there. An update can clear the flag, never set it. An explicit form sends the units to the global burn
  address with a reason of up to 28 bytes; releases without assets_v3 see a burn.
- **Expiring uniques.** A unique can be issued with a duration (`expires_in`, blocks). From its expiry height it can
  only be burned (global burn address) or consumed; it opens no vault and takes no update. The issue burn scales with
  the duration: a hundredth of the unique burn at least, the whole burn from 525,600 blocks on (a default the
  maintainers may change before activation). The holder can renew a unique before it expires and during a grace period
  after it (43,200 blocks on main and test net), paying the burn of the added duration; after the grace period the name
  can be issued again, and a unit of the earlier unique can only be burned.
- **"Not before" outputs.** A transfer output can carry a lock height (6 bytes after the transfer data); it can't be
  spent in a block below that height. Locks only count on outputs created after activation; older nodes see an
  ordinary transfer.
- **Percentage tolls.** A toll can be a percentage (1 to 1000 basis points) of the coin the seller receives, with the
  fixed toll as its floor: owed = max(fixed toll, floor(paid x bps / 10000)). The percentage can be lowered while
  mutable, never raised. It can have a flat minimum per transaction (`toll_min`): owed = max(fixed, percentage, minimum).
- **CIDv1 transfer messages.** The message of a transfer may be a CIDv1 (raw or dag-pb, sha2-256 or blake3).
- Asset records with any of these fields are stored in database version 04. A release without assets_v3 refuses such
  a database: going back after the first such record needs a reindex.

RPC
---

- New: `consume` (with a sixth argument `reason` for the explicit form), `renewunique`, `listassetconsumptions` (needs
  `-addressindex`; both forms), `listlockedassets`.
- `issue`, `issuerestrictedasset`, `issueunique` options: `consumable`, `toll_bps`, `toll_bps_mutable`;
  `issueunique` also `expires_in`. Update calls take `consumable` (to clear it); `updatetoll` takes `toll_bps` and
  `toll_bps_mutable`; `toll_min` wherever `toll_bps` is taken.
- `transfer` has an eighth argument, `not_before`, and takes a CIDv1 message. `createrawtransaction`'s
  `transferwithmessage` takes a CIDv1 message and `not_before`.
- `getassetdata` shows `consumable`, `consumed_total`, `expiry_height` and `expired` (uniques that expire), and for
  tolled assets `toll_mode`, `toll_bps`, `toll_bps_mutable`, `toll_min`; `circulating` subtracts consumed units;
  `total_issued` and `active_supply` (an expired unique counts nothing); for expiring uniques `grace_end_height`,
  `renewable` and, once the name was issued again, `generation_height`.
- `getburnaddresses` shows `consume_address`. Decoded scripts show `consumable`, `expires_in`, `toll_bps`,
  `toll_bps_mutable`, `toll_min`, `not_before`, `renew_blocks`, `consume_reason` and CIDv1 messages as `b...`.
- `getblockchaininfo` lists the `assets_v3` deployment.

Wallet
------

- Locked outputs are not spent until their height; expired uniques stay selectable so that they can be burned or
  consumed.
