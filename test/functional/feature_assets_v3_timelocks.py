#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 asset timelocks: expiring uniques (EX-1 to EX-8) and "not before" outputs (NB-1 to NB-8)."""

from decimal import Decimal

from test_framework.assets_v3 import COIN, INDEXES, V3Helpers, amount
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class AssetsV3TimelocksTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEXES, INDEXES]

    def spend_raw(self, node, outpoint, name, qty, to_address, extra_outputs=None):
        coin = [u for u in node.listunspent() if u["amount"] > 1][0]
        outputs = {to_address: {"transfer": {name: qty}}, node.getnewaddress(): coin["amount"] - Decimal("0.01")}
        outputs.update(extra_outputs or {})
        return self.raw([{"txid": outpoint["txid"], "vout": outpoint["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}], outputs, node)

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        n0.sendtoaddress(n1.getnewaddress(), 1000)
        assert_equal(self.status(), "active")
        burn = n0.getburnaddresses()
        n0.issue("EVENT", 1000, "", "", 0, True, False)
        self.mine()

        self.log.info("EX-1 to EX-3: an expiring unique costs by its duration")
        txid = n0.issueunique("EVENT", ["A"], None, "", "", None, {"expires_in": 20, "metadata_mutable": True})[0]
        height = n0.getblockcount() + 1
        assert_equal(self.tx_pays(txid, burn["issue_unique_asset"]), 5000000)  # max(5 / 100, 5 x 20 / 525600)
        txid = n0.issueunique("EVENT", ["YEAR"], None, "", "", None, {"expires_in": 600000})[0]
        assert_equal(self.tx_pays(txid, burn["issue_unique_asset"]), 5 * COIN)
        txid = n0.issueunique("EVENT", ["HALF"], None, "", "", None, {"expires_in": 52560, "consumable": True})[0]
        assert_equal(self.tx_pays(txid, burn["issue_unique_asset"]), COIN // 2)
        self.mine()
        d = n0.getassetdata("EVENT#A")
        assert_equal((d["expiry_height"], d["expired"]), (height + 20, False))
        assert "expiry_height" not in n0.getassetdata("EVENT")
        assert_raises_rpc_error(-8, "expires_in", n0.issueunique, "EVENT", ["B"], None, "", "", None, {"expires_in": 0})
        # EX-1: not for other types (raw Q with the flag is refused: bad-asset-v3-expiry, in the unit tests)
        assert_raises_rpc_error(-8, "bad-asset-v3-expiry", n0.issue, "NOTUNIQUE", 1, "", "", 0, False, False, "", "", {"expires_in": 5})

        self.log.info("EX-4: before expiry a unique moves freely")
        n0.transfer("EVENT#A", 1, n1.getnewaddress())
        n0.issueunique("EVENT", ["C"], None, "", "", None, {"expires_in": 30, "consumable": True})
        self.mine()
        n0.transfer("EVENT#C", 1, n1.getnewaddress())
        self.mine()
        expiry = n0.getassetdata("EVENT#A")["expiry_height"]
        self.mine(expiry - 1 - n0.getblockcount())
        assert_equal(n0.getassetdata("EVENT#A")["expired"], True)  # for the next block

        self.log.info("EX-4: expired: only burn or consume")
        outpoint = n1.listmyassets("EVENT#A", True)["EVENT#A"]["outpoints"][0]
        self.refused(self.spend_raw(n1, outpoint, "EVENT#A", 1, n0.getnewaddress()), "bad-txns-asset-expired")
        assert_raises_rpc_error(None, "bad-txns-asset-expired", n1.transfer, "EVENT#A", 1, n0.getnewaddress())
        # EX-6: no update of an expired unique
        assert_raises_rpc_error(None, "bad-txns-asset-expired", n0.updatemetadata, "EVENT#A", "", "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E")
        # to the global burn address: yes
        n1.transfer("EVENT#A", 1, burn["global_burn_address"])
        self.mine()
        assert "EVENT#A" not in n1.listmyassets()
        # consumable and expired: consume
        self.mine(n0.getassetdata("EVENT#C")["expiry_height"] - 1 - n0.getblockcount())
        n1.consume("EVENT#C", 1)
        self.mine()
        assert_equal(n0.getassetdata("EVENT#C")["consumed_total"], 1)
        self.digests_agree()

        self.log.info("NB-1, NB-3: a transfer with a lock")
        tip = n0.getblockcount()
        assert_raises_rpc_error(-8, "not_before must be above", n0.transfer, "EVENT", 10, n1.getnewaddress(), "", 0, "", "", None, None, tip + 1)
        # not_before is the tenth argument: a height in the eighth place (expected_address) is no lock
        assert_raises_rpc_error(-8, "expected_address and replaceable", n0.transfer, "EVENT", 10, n1.getnewaddress(), "", 0, "", "", tip + 10)
        to = n1.getnewaddress()
        lock_txid = n0.transfer("EVENT", 10, to, "", 0, "", "", None, None, tip + 10)[0]
        decoded = n0.getrawtransaction(lock_txid, True)
        assert any(o["scriptPubKey"].get("asset", {}).get("not_before") == tip + 10 for o in decoded["vout"])
        self.mine()
        locked = n1.listlockedassets()
        assert_equal([(e["asset"], e["amount"], e["not_before"]) for e in locked], [("EVENT", 10, tip + 10)])

        self.log.info("NB-4: not before its height")
        assert_raises_rpc_error(None, None, n1.transfer, "EVENT", 10, n0.getnewaddress())  # the wallet doesn't select it
        outpoint = {"txid": lock_txid, "vout": locked[0]["vout"]}
        early = self.spend_raw(n1, outpoint, "EVENT", 10, n0.getnewaddress())
        self.refused(early, "bad-txns-asset-locked")
        self.mine(tip + 10 - 1 - n0.getblockcount())  # the next block is at the lock height
        assert_equal(n1.listlockedassets(), [])
        n1.sendrawtransaction(early)
        self.mine()
        self.digests_agree()

        self.log.info("NB-3: a lock at or below the block's height is refused")
        n0.transfer("EVENT", 20, n1.getnewaddress())
        self.mine()
        outpoint = n1.listmyassets("EVENT", True)["EVENT"]["outpoints"][0]
        coin = [u for u in n1.listunspent() if u["amount"] > 1][0]
        next_height = n1.getblockcount() + 1
        bad = self.raw([{"txid": outpoint["txid"], "vout": outpoint["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}],
                       {n0.getnewaddress(): {"transferwithmessage": {"EVENT": outpoint["amount"], "message": "", "expire_time": 0,
                                                                     "not_before": next_height}},
                        n1.getnewaddress(): coin["amount"] - Decimal("0.01")}, n1)
        self.refused(bad, "bad-asset-v3-lock-height")

        self.log.info("NB, DB-3: undo of a locked output")
        lock_txid = n0.transfer("EVENT", 5, n1.getnewaddress(), "", 0, "", "", None, None, n0.getblockcount() + 50)[0]
        block = self.mine()[0]
        assert_equal(len(n1.listlockedassets()), 1)
        n0.invalidateblock(block)
        n1.invalidateblock(block)
        assert lock_txid in n0.getrawmempool()
        n0.reconsiderblock(block)
        n1.reconsiderblock(block)
        assert_equal(len(n1.listlockedassets()), 1)
        self.digests_agree()


if __name__ == '__main__':
    AssetsV3TimelocksTest().main()
