#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 activation boundary (AV-1 to AV-5, L3-1 to L3-4 of docs/proposals/assets-v3.md) and reorganisations across it.

Nodes:
  node0  miner, wallet
  node1  same rules; follows
"""

import time
from decimal import Decimal

from test_framework.assets_v3 import CIDV1, COIN, INDEXES, WINDOW, V3Helpers, asset_script, issue_data, name_bytes
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, set_node_times, sync_blocks


class AssetsV3ActivationTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.v3_start = int(time.time()) + 3600
        vb = ["-vbparams=assets_v3:%d:999999999999" % self.v3_start]
        self.extra_args = [INDEXES + vb, INDEXES + vb]

    def lock_tx(self, name, qty, not_before):
        n0 = self.nodes[0]
        outpoint = [o for o in n0.listmyassets(name, True)[name]["outpoints"] if o["amount"] >= qty][0]
        coin = [u for u in n0.listunspent() if u["amount"] > 1][0]
        outputs = {n0.getnewaddress(): {"transferwithmessage": {name: qty, "message": "", "expire_time": 0, "not_before": not_before}},
                   n0.getnewaddress(): coin["amount"] - Decimal("0.01")}
        if outpoint["amount"] > qty:
            outputs[n0.getnewaddress()] = {"transfer": {name: outpoint["amount"] - qty}}
        return self.raw([{"txid": outpoint["txid"], "vout": outpoint["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}], outputs)

    def consumable_issue_tx(self, name):
        n0 = self.nodes[0]
        coin = [u for u in n0.listunspent() if u["amount"] > 600][0]
        base = self.script(n0.getnewaddress())
        burn = self.script(n0.getburnaddresses()["issue_asset"])
        vouts = [(500 * COIN, burn), (int(coin["amount"] * COIN) - 501 * COIN, self.script(n0.getnewaddress())),
                 (0, asset_script(base, b"o" + name_bytes(name + "!"))),
                 (0, asset_script(base, issue_data(name, 10 * COIN, 0, 0x21)))]
        return self.raw_with_outputs([coin], vouts)

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        assert_equal(self.status("assets_v2"), "active")
        assert_equal(self.status("tolls"), "active")
        assert_equal(self.status(), "defined")
        n0.issue("PRE", 1000, "", "", 0, True, False)
        self.mine()

        self.log.info("AV-3, L3-1: before activation the calls and the forms are refused")
        assert_raises_rpc_error(-32600, "assets_v3 is not active", n0.issue, "EARLY", 1, "", "", 0, True, False, "", "", {"consumable": True})
        assert_raises_rpc_error(-32600, "assets_v3 is not active", n0.issue, "EARLY", 1, "", "", 0, True, False, "", "",
                                {"toll_amount": 1, "toll_address": n1.getnewaddress(), "toll_bps": 10})
        assert_raises_rpc_error(-32600, "assets_v3 is not active", n0.consume, "PRE", 1)
        assert_raises_rpc_error(-32600, "assets_v3 is not active", n0.transfer, "PRE", 1, n1.getnewaddress(), "", 0, "", "", 10000)
        assert_raises_rpc_error(-32600, "assets_v3 is not active", n0.transfer, "PRE", 1, n1.getnewaddress(), CIDV1)
        assert_raises_rpc_error(None, "assets-v3-not-active", n0.transfer, "PRE", 1, n0.getburnaddresses()["consume_address"])
        assert_equal(n0.getassetdata("PRE")["consumable"], False)

        early_q = self.consumable_issue_tx("RAWQ")
        self.refused(early_q, "assets-v3-not-active", "bad-asset-v2-payload")

        # L3-1, NB-7: a lock on P2PKH before activation is not relayed, and a block takes it with the old meaning
        early_lock = self.lock_tx("PRE", 10, n0.getblockcount() + 1000)
        assert_raises_rpc_error(-26, "assets-v3-not-active", n0.sendrawtransaction, early_lock)
        assert_equal(self.submit([early_lock]), None)
        sync_blocks(self.nodes)
        assert_equal(n1.getbestblockhash(), n0.getbestblockhash())

        self.log.info("AV-2: activation")
        mocktime = self.v3_start + 60
        while True:
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if self.status() == "locked_in":
                break
            self.mine(left)
            mocktime += left
        self.mine(left - 1)
        assert_equal(self.status(), "locked_in")
        assert_raises_rpc_error(-26, "assets-v3-not-active", n0.sendrawtransaction, self.lock_tx("PRE", 5, n0.getblockcount() + 1000))
        assert_equal(self.submit([]), None)  # the last block without assets_v3 rules
        sync_blocks(self.nodes)
        assert_equal(self.status(), "active")
        activation_hash = n0.getbestblockhash()
        activation_height = n0.getblockcount()

        self.log.info("AV-4: the lock made before activation doesn't count")
        early_lock_txid = n0.decoderawtransaction(early_lock)["txid"]
        vout = [o["n"] for o in n0.getrawtransaction(early_lock_txid, True)["vout"] if o["scriptPubKey"].get("asset", {}).get("amount") == 10][0]
        coin = [u for u in n0.listunspent() if u["amount"] > 1][0]
        spend = self.raw([{"txid": early_lock_txid, "vout": vout}, {"txid": coin["txid"], "vout": coin["vout"]}],
                         {n1.getnewaddress(): {"transfer": {"PRE": 10}}, n0.getnewaddress(): coin["amount"] - Decimal("0.01")})
        n0.sendrawtransaction(spend)
        self.mine()

        self.log.info("After activation the forms are taken")
        rawq_txid = n0.sendrawtransaction(self.consumable_issue_tx("RAWQ"))  # early_q's coin went to later transactions
        n0.issue("LATE", 10, "", "", 0, True, False, "", "", {"consumable": True})
        self.mine()
        assert_equal(n0.getassetdata("RAWQ")["consumable"], True)
        assert_equal(n0.getassetdata("LATE")["consumable"], True)
        n0.consume("RAWQ", 1)
        self.mine()
        assert_equal(n0.getassetdata("RAWQ")["consumed_total"], 1)
        self.digests_agree()

        self.log.info("L3-3: a reorganisation across activation drops what needs assets_v3 from the mempool")
        lock_txid = n0.sendrawtransaction(self.lock_tx("PRE", 5, n0.getblockcount() + 100))
        assert lock_txid in n0.getrawmempool()
        for n in self.nodes:
            n.invalidateblock(activation_hash)
        assert_equal(n0.getblockcount(), activation_height - 1)
        assert_equal(self.status(), "locked_in")
        mempool = n0.getrawmempool()
        assert lock_txid not in mempool
        assert rawq_txid not in mempool
        assert "RAWQ" not in [a for a in n0.listassets("*")]

        self.log.info("DB-2: and back")
        for n in self.nodes:
            n.reconsiderblock(activation_hash)
        sync_blocks(self.nodes)
        assert_equal(self.status(), "active")
        assert_equal(n0.getassetdata("RAWQ")["consumed_total"], 1)
        self.mine()
        self.digests_agree()


if __name__ == '__main__':
    AssetsV3ActivationTest().main()
