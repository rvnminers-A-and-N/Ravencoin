#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Native masternodes: the evo database across a chain state rebuild at startup.

When the coins database is left ahead of the block index, startup retries with a chain state rebuild and reopens
every database, the evo database among them. The old evo database must be closed before the new one opens: it holds
the LevelDB lock, and a failed reopen used to leave deleted database pointers for Shutdown to free again.

The test puts node1's block index back to an older copy, so its coins database points at a block the index does not
know. node1 must rebuild on a plain restart, come back to node0's tip and have the same masternode list.
"""

import os
import shutil

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, connect_nodes_bi, sync_blocks, wait_until


class NativeMnChainstateRebuildTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [['-debug=masternode'], ['-debug=masternode']]

    def register(self, node, port):
        key = node.bls('generate')
        return node.protx('register_fund', node.getnewaddress(), '127.0.0.1:%d' % port, node.getnewaddress(),
                          key['public'], key['pop'], '', 0, node.getnewaddress())

    def index_dir(self, i):
        return os.path.join(self.nodes[i].datadir, 'regtest', 'blocks', 'index')

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(130)
        self.register(n0, 30001)
        n0.generate(10)
        self.sync_all()

        self.log.info("keep a copy of node1's block index at height %d", self.nodes[1].getblockcount())
        old_height = self.nodes[1].getblockcount()
        self.stop_node(1)
        backup = self.index_dir(1) + '.old'
        shutil.copytree(self.index_dir(1), backup)
        self.start_node(1, self.extra_args[1])
        connect_nodes_bi(self.nodes, 0, 1)

        self.register(n0, 30002)
        n0.generate(20)
        self.sync_all()
        tip = n0.getbestblockhash()
        assert_equal(len(self.nodes[1].protx('list')), 2)

        self.log.info("put the old block index back: the coins database is now ahead of it")
        self.stop_node(1)
        shutil.rmtree(self.index_dir(1))
        shutil.move(backup, self.index_dir(1))
        self.start_node(1, self.extra_args[1])
        with open(os.path.join(self.nodes[1].datadir, 'regtest', 'debug.log'), encoding='utf8') as f:
            assert 'Coins database is ahead of the block index, rebuilding chainstate' in f.read()
        # the chain state is rebuilt from the old block index in the background
        wait_until(lambda: self.nodes[1].getblockcount() == old_height, err_msg="rebuild to the old tip", timeout=120)
        assert_equal(len(self.nodes[1].protx('list')), 1)

        self.log.info("node1 follows node0 again and has the same masternode list")
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes)
        assert_equal(self.nodes[1].getbestblockhash(), tip)
        wait_until(lambda: self.nodes[1].protx('list') == n0.protx('list'), err_msg="masternode list", timeout=30)

        self.log.info("a further restart is an ordinary one")
        self.restart_node(1, self.extra_args[1])
        assert_equal(self.nodes[1].getbestblockhash(), tip)
        assert_equal(self.nodes[1].protx('list'), n0.protx('list'))


if __name__ == '__main__':
    NativeMnChainstateRebuildTest().main()
