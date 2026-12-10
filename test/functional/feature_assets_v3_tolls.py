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
        n0.sendtoaddress(n1.getnewaddress(), 100)  # the taker's coin
        made = n0.createoffer({"asset": "ROYAL", "quantity": 10}, {"coins": 20})
        self.mine()
        d = n1.decodeoffer(made["offer"])
        assert_equal((d["can_fill"], d["never_fills"]), (True, []))
        line = [t for t in d["tolls"] if t["asset"] == "ROYAL"][0]
        assert_equal((line["toll_mode"], line["toll_bps"], line["toll_fixed"]), ("percentage", 100, Decimal("0.01")))
        # Section 9, PT-7: a wallet-made offer pays the maker on the script the asset comes from, so the percentage counts
        assert "toll_percent_note" not in line, line
        assert_equal((line["toll_percent"], line["toll"], d["total_toll"]), (Decimal("0.2"), Decimal("0.2"), Decimal("0.2")))
        source_txid, source_vout = d["outpoint"].split(":")
        source_address = n0.getrawtransaction(source_txid, True)["vout"][int(source_vout)]["scriptPubKey"]["addresses"][0]
        taken = n1.takeoffer(made["offer"])
        self.mine()
        assert_equal(self.tx_pays(taken["txid"], holder), amount("0.2"))
        assert_equal(self.tx_pays(taken["txid"], source_address), amount("20"))

        self.log.info("A maker who names another address is told only the floor applies")
        n0.transfer("ROYAL", 10, n0.getnewaddress())
        self.mine()
        named = n0.getnewaddress()
        dry = n0.createoffer({"asset": "ROYAL", "quantity": 10}, {"coins": 20}, {"address": named, "dry_run": True})
        assert any("only the fixed toll and the minimum apply" in w for w in dry["warnings"]), dry  # before signing, as the GUI shows it
        other = n0.createoffer({"asset": "ROYAL", "quantity": 10}, {"coins": 20}, {"address": named})
        assert any("only the fixed toll and the minimum apply" in w for w in other["warnings"]), other
        line = [t for t in n1.decodeoffer(other["offer"])["tolls"] if t["asset"] == "ROYAL"][0]
        assert_equal(line["toll_percent"], 0)
        n0.canceloffer(other["offer"])
        self.mine()

        self.log.info("A taker who sells the asset is paid on the script it comes from, and pays the percentage")
        n0.transfer("ROYAL", 10, n1.getnewaddress())
        self.mine()
        buy = n0.createoffer({"coins": 30}, {"asset": "ROYAL", "quantity": 10})
        self.mine()
        line = [t for t in n1.decodeoffer(buy["offer"])["tolls"] if t["asset"] == "ROYAL"][0]
        assert_equal((line["side"], line["toll_percent"], line["toll"]), ("want", Decimal("0.3"), Decimal("0.3")))
        taken = n1.takeoffer(buy["offer"])
        self.mine()
        assert_equal(self.tx_pays(taken["txid"], holder), amount("0.3"))
        tx = n1.getrawtransaction(taken["txid"], True)
        sources = set()
        for i in tx["vin"]:
            prev = n1.getrawtransaction(i["txid"], True)["vout"][i["vout"]]["scriptPubKey"]
            if prev.get("asset", {}).get("name") == "ROYAL":
                sources.update(prev["addresses"])
        assert_equal(len(sources), 1)
        source = sources.pop()
        assert_equal(self.tx_pays(taken["txid"], source), amount("30"))
        # The asset output holds no coin, so the fee came from a coin input on another address (coin control left it free)
        fee_inputs = []
        for i in tx["vin"]:
            prev = n1.getrawtransaction(i["txid"], True)["vout"][i["vout"]]
            if "asset" not in prev["scriptPubKey"] and prev["value"] > 0:
                fee_inputs.append(prev["scriptPubKey"]["addresses"][0])
        assert fee_inputs and source not in fee_inputs, (fee_inputs, source)

        self.log.info("A taker whose coin for the fee is only on another address than the asset")
        n2_asset = n1.getnewaddress()
        n0.transfer("ROYAL", 5, n2_asset)
        self.mine()
        # every coin of n1 is on addresses without ROYAL; the ROYAL output carries none
        assert all(u["address"] != n2_asset for u in n1.listunspent())
        buy = n0.createoffer({"coins": 15}, {"asset": "ROYAL", "quantity": 5})
        self.mine()
        dry = n1.takeoffer(buy["offer"], {"dry_run": True})
        assert not any("percentage toll" in w for w in dry.get("warnings", [])), dry
        taken = n1.takeoffer(buy["offer"])
        self.mine()
        assert_equal(self.tx_pays(taken["txid"], n2_asset), amount("15"))
        assert_equal(self.tx_pays(taken["txid"], holder), amount("0.15"))

        self.log.info("A taker with the asset split over two addresses: a new address and a warning, before signing")
        a1, a2 = n1.getnewaddress(), n1.getnewaddress()
        n0.transfer("ROYAL", 6, a1)
        n0.transfer("ROYAL", 6, a2)
        self.mine()
        # n1 also still has the 10 it bought above on one address: no address holds 13 alone, the wallet holds 22
        buy = n0.createoffer({"coins": 26}, {"asset": "ROYAL", "quantity": 13})
        self.mine()
        dry = n1.takeoffer(buy["offer"], {"dry_run": True})
        assert any("no one address of the wallet holds enough of it alone" in w for w in dry["warnings"]), dry
        taken = n1.takeoffer(buy["offer"])
        assert any("no one address of the wallet holds enough of it alone" in w for w in taken["warnings"]), taken
        self.mine()
        self.digests_agree()


if __name__ == '__main__':
    AssetsV3TollsTest().main()
