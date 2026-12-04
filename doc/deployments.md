# Fork deployments

The forks on the assets_v2 branches activate by BIP9 version bits. On main net and testnet each one is fully
configured but not started: its start is `Consensus::DEPLOYMENT_START_TBD` (2100-01-01 00:00:00 UTC,
`src/consensus/params.h`), so it stays `defined`. This file is the same on Ravencoin and Evrmore, and on every branch.
A branch only has the rows of the features it carries.

| Deployment | Bit | Threshold (of 2016) | Windows LOCKED_IN | Needs | Rules apply when | Spec |
|---|---|---|---|---|---|---|
| assets_v2 | 14 | 1815 (90%) | 22 | | assets_v2 active | docs/proposals/assets-v2.md |
| pq_v2 | 15 | 1814 (90%, D-1) | 22 | | pq_v2 active | docs/proposals/pq-outputs.md |
| tolls | 16 | 1815 (90%) | 22 | assets_v2 | both active | docs/proposals/tolls.md |
| vote_tokens | 17 | 1815 (90%) | 22 | assets_v2 | both active | doc/vote-tokens.md |
| vault_assets | 18 | 1815 (90%) | 22 | assets_v2 | both active | docs/proposals/vault-assets.md |
| fee_split | 19 | 1815 (90%) | 22 | | fee_split active | docs/proposals/fee-split.md |
| p2sh_assets (Ravencoin only) | 13 | 1714 (85%) | 22 | | p2sh_assets active | docs/proposals/assets-on-p2sh.md |

On both networks, for every row:

- window 2016 blocks; signalling lasts one year: `nTimeout = nStartTime + Consensus::DEPLOYMENT_WINDOW` (365 days);
- after lock-in, `Consensus::DEPLOYMENT_LOCKED_IN_PERIODS` = 22 windows (44,352 one-minute blocks, 30.8 days) before
  the rules apply: at least 30 days for nodes to upgrade;
- regtest keeps its own values (start 0, window 144, 1 window LOCKED_IN; `-vbparams` sets start, timeout and windows
  LOCKED_IN for tests); on devnet, where a branch has it, every deployment is active from the first block.

## Scheduling a deployment

A release sets one value per deployment and network: replace `Consensus::DEPLOYMENT_START_TBD` in the deployment's
`nStartTime` line in `src/chainparams.cpp` with a date. The timeout follows. Testnet's date should precede main net's
by at least six months.

## Dependencies

tolls, vote_tokens and vault_assets need assets_v2. Each has its own bit and can lock in before or after assets_v2,
but its rules apply only from the first block for which both are active (`AreTollsActiveAfter`,
`IsVoteTokensActiveAfter`, `IsVaultAssetsActiveAfter`, which every rule of the feature asks). Before that, blocks and
transactions are judged by the rules without it. `src/test/deployments_tests.cpp` walks every activation order on
regtest.

fee_split needs none of the others (`IsFeeSplitActiveAfter`): it splits the fees of whatever asset rules are active.

## Bits in use

Ravencoin main net: 6 to 11 (asset deployments, past), 13 to 19 above, 28 (testdummy). Evrmore main net: 6
(transfer overflow, past), 14 to 19 above, 28 (testdummy); upstream Evrmore 2.0.0 test builds use bit 29 for its own
`toll` deployment (start 1999145601). No two deployments share a bit while their signalling periods overlap; the unit
test checks this for main net and testnet.
