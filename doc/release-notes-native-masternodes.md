Native masternodes and ChainLocks
---------------------------------

- New soft fork on version bit 21 (`native_masternodes`), not scheduled on main and test; always active on regtest.
  See `doc/native-masternodes.md`.
- Masternodes register with provider special transactions (ProRegTx, ProUpServTx, ProUpRegTx, ProUpRevTx) and a BLS
  operator key, and sign ChainLocks over blocks. A node holding a ChainLock does not reorganize away from the locked
  block. A ChainLock never makes an invalid block valid.
- The special-transaction payload is carried in one zero-value `OP_RETURN "MNPL"` output, so released nodes parse,
  relay and follow blocks with special transactions and coinbase ChainLocks, and wallets fund them with
  `fundrawtransaction` at the right fee.
- New RPCs: `protx` (`register_fund`, `register_prepare`, `register_submit`, `update_service`, `update_registrar`,
  `revoke`, `sign_operator`, `list`, `info`), `bls` (`generate`, `fromsecret`), `masternode status`, `masternode signingset`,
  `getbestchainlock`. `getblockchaininfo` lists the deployment.
- New options: `-masternodeblsprivkey=<hex>` runs a masternode; `-chainlocks=0` makes this node follow work only.
- New P2P messages `clsig` and `clsigshare`. Older nodes ignore them.
- A masternode that misses 8 locked periods in a row is dropped from the signing sets until its operator sends
  `protx update_service`.
