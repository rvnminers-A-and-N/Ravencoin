#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 percentage tolls (PT-1 to PT-9 of docs/proposals/assets-v3.md) on top of the fixed tolls."""

from decimal import Decimal

from test_framework.assets_v3 import COIN, INDEXES, V3Helpers, amount
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class AssetsV3TollsTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEXES, INDEXES + ["-acceptnonstdtxn=0"]]

    def sale(self, name, qty, price, toll, seller, buyer_coin, holder):
        """All the seller's units (qty of them) for the buyer's coin, paid to the seller's address, with this toll"""
        n0 = self.nodes[0]
        units = self.asset_utxos(seller, name)
        assert_equal([u["satoshis"] for u in units], [qty * COIN])
        outputs = {seller: price, n0.getnewaddress(): {"transfer": {name: qty}},
                   n0.getnewaddress(): buyer_coin["amount"] - price - toll - Decimal("0.01")}
        if toll:
            outputs[holder] = toll
        return self.raw([{"txid": units[0]["txid"], "vout": units[0]["outputIndex"]}, {"txid": buyer_coin["txid"], "vout": buyer_coin["vout"]}], outputs)

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        assert_equal(self.status(), "active")
        holder = n1.getnewaddress()

        self.log.info("PT-1, PT-2: issue with a percentage")
        assert_raises_rpc_error(-8, "toll_bps must be from 0 to 1000", n0.issue, "ROYAL", 1000, "", "", 0, True, False, "", "",
                                {"toll_amount": Decimal("0.001"), "toll_address": holder, "toll_bps": 1001})
        assert_raises_rpc_error(-8, "a toll needs toll_amount and toll_address", n0.issue, "ROYAL", 1000, "", "", 0, True, False, "", "",
                                {"toll_bps": 250})
        n0.issue("ROYAL", 1000, "", "", 0, True, False, "", "", {"toll_amount": Decimal("0.001"), "toll_address": holder, "toll_bps": 250})
        self.mine()
        d = n0.getassetdata("ROYAL")
        assert_equal((d["toll_mode"], d["toll_bps"], d["toll_bps_mutable"], d["toll_amount"]), ("percentage", 250, True, Decimal("0.001")))
        issues = [n0.getrawtransaction(t, True) for t in n0.getblock(n0.getbestblockhash())["tx"][1:]]
        assert any(o["scriptPubKey"].get("asset", {}).get("toll_bps") == 250 for tx in issues for o in tx["vout"])

        self.log.info("PT-6: a gift pays the floor")
        seller = n0.getnewaddress()
        txid = n0.transfer("ROYAL", 100, seller)[0]
        assert_equal(self.tx_pays(txid, holder), amount("0.1"))
        buyer = n0.getnewaddress()
        n0.sendtoaddress(buyer, 300)
        self.mine()

        self.log.info("PT-4 to PT-6: a sale pays the percentage of what the seller receives")
        coin = self.coin_utxo(buyer)
        short = self.sale("ROYAL", 100, 100, Decimal("2.49999999"), seller, coin, holder)
        self.refused(short, "bad-txns-toll-insufficient")
        full = self.sale("ROYAL", 100, 100, Decimal("2.5"), seller, coin, holder)
        txid = n0.sendrawtransaction(full)
        self.mine()
        assert_equal(self.tx_pays(txid, holder), amount("2.5"))
        # the node with standard transactions only took it as well
        assert txid in n1.getblock(n1.getbestblockhash())["tx"]
        self.digests_agree()

        self.log.info("PT-3: lower, never raise; fix it")
        assert_raises_rpc_error(None, "bad-asset-toll-raise", n0.updatetoll, "ROYAL", {"toll_bps": 300})
        n0.updatetoll("ROYAL", {"toll_bps": 100})
        self.mine()
        assert_equal(n0.getassetdata("ROYAL")["toll_bps"], 100)
        n0.updatetoll("ROYAL", {"toll_bps_mutable": False})
        self.mine()
        assert_equal(n0.getassetdata("ROYAL")["toll_bps_mutable"], False)
        assert_raises_rpc_error(None, "bad-asset-toll-bps-immutable", n0.updatetoll, "ROYAL", {"toll_bps": 50})

        self.log.info("PT-6: 1 percent now")
        seller = n0.getnewaddress()
        n0.transfer("ROYAL", 50, seller)
        n0.sendtoaddress(buyer, 100)
        self.mine()
        coin = self.coin_utxo(buyer)
        self.refused(self.sale("ROYAL", 50, 40, Decimal("0.39999999"), seller, coin, holder), "bad-txns-toll-insufficient")
        n0.sendrawtransaction(self.sale("ROYAL", 50, 40, Decimal("0.4"), seller, coin, holder))
        self.mine()

        self.log.info("PT-2: a fixed toll keeps its form (no bps), and the percentage can be dropped")
        n0.issue("FIXED", 10, "", "", 0, True, False, "", "", {"toll_amount": 1, "toll_address": holder})
        self.mine()
        d = n0.getassetdata("FIXED")
        assert_equal((d["toll_mode"], d["toll_bps"]), ("fixed", 0))
        n0.issue("DROP", 10, "", "", 0, True, False, "", "", {"toll_amount": 1, "toll_address": holder, "toll_bps": 10})
        self.mine()
        n0.updatetoll("DROP", {"toll_bps": 0})
        self.mine()
        assert_equal(n0.getassetdata("DROP")["toll_mode"], "fixed")
        assert_raises_rpc_error(None, "bad-asset-toll-raise", n0.updatetoll, "DROP", {"toll_bps": 5})
        self.digests_agree()

        self.log.info("estimatetransfertoll shows the floor for a wallet transfer")
        est = n0.estimatetransfertoll("ROYAL", 10, n1.getnewaddress())
        assert est["total_toll"] >= Decimal("0.01")

        self.log.info("decodeoffer shows the percentage terms of a toll and whether the offer can fill")
        made = n0.createoffer({"asset": "ROYAL", "quantity": 10}, {"coins": 20})
        self.mine()
        d = n1.decodeoffer(made["offer"])
        assert_equal((d["can_fill"], d["never_fills"]), (True, []))
        line = [t for t in d["tolls"] if t["asset"] == "ROYAL"][0]
        assert_equal((line["toll_mode"], line["toll_bps"], line["toll_fixed"]), ("percentage", 100, Decimal("0.01")))
        assert line["toll_percent"] in (0, Decimal("0.2")), line
        assert_equal(line["toll"], max(line["toll_fixed"], line["toll_percent"]))


if __name__ == '__main__':
    AssetsV3TollsTest().main()
