#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Test that a reward is checked against and paid by the wallet that asks for it, not by the first one."""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

UNDER_WAY, COMPLETE, LOW_FUNDS = 1, 2, 3


class RewardsMultiwalletTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [["-assetindex", "-minrewardheight=5", "-wallet=w1", "-wallet=w2"]]

    def listed(self, amount):
        entries = [d for d in self.w1.listdistributions() if d["gross_distribution_amount"] == amount]
        assert_equal(len(entries), 1)
        return entries[0]

    def run_test(self):
        self.w1 = self.nodes[0].get_wallet_rpc("w1")
        self.w2 = self.nodes[0].get_wallet_rpc("w2")
        w1, w2 = self.w1, self.w2
        w1.generate(440)
        w1.sendtoaddress(w2.getnewaddress(), 3000)
        w1.generate(1)
        holder = w1.getnewaddress()
        w1.issue("HOLD", 100, holder)
        w2.issue("PAY", 1000)
        w1.generate(1)
        height = w1.getblockcount() + 1
        w1.requestsnapshot("HOLD", height)
        w1.generate(6)

        self.log.info("Only the wallet with the owner token may distribute the asset")
        assert_raises_rpc_error(-32600, "ownership token", w1.distributereward, "HOLD", height, "PAY", 10, "", "", True)
        assert_raises_rpc_error(-32600, "ownership token", w1.distributereward, "HOLD", height, "PAY", 10)
        assert_equal(w2.distributereward("HOLD", height, "PAY", 10, "", "", True)["total"], 10)

        self.log.info("The second wallet pays an asset that the first one doesn't have")
        w2.distributereward("HOLD", height, "PAY", 10)
        entry = self.listed(10)
        assert_equal(entry["wallet"], "w2")
        assert_equal(len(entry["transactions"]), 1)
        w1.generate(2)
        assert_equal(self.listed(10)["status"], COMPLETE)
        assert_equal(w1.listaddressesbyasset("PAY")[holder], 10)
        assert_equal(sum(w1.listaddressesbyasset("PAY").values()), 1000)

        self.log.info("Coins come from the wallet that asks")
        before = w1.getbalance()
        w2.distributereward("HOLD", height, "RVN", 100)
        assert_equal(self.listed(100)["wallet"], "w2")
        w2.gettransaction(self.listed(100)["transactions"][0]["txid"])["details"]
        w1.generate(2)
        assert_equal(self.listed(100)["status"], COMPLETE)
        assert w1.getbalance() >= before + 100

        self.log.info("A wallet that lacks the coins isn't helped out by another one, also not after a restart")
        w2.distributereward("HOLD", height, "RVN", 100000)
        assert w1.getbalance() > 100000
        assert_equal(self.listed(100000)["status"], LOW_FUNDS)
        w1.generate(2)
        self.restart_node(0, self.extra_args[0])
        self.w1 = w1 = self.nodes[0].get_wallet_rpc("w1")
        self.w2 = w2 = self.nodes[0].get_wallet_rpc("w2")
        w1.generate(2)
        assert_equal(self.listed(100000)["status"], LOW_FUNDS)
        assert_equal(self.listed(100000)["transactions"], [])
        w1.sendtoaddress(w2.getnewaddress(), 100500)
        w1.generate(2)
        assert_equal(len(self.listed(100000)["transactions"]), 1)
        w1.generate(2)
        assert_equal(self.listed(100000)["status"], COMPLETE)


if __name__ == '__main__':
    RewardsMultiwalletTest().main()
