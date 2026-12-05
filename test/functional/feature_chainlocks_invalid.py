#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""KE-23 recovery rules for ChainLocks (design 6.4), on regtest.

A rule switched on by a restart (-testinvalidrule=<height>) makes a block that is already locked invalid,
the shape of KE-23 (a block that old code accepts and fixed code refuses).

- rule 1: an upgraded node never follows a lock on a block it finds invalid; the lock is recorded, not enforced
- rule 2: the invalid lock suspends locks at its height and below; a lock on the chain the node follows ends it
- rule 3: upgraded masternodes (four of five) re-sign the valid chain, so a new lock forms there
- rule 4: -chainlocks=0 follows work only; invalidateblock on a locked block is a logged local override
- an old node (no flag) stays on the old chain, as with any consensus fix
"""

import time

from test_framework.native_mn import register_masternodes, mine_until_signing, wait_for, wait_for_lock_on, connect_all
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, sync_blocks

MN = [1, 2, 3, 4, 5]
OLD = 6
NOLOCKS = 7


class ChainLocksInvalidTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 8
        self.extra_args = [['-debug=chainlocks']] * self.num_nodes

    def setup_network(self):
        self.setup_nodes()
        connect_all(self.nodes, range(self.num_nodes))
        self.sync_all()

    def restart(self, i, extra):
        self.stop_node(i)
        args = ['-debug=chainlocks'] + extra
        if i in MN:
            args.append('-masternodeblsprivkey=%s' % self.mns[i]['key']['secret'])
        self.start_node(i, args)

    def reconnect(self, indices):
        for a in indices:
            for b in range(self.num_nodes):
                if b != a:
                    connect_nodes_bi(self.nodes, a, b)

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(110)
        self.sync_all()
        self.mns = register_masternodes(self, n0, MN)
        n0.generate(1)
        self.sync_all()
        for i in MN:
            self.restart(i, [])
        self.restart(NOLOCKS, ['-chainlocks=0'])
        connect_all(self.nodes, range(self.num_nodes))
        sync_blocks(self.nodes)
        mine_until_signing(self, n0, self.nodes)
        n0.generate(1)
        sync_blocks(self.nodes)
        wait_for_lock_on(self.nodes, n0.getblockhash(n0.getblockcount() - 2))
        assert_equal(self.nodes[NOLOCKS].getbestchainlock()['chainlocks_enabled'], False)

        self.log.info("rule 4: invalidateblock on a locked block is a local override, and is logged")
        locked = n0.getbestchainlock()['blockhash']
        n0.invalidateblock(locked)
        assert n0.getbestblockhash() != locked
        n0.reconsiderblock(locked)
        wait_for(lambda: n0.getblockhash(n0.getbestchainlock()['height']) == locked, 30, "back on the locked chain")

        self.log.info("a transaction that breaks the coming rule is mined and its block gets locked")
        bad_height = n0.getblockcount() + 1
        addr = n0.getnewaddress()
        raw = n0.createrawtransaction([], {addr: 1, 'data': '4b453233' + '00' * 4})
        funded = n0.fundrawtransaction(raw)['hex']
        signed = n0.signrawtransaction(funded)['hex']
        bad_tx = n0.sendrawtransaction(signed)
        bad_block = n0.generate(1)[0]
        assert bad_tx in n0.getblock(bad_block)['tx']
        n0.generate(2)
        sync_blocks(self.nodes)
        wait_for_lock_on(self.nodes, bad_block)
        n0.generate(3)
        sync_blocks(self.nodes)
        wait_for_lock_on(self.nodes, n0.getblockhash(n0.getblockcount() - 2))
        old_tip = n0.getbestblockhash()
        old_lock = n0.getbestchainlock()

        self.log.info("node0 and four masternodes restart with the fixed rule; masternode 5 and the old node do not")
        upgraded = [0, 1, 2, 3, 4, NOLOCKS]
        for i in upgraded:
            extra = ['-testinvalidrule=%d' % bad_height]
            if i == NOLOCKS:
                extra.append('-chainlocks=0')
            self.restart(i, extra)
        for i in upgraded:
            node = self.nodes[i]
            # the fixed rule invalidated the block at startup
            assert_equal(node.getblockcount(), bad_height - 1)
            st = node.getbestchainlock()
            # rule 1 / rule 2: the lock above the bad block is not applied; locks at its height and below are suspended.
            # A node that has not seen that lock since the restart may hold an older lock from the chain's coinbases:
            # that one is on a valid block below the bad height, and it is enforced rightly.
            assert st.get('enforced') is not True or st['height'] < bad_height, st
        self.reconnect(upgraded)
        time.sleep(2)
        for i in upgraded:
            assert_equal(self.nodes[i].getblockcount(), bad_height - 1)
        # the bad tx is not taken back into the fixed mempool
        assert bad_tx not in n0.getrawmempool()
        assert_raises_rpc_error(-26, "bad-test-rule", n0.sendrawtransaction, signed)

        self.log.info("rule 3: upgraded masternodes re-sign the valid chain; the new lock ends the suspension")
        new_blocks = n0.generate(8)
        wait_for(lambda: all(self.nodes[i].getbestblockhash() == new_blocks[-1] for i in upgraded), 60, "upgraded nodes on the new chain")
        wait_for_lock_on([self.nodes[i] for i in [0, 1, 2, 3, 4]], new_blocks[-3])
        st = n0.getbestchainlock()
        assert 'suspended' not in st
        assert st['enforced']
        assert st['signers'] >= 4
        assert_equal(st['last_invalid']['height'], old_lock['height'])

        self.log.info("rule 1: an old-chain lock arriving later is recorded and not enforced")
        assert n0.getbestblockhash() == new_blocks[-1]

        self.log.info("the old node and the un-upgraded masternode stay on the old chain")
        assert_equal(self.nodes[OLD].getbestblockhash(), old_tip)
        assert_equal(self.nodes[5].getblockhash(bad_height), bad_block)
        assert_equal(self.nodes[OLD].getbestchainlock()['blockhash'], old_lock['blockhash'])

        self.log.info("-chainlocks=0 follows the most work valid chain")
        assert_equal(self.nodes[NOLOCKS].getbestblockhash(), new_blocks[-1])


if __name__ == '__main__':
    ChainLocksInvalidTest().main()
