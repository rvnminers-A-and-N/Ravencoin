#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""getkawpowhash and the pool calls: getblocktemplate's pprpcheader/pprpcepoch and pprpcsb.

Regtest switches to KAWPOW at a time far ahead (3582830167), so the node runs with a mock time after it.
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, sync_blocks

KAWPOW_TIME = 3582830167 + 3600


class KawpowPoolTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2  # getblocktemplate wants a peer
        self.extra_args = [["-mocktime=%d" % KAWPOW_TIME]] * 2

    def search(self, header_hash, height, target, hit=True):
        """What a miner does: the first nonce whose hash meets the target (or, with hit False, misses it), and its mix"""
        for nonce in range(0, 10000):
            result = self.nodes[0].getkawpowhash(header_hash, "00", "%x" % nonce, height, target)
            if (result["meets_target"] == "true") == hit:
                return nonce, result["mix_hash"]
        raise AssertionError("no nonce")

    def run_test(self):
        node = self.nodes[0]
        node.generate(10)
        assert node.getblock(node.getbestblockhash())["time"] >= 3582830167

        self.log.info("getkawpowhash: the result of a header hash, a nonce and a height")
        header = "11" * 32
        result = node.getkawpowhash(header, "00", "1a", 5)
        assert_equal(sorted(result), ["digest", "info", "mix_hash", "result"])
        assert_equal(result["result"], "false")
        # with the mix hash worked out, and a target (also by name)
        checked = node.getkawpowhash(header_hash=header, mix_hash=result["mix_hash"], nonce="1a", height=5, target="ff" * 32)
        assert_equal((checked["result"], checked["meets_target"], checked["digest"]), ("true", "true", result["digest"]))
        assert_equal(node.getkawpowhash(header, result["mix_hash"], "1a", 5, "00" * 32)["meets_target"], "false")
        assert_raises_rpc_error(-32602, "Invalid nonce hex string", node.getkawpowhash, header, "00", "xyz", 5)

        self.log.info("A pool that uses the node's coinbase: pprpcheader, pprpcepoch and pprpcsb")
        self.restart_node(0, self.extra_args[0] + ["-miningaddress=" + node.getnewaddress()])
        node = self.nodes[0]
        connect_nodes_bi(self.nodes, 0, 1)
        for _ in range(2):
            tmpl = node.getblocktemplate()
            assert_equal(tmpl["pprpcepoch"], 0)
            header_hash = tmpl["pprpcheader"]
            nonce, mix = self.search(header_hash, tmpl["height"], tmpl["target"], hit=False)
            assert_raises_rpc_error(-22, "does not solve the boundary", node.pprpcsb, header_hash, mix, "%x" % nonce)
            nonce, mix = self.search(header_hash, tmpl["height"], tmpl["target"])
            assert_raises_rpc_error(-32602, "header hash not found", node.pprpcsb, "22" * 32, mix, "%x" % nonce)
            assert_raises_rpc_error(-32602, "Invalid hex nonce", node.pprpcsb, header_hash, mix, "xyz")
            assert_equal(node.getblockcount(), tmpl["height"] - 1)
            assert_equal(node.pprpcsb(header_hash, mix, "%x" % nonce), True)
            assert_equal(node.getblockcount(), tmpl["height"])
            assert_equal(node.pprpcsb(header_hash, mix, "%x" % nonce), "duplicate")
            sync_blocks(self.nodes)
            for n in self.nodes:
                n.setmocktime(KAWPOW_TIME + 60 * (tmpl["height"] + 1))


if __name__ == '__main__':
    KawpowPoolTest().main()
