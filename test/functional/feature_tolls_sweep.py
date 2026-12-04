#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""sweepprivkey pays the tolls of the tolled assets it moves, from the key's coins (docs/proposals/tolls.md section 5, G3)."""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class TollsSweepTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        args = ["-assetindex", "-addressindex", "-vbparams=assets_v2:0:999999999999", "-vbparams=tolls:0:999999999999"]
        self.extra_args = [args] * 3

    def confirm(self, n=1):
        self.sync_all()
        self.nodes[0].generate(n)
        self.sync_all()

    def run_test(self):
        owner, wallet, paper = self.nodes
        owner.generate(440)
        self.sync_all()
        for _ in range(40):
            if owner.getblockchaininfo()["bip9_softforks"]["tolls"]["status"] == "active":
                break
            self.confirm(144)
        assert_equal(owner.getblockchaininfo()["bip9_softforks"]["tolls"]["status"], "active")
        holder = owner.getnewaddress()
        owner.issue("TOLLED", 1000, "", "", 0, True, False, "", "", {"toll_amount": Decimal("0.1"), "toll_address": holder})
        self.confirm()

        self.log.info("A key with a tolled asset and too few coins for its toll: refused, nothing sent")
        address = paper.getnewaddress()
        key = paper.dumpprivkey(address)
        owner.transfer("TOLLED", 100, address)
        owner.sendtoaddress(address, 5)
        self.confirm()
        assert_raises_rpc_error(-6, "the tolls of its assets are 10.00", wallet.sweepprivkey, key)

        self.log.info("With enough coins: the toll is paid from the key's coins")
        owner.sendtoaddress(address, 20)
        self.confirm()
        result = wallet.sweepprivkey(key)
        assert_equal(result["tolls"], 10)
        assert_equal(result["assets"], {"TOLLED": 100})
        assert_equal(result["amount"] + result["fee"] + result["tolls"], 25)
        self.confirm()
        assert_equal(wallet.listmyassets("TOLLED")["TOLLED"], 100)
        tx = owner.getrawtransaction(result["txid"], True)
        assert_equal(sum(o["value"] for o in tx["vout"] if o["scriptPubKey"].get("addresses") == [holder] and "asset" not in o["scriptPubKey"]), 10)

        self.log.info("Untolled assets sweep as before")
        address = paper.getnewaddress()
        key = paper.dumpprivkey(address)
        owner.issue("PLAIN", 10, address)
        owner.sendtoaddress(address, 5)
        self.confirm()
        result = wallet.sweepprivkey(key)
        assert "tolls" not in result
        self.confirm()


if __name__ == '__main__':
    TollsSweepTest().main()
