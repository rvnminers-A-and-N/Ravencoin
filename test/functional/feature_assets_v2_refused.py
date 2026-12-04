#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""A node of an older release refused the first block with assets_v2 and stopped below the activation; upgraded, it
checks that block again at start, says so, and follows the chain (19b item 7).

node0  this version; assets_v2 starts later
node1  the base release (RAVEND_BASE, EVRMORED_BASE) if set, else this version with assets_v2 never starting; then
       upgraded to this version on the same data directory
"""

import os

from feature_assets_v2_before import AssetsV2BeforeTest, NAME
from test_framework.util import assert_equal, connect_nodes_bi, disconnect_nodes, set_node_times, sync_blocks, wait_until

MESSAGE = "has assets_v2 and is marked invalid, perhaps by a version without it: checking it again"


class AssetsV2RefusedTest(AssetsV2BeforeTest):
    def add_options(self, parser):
        pass

    def setup_network(self):
        base = os.getenv("RAVEND_BASE") or os.getenv("EVRMORED_BASE")
        self.real = bool(base and os.path.exists(base))
        self.deployments = ["assets_v2"]
        upgraded = ["-assetindex", "-bypassdownload", "-vbparams=assets_v2:%d:999999999999" % self.start]
        older = ["-assetindex", "-bypassdownload"] + ([] if self.real else ["-vbparams=assets_v2:999999999998:999999999999"])
        self.extra_args = [upgraded, older]
        self.add_nodes(2, self.extra_args, binary=[None, base if self.real else None])
        self.start_nodes()
        connect_nodes_bi(self.nodes, 0, 1)

    def log_lines(self, node, text):
        with open(os.path.join(node.datadir, "regtest", "debug.log"), encoding="utf8", errors="replace") as log:
            return [line for line in log if text in line]

    def run_test(self):
        n0, n1 = self.nodes
        self.log.info("node1 is %s" % n1.getnetworkinfo()["subversion"])
        n0.generate(432)
        forks = n0.getblockchaininfo()["bip9_softforks"]
        while any(d["status"] not in ("active", "failed") for k, d in forks.items() if k not in ("assets_v2", "testdummy")):
            n0.generate(100)
            forks = n0.getblockchaininfo()["bip9_softforks"]
        sync_blocks(self.nodes, timeout=300)
        self.burn = [b for b in ("n1issueAssetXXXXXXXXXXXXXXXXWdnemQ",) if n0.validateaddress(b)["isvalid"]][0]
        n0.issue(NAME, 1000)
        n0.generate(1)
        sync_blocks(self.nodes)
        disconnect_nodes(n0, 1)

        self.log.info("Up to the last block before assets_v2: node1 takes every block")
        mocktime = self.start + 60
        set_node_times(self.nodes, mocktime)
        while n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"] != "active":
            block = n0.generate(1)[0]
            assert_equal(n1.submitblock(n0.getblock(block, False)), None)
            mocktime += 1
            set_node_times(self.nodes, mocktime)
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())
        height = n0.getblockcount() + 1

        self.log.info("The first block with assets_v2 has a form that node1 refuses")
        chosen = None
        for label, (script, redeem) in self.forms().items():
            for kind in ("transfer", "coinbase"):
                raw = self.block([self.signed([script], keep_one=True)]) if kind == "transfer" else self.block(coinbase_scripts=[script])
                proposal = {"mode": "proposal", "data": raw}
                if n0.getblocktemplate(proposal) is None and n1.getblocktemplate(proposal) is not None:
                    chosen = (kind + ": " + label, raw)
                    break
            if chosen:
                break
        assert chosen, "no form that this version takes and node1 refuses"
        self.log.info("... %s" % chosen[0])
        assert_equal(n0.submitblock(chosen[1]), None)
        assert n1.submitblock(chosen[1]) is not None
        first = n0.getbestblockhash()
        assert_equal(n0.getblockcount(), height)
        assert_equal(n1.getblockcount(), height - 1)
        n0.generate(2)
        tip = n0.getbestblockhash()
        assert self.log_lines(n1, MESSAGE) == []

        self.log.info("Upgraded on the same data directory, node1 checks the block again and follows the chain")
        self.stop_node(1)
        n1.binary = n0.binary
        self.start_node(1, self.extra_args[0] + ["-mocktime=%d" % mocktime])
        lines = self.log_lines(n1, MESSAGE)
        assert_equal(len(lines), 1)
        assert first in lines[0] and "at height %d" % height in lines[0], lines[0]
        connect_nodes_bi(self.nodes, 0, 1)
        wait_until(lambda: n1.getbestblockhash() == tip, err_msg="node1 follows the chain", timeout=120)
        assert_equal(n1.getblock(first)["confirmations"], 3)

        self.log.info("Once a block was connected with the rules, nothing is checked again at start")
        self.restart_node(1, self.extra_args[0] + ["-mocktime=%d" % mocktime])
        assert_equal(len(self.log_lines(n1, MESSAGE)), 1)
        assert_equal(n1.getbestblockhash(), tip)


if __name__ == '__main__':
    AssetsV2RefusedTest().main()
