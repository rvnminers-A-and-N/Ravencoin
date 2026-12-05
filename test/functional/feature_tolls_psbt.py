#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Tolls through the PSBT funding and out of a token-controlled address (docs/proposals/tolls.md section 5, G3).

- walletcreatefundedpsbt adds and funds the toll outputs; change of a tolled asset goes back to its scripts for free;
- a tolled asset leaves a token-controlled address with its toll: spendassetauth alone, and createassetauthtx signed as
  a PSBT (converttopsbt, walletprocesspsbt, finalizepsbt).
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal


class TollsPSBTTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        args = ["-assetindex", "-txindex", "-fallbackfee=0.01", "-vbparams=assets_v2:0:999999999999", "-vbparams=tolls:0:999999999999"]
        self.extra_args = [args] * 2

    def mine(self, n=1):
        self.sync_all()
        self.nodes[0].generate(n)
        self.sync_all()

    def paid(self, hextx):
        tx = self.nodes[0].decoderawtransaction(hextx)
        return sum(o["value"] for o in tx["vout"] if o["scriptPubKey"].get("addresses") == [self.holder] and "asset" not in o["scriptPubKey"])

    def run_test(self):
        n0, n1 = self.nodes
        n0.generate(432)
        for _ in range(40):
            if n0.getblockchaininfo()["bip9_softforks"]["tolls"]["status"] == "active":
                break
            n0.generate(144)
        self.sync_all()
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["tolls"]["status"], "active")
        self.holder = n1.getnewaddress()
        n0.issue("TOLLED", 1000, "", "", 0, True, False, "", "", {"toll_amount": Decimal("0.1"), "toll_address": self.holder})
        self.mine()

        self.log.info("walletcreatefundedpsbt: the toll output is added and funded, change goes back for free")
        dest = n1.getnewaddress()
        funded = n0.walletcreatefundedpsbt([], {dest: {"transfer": {"TOLLED": 30}}})
        assert_equal(funded["tolls"], 3)
        summary = n0.decodepsbt(funded["psbt"])["summary"]
        assert_equal([(t["asset"], t["toll"], t["holder"]) for t in summary["tolls"]], [("TOLLED", 3, self.holder)])
        assert_equal([o.get("address") for o in summary["outputs"] if o.get("toll")], [self.holder])
        assert not any("toll" in w for w in summary["warnings"]), summary["warnings"]
        # without the toll output: decodepsbt warns
        bare = n0.createpsbt([{"txid": i["txid"], "vout": i["vout"]} for i in n0.decodepsbt(funded["psbt"])["tx"]["vin"]],
                             [{o["scriptPubKey"]["addresses"][0]: o["value"]} for o in n0.decodepsbt(funded["psbt"])["tx"]["vout"]
                              if "asset" not in o["scriptPubKey"] and o["scriptPubKey"]["addresses"] != [self.holder]] + [{dest: {"transfer": {"TOLLED": 30}}}])
        bare = n0.utxoupdatepsbt(bare)
        assert any("The toll to %s is 3.00" % self.holder in w for w in n0.decodepsbt(bare)["summary"]["warnings"])
        final = n0.finalizepsbt(n0.walletprocesspsbt(funded["psbt"])["psbt"])
        assert final["complete"]
        assert_equal(self.paid(final["hex"]), 3)
        n0.sendrawtransaction(final["hex"])
        self.mine()
        assert_equal(n1.listassetbalancesbyaddress(dest)["TOLLED"], 30)
        assert_equal(n0.listmyassets("TOLLED")["TOLLED"], 970)

        self.log.info("Out of a token-controlled address: spendassetauth pays the toll")
        tca = n0.addassetauthaddress(1, ["TOLLED!"])["address"]
        n0.transfer("TOLLED", 100, tca)
        n0.sendtoaddress(tca, 10)
        self.mine()
        dest = n1.getnewaddress()
        spent = n0.spendassetauth(tca, {dest: {"transfer": {"TOLLED": 20}}})
        assert_equal(spent["tolls"], 2)
        self.mine()
        assert_equal(n1.listassetbalancesbyaddress(dest)["TOLLED"], 20)
        assert_equal(n1.getreceivedbyaddress(self.holder), 3 + 10 + 2)  # PSBT, to the address (a new script), out of it

        self.log.info("Out of a token-controlled address by PSBT: createassetauthtx, converttopsbt, walletprocesspsbt")
        dest = n1.getnewaddress()
        tx = n0.createassetauthtx(tca, {dest: {"transfer": {"TOLLED": 5}}})
        assert_equal(tx["tolls"], Decimal("0.5"))
        psbt = n0.converttopsbt(tx["hex"], True)
        psbt = n0.utxoupdatepsbt(psbt)
        psbt = n0.walletprocesspsbt(psbt, True, "ALL", True, False, True)["psbt"]  # allow_assetauth: the owner token signs
        final = n0.finalizepsbt(psbt)
        assert final["complete"], final
        assert_equal(self.paid(final["hex"]), Decimal("0.5"))
        n0.sendrawtransaction(final["hex"])
        self.mine()
        assert_equal(n1.listassetbalancesbyaddress(dest)["TOLLED"], 5)


if __name__ == '__main__':
    TollsPSBTTest().main()
