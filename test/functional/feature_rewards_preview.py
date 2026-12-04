#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Test that the preview of a reward distribution is what is paid, and the list of distributions."""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

UNDER_WAY, COMPLETE, NOT_CREATED = 1, 2, 8


class RewardsPreviewTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [["-assetindex", "-minrewardheight=5"], []]

    def mine(self, blocks=1):
        self.nodes[0].generate(blocks)
        self.sync_all()

    def paid(self, node, txids):
        """Address -> amount of the payments, without the change"""
        result = {}
        for txid in txids:
            for out in node.getrawtransaction(txid, True)["vout"]:
                script = out["scriptPubKey"]
                amount = script["asset"]["amount"] if "asset" in script else out["value"]
                name = script["asset"]["name"] if "asset" in script else "RVN"
                for address in script["addresses"]:
                    result[(name, address)] = result.get((name, address), 0) + Decimal(str(amount))
        return result

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(440)
        self.log.info("Without -assetindex the calls that need it give an error, not a text")
        for call, args in (("requestsnapshot", ["HOLD", 500]), ("getsnapshotrequest", ["HOLD", 500]), ("listsnapshotrequests", []),
                           ("cancelsnapshotrequest", ["HOLD", 500]), ("distributereward", ["HOLD", 500, "PAY", 1]),
                           ("getdistributestatus", ["HOLD", 500, "PAY", 1]), ("listaddressesbyasset", ["HOLD"]),
                           ("listassetbalancesbyaddress", [n1.getnewaddress()])):
            assert_raises_rpc_error(-1, "not functional unless -assetindex is enabled", getattr(n1, call), *args)
        assert "Result" in n1.help("listaddressesbyasset")
        owner = n0.getnewaddress()
        holders = [n1.getnewaddress() for _ in range(3)]
        n0.issue("HOLD", 1000, owner, "", 2)
        n0.issue("PAY", 1000, owner, "", 1)
        self.mine()
        for address, amount in zip(holders, (Decimal("33.33"), Decimal("0.01"), 7)):
            n0.transfer("HOLD", amount, address, "", 0, "", owner)
            self.mine()

        self.log.info("Without the asset index there is an error, not a text")
        assert_raises_rpc_error(-32600, "asset index", n1.listdistributions)

        assert_equal(n0.listdistributions(), [])
        height = n0.getblockcount() + 1
        n0.requestsnapshot("HOLD", height)
        assert_raises_rpc_error(-8, "less than or equal", n0.distributereward, "HOLD", height, "RVN", 100, "", "", True)
        self.mine()
        assert_raises_rpc_error(-32600, "5 blocks ahead", n0.distributereward, "HOLD", height, "RVN", 100, "", "", True)
        self.mine(5)
        assert_raises_rpc_error(-32600, "Snapshot request not found", n0.distributereward, "HOLD", height - 1, "RVN", 100, "", "", True)
        assert_raises_rpc_error(-8, "Invalid change address", n0.distributereward, "HOLD", height, "RVN", 100, "", "nowhere", True)
        assert_raises_rpc_error(-32600, "nobody to pay", n0.distributereward, "HOLD", height, "RVN", 100, ",".join(holders + [owner]), "", True)

        for reward, amount, exceptions in (("RVN", 100, owner), ("RVN", Decimal("33.33333333"), ""), ("PAY", Decimal("10.5"), owner + ", " + holders[1]), ("PAY", 1, owner)):
            self.log.info("The preview of %s %s is what is paid" % (amount, reward))
            args = ["HOLD", height, reward, amount, exceptions]
            preview = n0.distributereward(*args, "", True)
            assert_equal(preview, n0.distributereward(asset_name="HOLD", snapshot_height=height, distribution_asset_name=reward, gross_distribution_amount=amount, exception_addresses=exceptions, dry_run=True))
            # nothing was sent or stored
            assert_equal(n0.getrawmempool(), [])
            assert_raises_rpc_error(-32600, "Distribution not found", n0.getdistributestatus, *args)

            excluded = [a.strip() for a in exceptions.split(",") if a]
            assert_equal(preview["holders"], 4)
            assert_equal(preview["excluded"], len(excluded))
            assert_equal(preview["unknown_exceptions"], [])
            assert_equal(preview["transactions"], 1)
            assert_equal(preview["total"], sum(p["amount"] for p in preview["payments"]))
            assert_equal(preview["total"] + preview["remainder"], amount)
            assert preview["remainder"] >= 0
            assert not any(p["address"] in excluded for p in preview["payments"])
            holdings = {p["address"]: p["holds"] for p in preview["payments"]}
            for address, amount_held in zip(holders, (Decimal("33.33"), Decimal("0.01"), 7)):
                if address in holdings:
                    assert_equal(holdings[address], amount_held)

            n0.distributereward(*args)
            txids = n0.getdistributestatus(*args)["transactions"]
            paid = self.paid(n0, txids)
            for payment in preview["payments"]:
                assert_equal(paid[(reward, payment["address"])], payment["amount"])
            for address in excluded + [a for a in holders if a not in holdings]:
                assert (reward, address) not in paid

            listed = [d for d in n0.listdistributions() if d["distribution_asset_name"] == reward and d["gross_distribution_amount"] == amount]
            assert_equal(len(listed), 1)
            assert_equal(listed[0]["status"], UNDER_WAY)
            assert_equal(listed[0]["active"], True)
            assert_equal(listed[0]["exception_addresses"], exceptions)
            assert_equal(listed[0]["transactions"], [{"txid": txids[0], "confirmations": 0}])
            self.mine(2)
            listed = [d for d in n0.listdistributions() if d["distribution_asset_name"] == reward and d["gross_distribution_amount"] == amount]
            assert_equal(listed[0]["status"], COMPLETE)
            assert_equal(listed[0]["active"], False)
            assert_equal(listed[0]["transactions"], [{"txid": txids[0], "confirmations": 2}])

        self.log.info("Payments that are too small to be sent don't vanish")
        args = ["HOLD", height, "RVN", Decimal("0.00000100")]
        assert len(n0.distributereward(*args, "", "", True)["payments"]) < 4
        n0.distributereward(*args)
        listed = [d for d in n0.listdistributions() if d["gross_distribution_amount"] == args[3]]
        assert_equal([(d["status"], d["active"], d["transactions"]) for d in listed], [(NOT_CREATED, True, [])])
        n0.canceldistribution(*args)
        assert_equal([d for d in n0.listdistributions() if d["gross_distribution_amount"] == args[3]], [])

        self.log.info("Exceptions that hold nothing are named")
        stranger = n0.getnewaddress()
        preview = n0.distributereward("HOLD", height, "RVN", 100, stranger + "," + owner, "", True)
        assert_equal(preview["unknown_exceptions"], [stranger])
        assert_equal(preview["excluded"], 1)

        self.log.info("A preview doesn't need an unlocked wallet")
        n0.node_encrypt_wallet("secret")
        self.start_node(0, self.extra_args[0])
        preview = n0.distributereward("HOLD", height, "RVN", 100, owner, "", True)
        assert_equal(len(preview["payments"]), 3)
        assert_raises_rpc_error(-13, "walletpassphrase", n0.distributereward, "HOLD", height, "RVN", 100, owner)

        self.log.info("A distribution that was sent becomes complete with a locked wallet too")
        n0.walletpassphrase("secret", 600)
        n0.distributereward("HOLD", height, "RVN", 7, owner)
        n0.walletlock()
        listed = [d for d in n0.listdistributions() if d["gross_distribution_amount"] == 7]
        assert_equal((listed[0]["status"], len(listed[0]["transactions"])), (UNDER_WAY, 1))
        n0.generate(2)
        listed = [d for d in n0.listdistributions() if d["gross_distribution_amount"] == 7]
        assert_equal((listed[0]["status"], listed[0]["active"]), (COMPLETE, False))


if __name__ == '__main__':
    RewardsPreviewTest().main()
