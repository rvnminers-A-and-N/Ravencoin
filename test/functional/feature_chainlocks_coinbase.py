#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The optional ChainLock in the coinbase (design 6.5 step 5), on regtest.

- miners put the best lock into an OP_RETURN "clsg" output of the coinbase when the chain has no newer one
- a node that restarts or reindexes without peers learns the lock from the chain
- a masternode that misses 8 locked periods in a row is dropped from the signing sets; a reorg undoes it;
  a ProUpServTx revives it
"""

from test_framework.native_mn import register_masternodes, mine_until_signing, wait_for, wait_for_lock_on, connect_all, PERIOD
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, connect_nodes_bi, p2p_port, sync_blocks

MN = [1, 2, 3, 4, 5]
MAGIC = '636c7367'  # "clsg"


def coinbase_lock_heights(node, blockhash):
    """Heights of the coinbase ChainLocks in a block (decoded from the OP_RETURN)."""
    block = node.getblock(blockhash)
    cb = node.getrawtransaction(block['tx'][0], True)
    found = []
    for out in cb['vout']:
        h = out['scriptPubKey']['hex']
        i = h.find(MAGIC)
        if h.startswith('6a') and i >= 0 and i <= 8:
            found.append(int.from_bytes(bytes.fromhex(h[i + 8:i + 16]), 'little'))
    return found


class ChainLocksCoinbaseTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 6
        self.extra_args = [['-debug=chainlocks', '-txindex']] + [['-debug=chainlocks']] * 5

    def setup_network(self):
        self.setup_nodes()
        connect_all(self.nodes, range(self.num_nodes))
        self.sync_all()

    def restart(self, i, key=True, extra=None):
        self.stop_node(i)
        args = list(self.extra_args[i]) + (extra or [])
        if key and i in MN:
            args.append('-masternodeblsprivkey=%s' % self.mns[i]['key']['secret'])
        self.start_node(i, args)

    def one_locked_period(self):
        """Mine to the next period and get one of its blocks locked and carried in a coinbase."""
        n0 = self.nodes[0]
        h = n0.getblockcount()
        target = (h // PERIOD + 1) * PERIOD + 2
        n0.generate(target - h)
        sync_blocks(self.nodes)
        locked = n0.getblockhash(n0.getblockcount() - 2)
        wait_for_lock_on(self.nodes[:1], locked)
        carrier = n0.generate(1)[0]
        sync_blocks(self.nodes)
        assert n0.getblockcount() - 3 in coinbase_lock_heights(n0, carrier)
        return carrier

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(110)
        self.sync_all()
        self.mns = register_masternodes(self, n0, MN)
        n0.generate(1)
        self.sync_all()
        for i in MN:
            self.restart(i)
        connect_all(self.nodes, range(self.num_nodes))
        sync_blocks(self.nodes)
        mine_until_signing(self, n0, self.nodes)

        self.log.info("the best lock goes into the next coinbase, once")
        n0.generate(1)
        sync_blocks(self.nodes)
        locked_h = n0.getblockcount() - 2
        wait_for_lock_on(self.nodes, n0.getblockhash(locked_h))
        carrier = n0.generate(1)[0]
        assert_equal(coinbase_lock_heights(n0, carrier), [locked_h])
        # the same lock is never carried twice; the next block carries a newer one or none
        nxt = n0.generate(1)[0]
        assert all(h > locked_h for h in coinbase_lock_heights(n0, nxt))
        assert len(coinbase_lock_heights(n0, nxt)) <= 1
        sync_blocks(self.nodes)

        self.log.info("a node restarted without peers learns the lock from the chain")
        best = n0.getbestchainlock()
        self.stop_node(0)
        self.start_node(0, self.extra_args[0] + ['-connect=0'])
        wait_for(lambda: n0.getbestchainlock()['height'] >= locked_h, 30, "lock learned from the chain")
        self.log.info("and after -reindex")
        self.stop_node(0)
        self.start_node(0, self.extra_args[0] + ['-connect=0', '-reindex'])
        wait_for(lambda: n0.getblockcount() >= best['height'], 60, "reindex")
        wait_for(lambda: n0.getbestchainlock()['height'] >= locked_h, 30, "lock learned after reindex")
        self.stop_node(0)
        self.start_node(0, self.extra_args[0])
        connect_all(self.nodes, range(self.num_nodes))
        sync_blocks(self.nodes)

        self.log.info("masternode 5 stops signing; after 8 locked periods it is dropped")
        mn5 = self.mns[5]['proTxHash']
        self.restart(5, key=False)
        connect_all(self.nodes, range(self.num_nodes))
        sync_blocks(self.nodes)
        carriers = []
        for k in range(10):
            carriers.append(self.one_locked_period())
            st = n0.protx('info', mn5)['state']
            if st['droppedHeight'] >= 0:
                break
        st = n0.protx('info', mn5)['state']
        assert st['droppedHeight'] >= 0, st
        assert_equal(st['missedPeriods'], 8)
        assert_equal(n0.protx('info', self.mns[1]['proTxHash'])['state']['missedPeriods'], 0)
        drop_block = n0.getblockhash(st['droppedHeight'])

        self.log.info("a reorg of the dropping block undoes the drop")
        n0.invalidateblock(drop_block)
        st2 = n0.protx('info', mn5)['state']
        assert_equal(st2['droppedHeight'], -1)
        assert_equal(st2['missedPeriods'], 7)
        n0.reconsiderblock(drop_block)
        assert_equal(n0.protx('info', mn5)['state']['droppedHeight'], st['droppedHeight'])

        self.log.info("the dropped masternode leaves the signing set of later periods")
        h = n0.getblockcount()
        n0.generate((h // PERIOD + 2) * PERIOD - h)
        sync_blocks(self.nodes)
        assert_equal(len(n0.masternode('signingset')['members']), 4)

        self.log.info("a ProUpServTx revives it")
        n0.protx('update_service', mn5, '127.0.0.1:%d' % p2p_port(5), self.mns[5]['key']['secret'])
        n0.generate(1)
        st = n0.protx('info', mn5)['state']
        assert_equal(st['droppedHeight'], -1)
        assert_equal(st['missedPeriods'], 0)
        self.restart(5)
        connect_all(self.nodes, range(self.num_nodes))
        sync_blocks(self.nodes)
        h = n0.getblockcount()
        n0.generate((h // PERIOD + 2) * PERIOD - h)
        sync_blocks(self.nodes)
        assert_equal(len(n0.masternode('signingset')['members']), 5)


if __name__ == '__main__':
    ChainLocksCoinbaseTest().main()
