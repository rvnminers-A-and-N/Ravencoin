#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Native masternodes next to a released node (owner item 51: old nodes stay served).

Node 6 runs the released version (Ravencoin 4.8.0 / Evrmore 1.1.0) when OLD_NODE_BINARY, NATIVE_MN_OLD_BINARY,
RVN_OLD_RAVEND or EVR_OLD_EVRMORED names its daemon; without one the test is skipped. Nodes 0-5 run this build with
the native_masternodes deployment (bit 21) going through BIP9 on regtest (-vbparams) instead of always active.

- before activation: special transactions are refused by this build; the released node follows every block
- activation through signalling; special transactions in the first active blocks
- a reorg across the activation height (down to LOCKED_IN and back, with a ProRegTx re-mined on the new branch)
- five masternodes, ChainLocks over P2P (clsig, clsigshare) and a ChainLock in a coinbase
- all along: the released node has the same tip, keeps every connection it had (no disconnect), and nobody is banned
"""

import os

from test_framework.native_mn import mine_until_signing, wait_for_lock_on
from test_framework.test_framework import RavenTestFramework, SkipTest
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, p2p_port, sync_blocks

MN = [1, 2, 3, 4, 5]
OLD = 6
NEW = [0, 1, 2, 3, 4, 5]
VBPARAMS = '-vbparams=native_masternodes:0:999999999999'
MAGIC = '636c7367'  # coinbase ChainLock: "clsg"


def old_binary():
    for var in ('OLD_NODE_BINARY', 'NATIVE_MN_OLD_BINARY', 'RVN_OLD_RAVEND', 'EVR_OLD_EVRMORED'):
        if os.environ.get(var):
            return os.environ[var]
    return None


class NativeMasternodesOldNodeTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 7
        self.extra_args = [[VBPARAMS, '-debug=chainlocks']] * 6 + [[]]

    def setup_network(self):
        binary = old_binary()
        if not binary:
            raise SkipTest("no released node binary (set OLD_NODE_BINARY)")
        self.add_nodes(self.num_nodes, self.extra_args, binary=[None] * 6 + [binary])
        self.start_nodes()
        for i in range(self.num_nodes):
            for j in range(i + 1, self.num_nodes):
                connect_nodes_bi(self.nodes, i, j)
        self.sync_all()

    def old_peers(self):
        return {p['id'] for p in self.nodes[OLD].getpeerinfo()}

    def check_served(self, where):
        """The released node follows the tip, keeps its connections, and nobody is banned."""
        sync_blocks(self.nodes, timeout=120)
        tip = self.nodes[0].getbestblockhash()
        assert_equal(self.nodes[OLD].getbestblockhash(), tip)
        now = self.old_peers()
        assert self.peers <= now, "%s: the released node lost connections %s" % (where, self.peers - now)
        for i, n in enumerate(self.nodes):
            assert_equal(n.listbanned(), [])
            for p in n.getpeerinfo():
                assert_equal(p.get('banscore', 0), 0)
        self.log.info("  %s: released node at %d, %d connections kept, no bans", where, self.nodes[OLD].getblockcount(), len(now))

    def status(self):
        return self.nodes[0].getblockchaininfo()['bip9_softforks']['native_masternodes']['status']

    def register(self, i):
        n0 = self.nodes[0]
        key = n0.bls('generate')
        info = {'key': key, 'service': '127.0.0.1:%d' % p2p_port(i)}
        info['proTxHash'] = n0.protx('register_fund', n0.getnewaddress(), info['service'], n0.getnewaddress(),
                                     key['public'], key['pop'], '', 0, n0.getnewaddress())
        return info

    def run_test(self):
        n0 = self.nodes[0]
        old = self.nodes[OLD]
        self.peers = self.old_peers()
        assert len(self.peers) >= 6

        self.log.info("before activation: special transactions are refused, the released node follows")
        n0.generate(150)
        self.check_served("started")
        assert_equal(self.status(), 'started')
        key = n0.bls('generate')
        assert_raises_rpc_error(None, None, n0.protx, 'register_fund', n0.getnewaddress(), '127.0.0.1:%d' % p2p_port(1),
                                n0.getnewaddress(), key['public'], key['pop'], '', 0, n0.getnewaddress())

        self.log.info("activation through signalling")
        while self.status() != 'active':
            n0.generate(24)
        info = n0.getblockchaininfo()['bip9_softforks']['native_masternodes']
        act = info['since']
        self.log.info("  active since %d", act)
        self.check_served("active")

        self.log.info("special transactions in the first active blocks")
        self.mns = {1: self.register(1)}
        n0.generate(1)
        reg_block = n0.getbestblockhash()
        assert self.mns[1]['proTxHash'] in n0.getblock(reg_block)['tx']
        self.check_served("ProRegTx mined")
        # the released node stores and serves the block with the special transaction
        assert_equal(old.getblock(reg_block)['tx'], n0.getblock(reg_block)['tx'])
        assert self.mns[1]['proTxHash'] in old.getblock(reg_block)['tx']

        self.log.info("a reorg across the activation height, down to LOCKED_IN and back")
        fork_at = act - 2
        old_branch = n0.getblockhash(fork_at)
        reg_hex = n0.gettransaction(self.mns[1]['proTxHash'])['hex']
        n0.invalidateblock(old_branch)
        assert_equal(self.status(), 'locked_in')
        assert_equal(len(n0.protx('list')), 0)
        # below the activation height the mempool refuses the ProRegTx again (DoS 0, not a ban reason)
        assert self.mns[1]['proTxHash'] not in n0.getrawmempool()
        assert_raises_rpc_error(-26, 'special-tx-not-active', n0.sendrawtransaction, reg_hex)
        # a longer branch from below the activation height; once it is active the ProRegTx goes into its next block
        gap = old.getblockcount() - n0.getblockcount() + 2
        branch = n0.generate(gap)
        assert_equal(self.status(), 'active')
        if self.mns[1]['proTxHash'] not in n0.getrawmempool() and len(n0.protx('list')) == 0:
            n0.sendrawtransaction(reg_hex)
        branch += n0.generate(1)
        assert_equal(len(n0.protx('list')), 1)
        self.check_served("reorg across activation")
        assert_equal(old.getbestblockhash(), branch[-1])
        # the old branch is shorter now: reconsidering it changes nothing
        n0.reconsiderblock(old_branch)
        assert_equal(n0.getbestblockhash(), branch[-1])

        self.log.info("five masternodes, ChainLocks over P2P and in a coinbase")
        for i in MN[1:]:
            self.mns[i] = self.register(i)
        n0.generate(1)
        assert_equal(len(n0.protx('list')), 5)
        self.check_served("five ProRegTx")
        for i in MN:
            self.restart_node(i, [VBPARAMS, '-debug=chainlocks', '-masternodeblsprivkey=%s' % self.mns[i]['key']['secret']])
        for i in MN:
            for j in range(self.num_nodes):
                if j != i:
                    connect_nodes_bi(self.nodes, i, j)
        self.peers = self.old_peers()
        mine_until_signing(self, n0, self.nodes)
        n0.generate(1)
        sync_blocks(self.nodes)
        locked = n0.getblockhash(n0.getblockcount() - 2)
        wait_for_lock_on(self.nodes[:6], locked)
        carrier = n0.generate(1)[0]
        cb = n0.getrawtransaction(n0.getblock(carrier)['tx'][0], True)
        assert any(MAGIC in o['scriptPubKey']['hex'] for o in cb['vout']), "no coinbase ChainLock"
        self.check_served("coinbase ChainLock")
        assert_equal(old.getblock(carrier)['hash'], carrier)

        self.log.info("ProUpServTx and ProUpRevTx after activation")
        n0.protx('update_service', self.mns[1]['proTxHash'], '127.0.0.1:%d' % p2p_port(1), self.mns[1]['key']['secret'])
        n0.generate(1)
        n0.protx('revoke', self.mns[5]['proTxHash'], self.mns[5]['key']['secret'])
        n0.generate(3)
        self.check_served("update and revoke")

        self.log.info("the released node relays nothing it cannot check and stays connected through more locks")
        n0.generate(5)
        wait_for_lock_on(self.nodes[:5], n0.getblockhash(n0.getblockcount() - 2))
        self.check_served("end")


if __name__ == '__main__':
    NativeMasternodesOldNodeTest().main()
