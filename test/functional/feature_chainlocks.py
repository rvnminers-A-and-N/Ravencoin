#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""ChainLocks of native masternodes on regtest (five masternodes, more than 60% must sign).

- masternodes sign the block two below their tip; the shares aggregate into a CLSIG on every node
- a longer competing chain that forks below a lock is refused
- with three of five masternodes (60%, not more) no new lock forms, and reorgs by work work again
- above the best lock the chain still reorganises by work
"""

from test_framework.native_mn import (register_masternodes, mine_until_signing, wait_for, wait_for_lock,
                                      wait_for_lock_on, connect_all, base_height)
from test_framework.authproxy import JSONRPCException
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, connect_nodes_bi, disconnect_nodes, sync_blocks

MN = [1, 2, 3, 4, 5]
OTHER = 6


class ChainLocksTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 7
        self.extra_args = [['-debug=chainlocks']] * self.num_nodes

    def setup_network(self):
        self.setup_nodes()
        connect_all(self.nodes, range(self.num_nodes))
        self.sync_all()

    def restart_mn(self, i, key=True):
        self.stop_node(i)
        args = ['-debug=chainlocks']
        if key:
            args.append('-masternodeblsprivkey=%s' % self.mns[i]['key']['secret'])
        self.start_node(i, args)
        for j in range(self.num_nodes):
            if j != i and self.nodes[j].process is not None:
                connect_nodes_bi(self.nodes, i, j)

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(110)
        self.sync_all()

        self.log.info("register five masternodes and start them with their operator keys")
        self.mns = register_masternodes(self, n0, MN)
        n0.generate(1)
        self.sync_all()
        assert_equal(len(n0.protx('list')), 5)
        for i in MN:
            self.restart_mn(i)
        sync_blocks(self.nodes)
        for i in MN:
            st = self.nodes[i].masternode('status')
            assert_equal(st['state'], 'READY')
            assert_equal(st['proTxHash'], self.mns[i]['proTxHash'])
        assert_equal(n0.masternode('status')['state'], 'NOT_CONFIGURED')

        self.log.info("mine until the signing set holds all five; the tip-2 block gets locked")
        assert_equal(n0.getbestchainlock()['height'], -1)
        mine_until_signing(self, n0, self.nodes)
        n0.generate(1)
        sync_blocks(self.nodes)
        tip = n0.getblockcount()
        wait_for_lock(self.nodes, tip - 2)
        lock = n0.getbestchainlock()
        assert_equal(lock['blockhash'], n0.getblockhash(lock['height']))
        assert_equal(lock['setsize'], 5)
        assert lock['signers'] >= 4
        assert lock['enforced']
        ss = n0.masternode('signingset', lock['height'])
        assert_equal(len(ss['members']), 5)
        assert_equal(ss['basehash'], lock['basehash'])
        assert_equal(ss['baseheight'], base_height(lock['height']))

        self.log.info("each new block gets locked two deep")
        for _ in range(3):
            n0.generate(1)
            sync_blocks(self.nodes)
            tip = n0.getblockcount()
            wait_for_lock_on(self.nodes, n0.getblockhash(tip - 2))

        self.log.info("a longer chain that forks below the lock is refused")
        lock = n0.getbestchainlock()
        locked_height, locked_hash = lock['height'], lock['blockhash']
        for j in range(self.num_nodes):
            if j != OTHER:
                disconnect_nodes(self.nodes[OTHER], j)
                disconnect_nodes(self.nodes[j], OTHER)
        attacker = self.nodes[OTHER]
        attacker.invalidateblock(attacker.getblockhash(locked_height - 1))
        attacker_blocks = attacker.generate(12)
        main_tip = n0.getbestblockhash()
        assert attacker.getblockcount() > n0.getblockcount()
        for j in range(self.num_nodes):
            if j != OTHER:
                connect_nodes_bi(self.nodes, OTHER, j)
        wait_for(lambda: all(self.nodes[j].getblockheader(attacker_blocks[-1]) for j in range(6)), 30, "attacker headers")
        import time
        time.sleep(2)
        for j in range(6):
            assert_equal(self.nodes[j].getbestblockhash(), main_tip)
            assert_equal(self.nodes[j].getblockhash(locked_height), locked_hash)
        tips = {t['hash']: t['status'] for t in n0.getchaintips()}
        assert attacker_blocks[-1] in tips and tips[attacker_blocks[-1]] != 'active'
        # the attacker node goes back to the honest chain once it reconsiders
        attacker.reconsiderblock(n0.getblockhash(locked_height - 1))
        wait_for(lambda: attacker.getblockhash(locked_height) == locked_hash, 30, "attacker back on the locked chain")

        self.log.info("three of five masternodes (60%%, not more) make no new lock")
        n0.generate(1)
        sync_blocks(self.nodes)
        wait_for_lock_on(self.nodes, n0.getblockhash(n0.getblockcount() - 2))
        for i in [4, 5]:
            self.restart_mn(i, key=False)
        sync_blocks(self.nodes)
        before = n0.getbestchainlock()['height']
        n0.generate(5)
        sync_blocks(self.nodes)
        time.sleep(3)
        assert_equal(n0.getbestchainlock()['height'], before)

        self.log.info("without new locks, a fork above the best lock wins by work")
        disconnect_from = [j for j in range(self.num_nodes) if j != OTHER]
        for j in disconnect_from:
            # either side's disconnect may already have closed the other side's connection
            for a, b in ((OTHER, j), (j, OTHER)):
                try:
                    disconnect_nodes(self.nodes[a], b)
                except JSONRPCException:
                    pass
        n0.generate(1)
        fork = attacker.generate(3)
        for j in disconnect_from:
            connect_nodes_bi(self.nodes, OTHER, j)
        wait_for(lambda: all(n.getbestblockhash() == fork[-1] for n in self.nodes), 60, "reorg to the longer fork above the lock")

        self.log.info("with four masternodes again, locks resume")
        self.restart_mn(4)
        sync_blocks(self.nodes)
        n0.generate(1)
        sync_blocks(self.nodes)
        wait_for_lock_on(self.nodes, n0.getblockhash(n0.getblockcount() - 2))
        assert n0.getbestchainlock()['signers'] >= 4


if __name__ == '__main__':
    ChainLocksTest().main()
