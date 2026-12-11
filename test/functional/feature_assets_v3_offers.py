#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 and offers: decodeoffer's never_fills, can_fill and fill_warnings, with offers built by hand where the
wallet would refuse to make them (an expired unique, a locked output)."""

from test_framework.assets_v3 import INDEXES, V3Helpers
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal


class AssetsV3OffersTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEXES, INDEXES]

    def legacy_offer(self, node, outpoint, price):
        """A signed partial (RIP-15): the one input signed SINGLE|ANYONECANPAY, output 0 the price. No envelope, no expiry"""
        raw = node.createrawtransaction([{"txid": outpoint["txid"], "vout": outpoint["vout"], "sequence": 0}], {node.getnewaddress(): price})
        signed = node.signrawtransaction(raw, None, None, "SINGLE|ANYONECANPAY")
        assert signed["complete"], signed
        return signed["hex"]

    def outpoint(self, node, txid, name):
        """The output of txid that holds name"""
        vout = [o["n"] for o in node.getrawtransaction(txid, True)["vout"] if o["scriptPubKey"].get("asset", {}).get("name") == name]
        assert_equal(len(vout), 1)
        return {"txid": txid, "vout": vout[0]}

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        n0.sendtoaddress(n1.getnewaddress(), 1000)
        assert_equal(self.status(), "active")
        n0.issue("SHOW", 1000, "", "", 0, True, False)
        self.mine()

        self.log.info("An offer of a unique that expires before the offer does: a fill warning")
        n0.issueunique("SHOW", ["SEAT"], None, "", "", None, {"expires_in": 30})
        self.mine()
        expiry = n0.getassetdata("SHOW#SEAT")["expiry_height"]
        made = n0.createoffer({"asset": "SHOW#SEAT", "quantity": 1}, {"coins": 5}, {"expiry_blocks": 100})
        self.mine()
        d = n1.decodeoffer(made["offer"])
        assert_equal((d["can_fill"], d["never_fills"]), (True, []))
        assert any("expires at block %d, before the offer does" % expiry in w for w in d["fill_warnings"]), d["fill_warnings"]

        self.log.info("Once it has expired the same offer can never fill, and takeoffer refuses it")
        self.mine(expiry - 1 - n0.getblockcount())
        assert_equal(n0.getassetdata("SHOW#SEAT")["expired"], True)  # for the next block
        d = n1.decodeoffer(made["offer"])
        assert_equal(d["can_fill"], False)
        assert_equal(len(d["never_fills"]), 1)
        assert "expired at block %d" % expiry in d["never_fills"][0], d
        try:
            n1.takeoffer(made["offer"])
            raise AssertionError("an offer of an expired unique was taken")
        except Exception as e:
            assert "expired" in str(e), e

        self.log.info("A hand-built offer of an expired unique: never_fills, can_fill false")
        box_txid = n0.issueunique("SHOW", ["BOX"], None, "", "", None, {"expires_in": 10})[0]
        self.mine()
        box_expiry = n0.getassetdata("SHOW#BOX")["expiry_height"]
        # An offer spends a transfer output (an issue's output is no offer): move it to the maker's own address first
        box_txid = n0.transfer("SHOW#BOX", 1, n0.getnewaddress())[0]
        self.mine()
        box = self.outpoint(n0, box_txid, "SHOW#BOX")
        self.mine(box_expiry - n0.getblockcount())
        offer = self.legacy_offer(n0, box, 3)
        d = n1.decodeoffer(offer)
        assert_equal(d["legacy"], True)
        assert (d["give"].get("asset"), d["can_fill"]) == ("SHOW#BOX", False), d
        assert any("the offered unique expired at block %d" % box_expiry in n for n in d["never_fills"]), d
        try:
            n1.takeoffer(offer)
            raise AssertionError("a hand-built offer of an expired unique was taken")
        except Exception as e:
            assert "expired" in str(e), e

        self.log.info("A hand-built offer of a locked output: a fill warning until the lock's height, then nothing")
        tip = n0.getblockcount()
        to = n0.getnewaddress()
        lock_txid = n0.transfer("SHOW", 10, to, "", 0, "", "", None, None, tip + 20)[0]
        self.mine()
        vout = [o["n"] for o in n0.getrawtransaction(lock_txid, True)["vout"] if o["scriptPubKey"].get("asset", {}).get("not_before") == tip + 20][0]
        locked = {"txid": lock_txid, "vout": vout}
        offer = self.legacy_offer(n0, locked, 7)
        d = n1.decodeoffer(offer)
        assert_equal(d["never_fills"], [])  # no envelope: no expiry the lock could outlast
        assert any("locked until block %d: no take before it" % (tip + 20) in w for w in d["fill_warnings"]), d
        self.mine(tip + 20 - 1 - n0.getblockcount())
        d = n1.decodeoffer(offer)
        assert_equal((d["never_fills"], d["fill_warnings"], d["can_fill"]), ([], [], True))
        n1.takeoffer(offer)
        self.mine()
        assert_equal(n1.listmyassets("SHOW")["SHOW"], 10)

        self.log.info("An offer of a locked output that expires before the lock ends: never_fills")
        tip = n0.getblockcount()
        lock_txid = n0.transfer("SHOW", 5, n0.getnewaddress(), "", 0, "", "", None, None, tip + 50)[0]
        self.mine()
        vout = [o["n"] for o in n0.getrawtransaction(lock_txid, True)["vout"] if o["scriptPubKey"].get("asset", {}).get("not_before") == tip + 50][0]
        try:
            made = n0.createoffer({"asset": "SHOW", "quantity": 5}, {"coins": 5}, {"utxo": {"txid": lock_txid, "vout": vout}, "expiry_height": tip + 30, "setup": False})
        except Exception as e:
            # The wallet may refuse to offer a locked output at all: then it says why
            assert "lock" in str(e).lower(), e
            self.log.info("createoffer refused the locked output: %s" % e)
        else:
            d = n1.decodeoffer(made["offer"])
            assert_equal(d["can_fill"], False)
            assert any("locked until block %d, and the offer expires at block %d" % (tip + 50, tip + 30) in n for n in d["never_fills"]), d


if __name__ == '__main__':
    AssetsV3OffersTest().main()
