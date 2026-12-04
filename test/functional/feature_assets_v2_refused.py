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

from io import BytesIO
import os

from feature_assets_v2_before import AssetsV2BeforeTest, NAME
from test_framework.messages import CTransaction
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

    def wallet_issue_block(self):
        n0 = self.nodes[0]
        txid = n0.issue("VTWO", 5, "", "", 0, False, False, "", "", {"metadata_mutable": True})[0]
        tx = CTransaction()
        tx.deserialize(BytesIO(bytes.fromhex(n0.getrawtransaction(txid))))
        return self.block([tx])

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
        # A release refuses some forms without context (CheckBlock): then the block isn't in its index and there is no mark
        # to clear. Take a form that it marks invalid if there is one.
        chosen, marked = None, False

        def candidates():
            for label, (script, redeem) in self.forms().items():
                yield "transfer: " + label, lambda: self.block([self.signed([script], keep_one=True)])
                yield "coinbase: " + label, lambda: self.block(coinbase_scripts=[script])
            # and what the wallet makes of it: an asset of version 2, from the mempool
            yield "wallet: issue of version 2", self.wallet_issue_block

        for label, make in candidates():
            raw = make()
            proposal = {"mode": "proposal", "data": raw}
            results = (n0.getblocktemplate(proposal), n1.getblocktemplate(proposal))
            self.log.debug("%s: this version %s, node1 %s" % (label, *results))
            if results[0] is not None or results[1] is None:
                continue
            assert n1.submitblock(raw) is not None
            marked = any(t["status"] == "invalid" for t in n1.getchaintips())
            if marked or chosen is None:
                chosen = (label, raw)
            if marked:
                break
        assert chosen, "no form that this version takes and node1 refuses"
        self.log.info("... %s (%s)" % (chosen[0], "marked invalid by node1" if marked else "not in node1's index"))
        assert_equal(n0.submitblock(chosen[1]), None)
        first = n0.getbestblockhash()
        assert_equal(n0.getblockcount(), height)
        assert_equal(n1.getblockcount(), height - 1)
        if marked:
            assert_equal({t["hash"]: t["status"] for t in n1.getchaintips()}.get(first), "invalid")
        n0.generate(2)
        tip = n0.getbestblockhash()
        assert self.log_lines(n1, MESSAGE) == []

        self.log.info("Upgraded on the same data directory, node1 checks the block again and follows the chain")
        self.stop_node(1)
        n1.binary = n0.binary
        n1.args[0] = n0.args[0]  # the program is the first argument
        self.start_node(1, self.extra_args[0] + ["-mocktime=%d" % mocktime])
        lines = self.log_lines(n1, MESSAGE)
        if marked:
            assert_equal(len(lines), 1)
            assert first in lines[0] and "at height %d" % height in lines[0], lines[0]
        else:
            assert_equal(lines, [])
        connect_nodes_bi(self.nodes, 0, 1)
        wait_until(lambda: n1.getbestblockhash() == tip, err_msg="node1 follows the chain", timeout=120)
        assert_equal(n1.getblock(first)["confirmations"], 3)

        self.log.info("Once a block was connected with the rules, nothing is checked again at start")
        self.restart_node(1, self.extra_args[0] + ["-mocktime=%d" % mocktime])
        assert_equal(len(self.log_lines(n1, MESSAGE)), 1 if marked else 0)
        assert_equal(n1.getbestblockhash(), tip)


if __name__ == '__main__':
    AssetsV2RefusedTest().main()
