#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Tolls through the PSBT funding, offers and HTLCs (docs/proposals/tolls.md section 5, gaps G3 and G4).

- walletcreatefundedpsbt adds the toll outputs and funds them; change of a tolled asset goes back to its scripts;
- createoffer warns that the taker pays the toll; takeoffer pays it on a sell (what the taker receives) and on a buy (what
  he sends to the maker);
- createhtlc pays the toll when it locks the asset in; claimhtlc and refundhtlc pay none (G4).

Nodes: node0 issues and trades, node1 trades and holds the toll address, node2 mines.
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_greater_than

COIN = 100000000


class TollsOffersTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        args = ["-assetindex", "-txindex", "-fallbackfee=0.01", "-vbparams=assets_v2:0:999999999999", "-vbparams=tolls:0:999999999999"]
        self.extra_args = [args] * 3

    def mine(self, n=1):
        self.sync_all()
        self.nodes[2].generate(n)
        self.sync_all()

    def paid(self, txid, address):
        tx = self.nodes[0].getrawtransaction(txid, True)
        return sum(o["value"] for o in tx["vout"] if o["scriptPubKey"].get("addresses") == [address] and "asset" not in o["scriptPubKey"])

    def hex_paid(self, hextx, address):
        tx = self.nodes[0].decoderawtransaction(hextx)
        return sum(o["value"] for o in tx["vout"] if o["scriptPubKey"].get("addresses") == [address] and "asset" not in o["scriptPubKey"])

    def pubkey(self, node):
        return node.validateaddress(node.getnewaddress())["pubkey"]

    def run_test(self):
        n0, n1, n2 = self.nodes
        n2.generate(432)
        self.sync_all()
        for node in (n0, n1):
            for _ in range(4):
                n2.sendtoaddress(node.getnewaddress(), 2000)
        self.mine()
        for _ in range(40):
            forks = n0.getblockchaininfo()["bip9_softforks"]
            if forks["assets_v2"]["status"] == "active" and forks["tolls"]["status"] == "active":
                break
            self.mine(144)
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["tolls"]["status"], "active")
        self.holder = n1.getnewaddress()
        n0.issue("TOLLED", 1000, "", "", 0, True, False, "", "", {"toll_amount": Decimal("0.1"), "toll_address": self.holder})
        self.mine()

        self.log.info("walletcreatefundedpsbt: the toll output is added and funded, change goes back for free")
        dest = n1.getnewaddress()
        funded = n0.walletcreatefundedpsbt([], {dest: {"transfer": {"TOLLED": 30}}})
        assert_equal(funded["tolls"], 3)
        processed = n0.walletprocesspsbt(funded["psbt"])
        final = n0.finalizepsbt(processed["psbt"])
        assert final["complete"]
        assert_equal(self.hex_paid(final["hex"], self.holder), 3)
        txid = n0.sendrawtransaction(final["hex"])
        self.mine()
        assert_equal(n1.listassetbalancesbyaddress(dest)["TOLLED"], 30)
        assert_equal(n0.listmyassets("TOLLED")["TOLLED"], 970)
        assert_equal(self.paid(txid, self.holder), 3)

        self.log.info("createoffer warns; takeoffer of a sell pays the toll of what the taker receives")
        made = n0.createoffer({"asset": "TOLLED", "quantity": 10}, {"coins": 25})
        assert any("toll" in w and "whoever takes the offer pays it" in w for w in made["warnings"]), made["warnings"]
        if "setup_txid" in made:
            # the setup moves the units to a new address of the maker: a toll as for any transfer to a new script
            assert_equal(made.get("setup_tolls", 0), 1)
        self.mine()
        preview = n1.takeoffer(made["offer"], {"dry_run": True})
        assert_equal(preview["tolls"], 1)
        decoded = n1.decodeoffer(made["offer"])
        assert_equal((decoded["tolls_deployed"], decoded["total_toll"]), (True, 1))
        assert_equal(len(decoded["tolls"]), 1)
        line = decoded["tolls"][0]
        assert_equal((line["side"], line["asset"], line["quantity"], line["toll_fee"], line["toll"], line["paid_by"]),
                     ("give", "TOLLED", 10, Decimal("0.1"), 1, "taker"))
        assert_equal(line["toll_address"], self.holder)
        taken = n1.takeoffer(made["offer"])
        assert_equal(taken["tolls"], 1)
        self.mine()
        assert_equal(self.paid(taken["txid"], self.holder), 1)
        assert_equal(n1.listmyassets("TOLLED")["TOLLED"], 40)

        self.log.info("takeoffer of a buy: the taker pays the toll of what he sends the maker")
        made = n1.createoffer({"coins": 30}, {"asset": "TOLLED", "quantity": 5})
        assert any("toll" in w for w in made["warnings"])
        self.mine()
        decoded = n0.decodeoffer(made["offer"])
        assert_equal([(t["side"], t["toll"]) for t in decoded["tolls"]], [("want", Decimal("0.5"))])
        taken = n0.takeoffer(made["offer"])
        assert_equal(taken["tolls"], Decimal("0.5"))
        self.mine()
        assert_equal(self.paid(taken["txid"], self.holder), Decimal("0.5"))
        assert_equal(n1.listmyassets("TOLLED")["TOLLED"], 45)

        for template in ("evrlight", "sisyphus"):
            self.log.info("HTLC (%s): locking the asset in pays the toll, the claim pays none (G4)" % template)
            made = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "template": template, "blocks": 50,
                                  "fund": {"asset": "TOLLED", "quantity": 20, "coins": 1}})
            assert_equal(made["tolls"], 2)
            self.mine()
            assert_equal(self.paid(made["txid"], self.holder), 2)
            claim = n1.claimhtlc(made["script"], made["secret"], made["txid"])
            assert "tolls" not in claim
            self.mine()
            assert_equal(self.paid(claim["txid"], self.holder), 0)
            assert_equal(n1.listmyassets("TOLLED")["TOLLED"], 65 if template == "evrlight" else 85)

        self.log.info("HTLC refund: free as well")
        made = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "blocks": 5, "fund": {"asset": "TOLLED", "quantity": 7}})
        assert_equal(made["tolls"], Decimal("0.7"))
        self.mine(7)
        before = n0.listmyassets("TOLLED")["TOLLED"]
        refund = n0.refundhtlc(made["script"], made["txid"])
        assert "tolls" not in refund
        self.mine()
        assert_equal(self.paid(refund["txid"], self.holder), 0)
        assert_equal(n0.listmyassets("TOLLED")["TOLLED"], before + 7)
        assert_greater_than(n1.getreceivedbyaddress(self.holder), 0)


if __name__ == '__main__':
    TollsOffersTest().main()
