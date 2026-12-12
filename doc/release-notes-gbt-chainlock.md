getblocktemplate: coinbase ChainLock output for pools
----------------------------------------------------

Once native_masternodes (bit 21) is active, `getblocktemplate` has a `chainlock` object: `script` (hex, value 0) is
the coinbase ChainLock output the node's own block would carry, `height` and `blockhash` name the locked block.
`script` is empty when there is no lock the chain does not carry yet. Pool software that builds its own coinbase
adds `script` as one more output; it is optional, but at most one ChainLock output per coinbase, and an old or
repeated one makes the block invalid. Without it, blocks from external pools never carry ChainLocks, and the
missed-period count of the masternodes (which drops masternodes that stop signing) sees fewer locks. A new
ChainLock now makes a new template at once, as a new tip does. See doc/native-masternodes.md.
