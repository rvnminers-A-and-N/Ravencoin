#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 consumable assets (CS-1 to CS-12 of docs/proposals/assets-v3.md): issue, consume, supply, events, undo."""

from decimal import Decimal

from test_framework.assets_v3 import CIDV1, INDEXES, V3Helpers
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi


class AssetsV3ConsumableTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEXES, INDEXES]

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        assert_equal(self.status(), "active")
        burn = n0.getburnaddresses()
        consume_address = burn["consume_address"]
        assert_equal(consume_address, "n1ConsumeAssetXXXXXXXXXXXXXXZKnv8u")

        self.log.info("CS-1: issue a consumable asset")
        n0.issue("TICKET", 100, "", "", 0, True, False, "", "", {"consumable": True})
        n0.issue("PLAIN", 100, "", "", 0, True, False, "", "", {"version": 2})
        self.mine()
        d = n0.getassetdata("TICKET")
        assert_equal((d["consumable"], d["consumed_total"], d["circulating"]), (True, 0, 100))
        assert_equal(n0.getassetdata("PLAIN")["consumable"], False)
        issues = [n0.getrawtransaction(t, True) for t in n0.getblock(n0.getbestblockhash())["tx"][1:]]
        assert any(o["scriptPubKey"].get("asset", {}).get("consumable") for tx in issues for o in tx["vout"])

        self.log.info("CS-4, CS-6: consume; supply and events")
        txid = n0.consume("TICKET", 10)
        self.mine()
        d = n0.getassetdata("TICKET")
        assert_equal((d["consumed_total"], d["circulating"], d["amount"]), (10, 90, 100))
        txid2 = n0.consume("TICKET", 5, CIDV1)
        self.mine()
        consume_block = n0.getbestblockhash()
        assert_equal(n0.getassetdata("TICKET")["consumed_total"], 15)
        events = n1.listassetconsumptions("TICKET")
        assert_equal([(e["txid"], e["amount"]) for e in events], [(txid, 10), (txid2, 5)])
        assert_equal(events[1]["memo"], CIDV1)
        assert_equal(len(n1.listassetconsumptions("TICKET", 1, -1)), 1)
        decoded = n0.getrawtransaction(txid2, True)
        assert any(o["scriptPubKey"].get("asset", {}).get("message") == CIDV1 for o in decoded["vout"])
        # the consume address holds them for good: nobody's balance
        assert_equal(n0.listmyassets("TICKET")["TICKET"], 85)
        self.digests_agree()

        self.log.info("CS-4: a non-consumable asset can't go to the consume address")
        assert_raises_rpc_error(-8, "asset is not consumable", n0.consume, "PLAIN", 1)
        assert_raises_rpc_error(None, "bad-asset-v3-not-consumable", n0.transfer, "PLAIN", 1, consume_address)
        utxo = n0.listmyassets("PLAIN", True)["PLAIN"]["outpoints"][0]
        coin = [u for u in n0.listunspent() if u["amount"] > 10][0]
        bad = self.raw([{"txid": utxo["txid"], "vout": utxo["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}],
                       {consume_address: {"transfer": {"PLAIN": 1}}, n0.getnewaddress(): {"transfer": {"PLAIN": utxo["amount"] - 1}},
                        n0.getnewaddress(): coin["amount"] - Decimal("0.01")})
        self.refused(bad, "bad-asset-v3-not-consumable")

        self.log.info("CS-6: undo of a consumption")
        n0.invalidateblock(consume_block)
        assert_equal(n0.getassetdata("TICKET")["consumed_total"], 10)
        assert_equal(n0.getassetdata("TICKET")["circulating"], 90)
        n0.reconsiderblock(consume_block)
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())
        assert_equal(n0.getassetdata("TICKET")["consumed_total"], 15)
        self.digests_agree()

        self.log.info("DB-1: consumed_total survives a restart")
        self.restart_node(1, INDEXES)
        connect_nodes_bi(self.nodes, 0, 1)
        assert_equal(self.nodes[1].getassetdata("TICKET")["consumed_total"], 15)
        n1 = self.nodes[1]
        self.digests_agree()

        self.log.info("CS-2: consumable can be cleared, never set again")
        n0.updatemetadata("TICKET", "", "", "", {"consumable": False})
        self.mine()
        assert_equal(n0.getassetdata("TICKET")["consumable"], False)
        assert_equal(n0.getassetdata("TICKET")["consumed_total"], 15)  # kept
        assert_raises_rpc_error(-8, "asset is not consumable", n0.consume, "TICKET", 1)
        assert_raises_rpc_error(None, "bad-asset-v2-flag", n0.updatemetadata, "TICKET", "", "", "", {"consumable": True})

        self.log.info("CS-1: consumable sub and unique assets; not for qualifiers")
        n0.issue("TICKET2", 10, "", "", 0, True, False, "", "", {"consumable": True})
        self.mine()
        n0.issue("TICKET2/SUB", 10, "", "", 0, True, False, "", "", {"consumable": True})
        n0.issueunique("TICKET2", ["ONE"], None, "", "", None, {"consumable": True})
        self.mine()
        n0.consume("TICKET2/SUB", 1)
        n0.consume("TICKET2#ONE", 1)
        self.mine()
        assert_equal(n0.getassetdata("TICKET2/SUB")["consumed_total"], 1)
        assert_equal(n0.getassetdata("TICKET2#ONE")["consumed_total"], 1)
        assert_equal(n0.getassetdata("TICKET2#ONE")["circulating"], 0)
        self.digests_agree()


if __name__ == '__main__':
    AssetsV3ConsumableTest().main()
