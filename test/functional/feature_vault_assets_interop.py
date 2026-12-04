#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Vault assets ^NAME with the other asset features: tolls (docs/proposals/tolls.md), trade offers and HTLCs
(docs/proposals/asset-offers.md). docs/proposals/vault-assets.md section 12.

- Tolls: a vault name never has a toll (T-1: only root, sub, unique and restricted names do), even when its base asset
  is tolled. Transfers of vault units pay nothing; the base's own transfers still pay.
- Offers: vault units trade like any asset. decodeoffer shows their face value and what melting the quantity pays, and
  warns when the coins side is below it or a holder vote is open.
- HTLCs: vault units can be locked in an HTLC (units on a P2SH base), claimed and refunded; decodehtlc shows what
  melting them pays.

Nodes: node0 issues and makes offers and HTLCs, node1 takes and claims, node2 holds the toll address and mines.
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class VaultAssetsInteropTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [["-assetindex", "-txindex", "-fallbackfee=0.01"] for _ in range(3)]

    def mine(self, n=1):
        self.sync_all()
        while n > 0:  # in pieces, so that no call runs into the RPC timeout on a busy machine
            self.nodes[2].generate(min(n, 50))
            n -= 50
        self.sync_all()

    def units(self, node, name="^TOLLED"):
        return node.listmyassets(name).get(name, 0)

    def pubkey(self, node):
        return node.validateaddress(node.getnewaddress())["pubkey"]

    def received(self):
        return self.nodes[2].getreceivedbyaddress(self.holder, 0)

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.log.info("assets_v2, tolls and vault_assets active; a tolled asset and a vault on it")
        n0.generate(1)
        self.sync_all()
        self.mine(600)
        for _ in range(4):
            n2.sendtoaddress(n0.getnewaddress(), 2000)
            n2.sendtoaddress(n1.getnewaddress(), 2000)
        self.mine()
        forks = n0.getblockchaininfo()["bip9_softforks"]
        assert_equal([forks[f]["status"] for f in ("assets_v2", "tolls", "vault_assets")], ["active"] * 3)
        self.holder = n2.getnewaddress()
        n0.issue("TOLLED", 1000, "", "", 0, True, False, "", "", {"toll_amount": Decimal("0.1"), "toll_address": self.holder})
        self.mine()
        n0.issuevault("^TOLLED", 100, 100, {"zero_remint_by_vote": True, "quorum_min": 1000})
        self.mine()
        assert_equal(n0.getvaultinfo("^TOLLED")["face_value"], 1)

        self.test_tolls()
        self.test_offers()
        self.test_htlcs()

    def test_tolls(self):
        n0, n1, n2 = self.nodes
        self.log.info("Tolls: the base pays, its vault doesn't")
        d = n0.getassetdata("^TOLLED")
        assert d.get("toll_amount", 0) == 0, d
        assert_equal(n0.getassetdata("TOLLED")["toll_amount"], Decimal("0.1"))
        to1 = n1.getnewaddress()
        assert_equal(n0.estimatetransfertoll("^TOLLED", 30, to1)["total_toll"], 0)
        assert_equal(n0.estimatetransfertoll("TOLLED", 30, to1)["total_toll"], 3)
        before = self.received()
        txid = n0.transfer("^TOLLED", 30, to1)[0]
        assert_equal(n0.gettransaction(txid).get("tolls", []), [])
        self.mine()
        assert_equal(self.received(), before)
        assert_equal(self.units(n1), 30)
        # The receiver sends on and melts: still no toll
        txid = n1.transfer("^TOLLED", 5, n0.getnewaddress())[0]
        assert_equal(n1.gettransaction(txid).get("tolls", []), [])
        self.mine()
        n1.meltvault("^TOLLED", 5)
        self.mine()
        assert_equal(self.received(), before)
        # The base itself still pays 0.1 per unit
        txid = n0.transfer("TOLLED", 30, to1)[0]
        assert_equal([(t["asset_name"], t["toll"]) for t in n0.gettransaction(txid)["tolls"]], [("TOLLED", 3)])
        self.mine()
        assert_equal(self.received(), before + 3)
        # A vault name can't be given a toll: not at issue, not by an update
        assert_raises_rpc_error(-8, "bad-asset-toll-none", n0.updatetoll, "^TOLLED", {"toll_amount": 1})
        assert_raises_rpc_error(-8, "only root, sub, unique and restricted assets can have a toll", n0.issue, "^NEWVAULT", 10, "", "", 0, True, False, "", "",
                                {"toll_amount": 1, "toll_address": self.holder})

    def test_offers(self):
        n0, n1, n2 = self.nodes
        self.log.info("Offers: vault units for coins, with face value and melt value")
        made = n0.createoffer({"asset": "^TOLLED", "quantity": 10}, {"coins": 5})
        self.mine()
        d = n1.decodeoffer(made["offer"])
        assert_equal((d["valid"], d["errors"], d["kind"]), (True, [], "sell"))
        assert_equal(d["give"], {"asset": "^TOLLED", "kind": "vault", "quantity": 10, "face_value": 1, "melt_value": 10})
        assert any("melting them pays more" in w for w in d["warnings"]), d["warnings"]
        held = self.units(n1)
        before = self.received()
        taken = n1.takeoffer(made["offer"])
        self.mine()
        assert_equal(self.units(n1), held + 10)
        assert_equal(n1.gettransaction(taken["txid"]).get("tolls", []), [])
        assert_equal(self.received(), before)

        self.log.info("Offers: coins for vault units above face value, no warning; the maker's own vote is shown")
        made = n1.createoffer({"coins": 12}, {"asset": "^TOLLED", "quantity": 10})
        self.mine()
        d = n0.decodeoffer(made["offer"])
        assert_equal(d["want"]["melt_value"], 10)
        assert not any("melting" in w or "voting" in w for w in d["warnings"]), d["warnings"]
        p = n0.proposevaultaction("^TOLLED", {"type": "zero_remint", "amount": 1}, {"snapshot_delay": 0, "duration": 30})
        self.mine()
        d = n0.decodeoffer(made["offer"])
        assert any("are voting until height %d" % p["end_height"] in w for w in d["warnings"]), d["warnings"]
        n0.takeoffer(made["offer"])
        self.mine()
        assert_equal(self.units(n1), held + 20)  # 10 from each offer

    def test_htlcs(self):
        n0, n1, n2 = self.nodes
        self.log.info("HTLCs: vault units locked, claimed with the secret, and refunded after the timeout")
        info = n0.getvaultinfo("^TOLLED")
        held0, held1 = self.units(n0), self.units(n1)
        a = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "blocks": 20, "fund": {"asset": "^TOLLED", "quantity": 5, "coins": "0.5"}})
        self.mine()
        d = n1.decodehtlc(a["script"], a["txid"])
        assert_equal(d["state"], "funded")
        out = [o for o in d["outputs"] if o.get("asset") == "^TOLLED"][0]
        assert_equal((out["quantity"], out["melt_value"]), (5, 5))
        claim = n1.claimhtlc(a["script"], a["secret"], a["txid"])
        self.mine()
        assert_equal(n1.getrawtransaction(claim["txid"], True)["confirmations"], 1)
        assert_equal(self.units(n1), held1 + 5)
        assert_equal(self.units(n0), held0 - 5)

        b = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "blocks": 5, "fund": {"asset": "^TOLLED", "quantity": 2}})
        self.mine()
        assert_equal(self.units(n0), held0 - 7)
        assert_raises_rpc_error(-4, "blocks left", n0.refundhtlc, b["address"])
        self.mine(5)
        n0.refundhtlc(b["address"])
        self.mine()
        assert_equal(self.units(n0), held0 - 5)
        # Nothing of this touched the vault's fund or its supply
        after = n0.getvaultinfo("^TOLLED")
        assert_equal((after["fund"], after["circulating"]), (info["fund"], info["circulating"]))


if __name__ == '__main__':
    VaultAssetsInteropTest().main()
