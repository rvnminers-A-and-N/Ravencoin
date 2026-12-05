#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 owner answers (spec section 12): renewal and issue again of expiring uniques (RN, RI), explicit
consumption (CS-13), the flat toll minimum (PT-10, PT-11) and active supply (Q-6)."""

from decimal import Decimal

from test_framework.assets_v3 import COIN, INDEXES, V3Helpers, amount
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

GRACE = 10  # regtest


class AssetsV3RenewalTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEXES, INDEXES]

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        n0.sendtoaddress(n1.getnewaddress(), 1000)
        assert_equal(self.status(), "active")
        burn = n0.getburnaddresses()
        n0.issue("PASS", 1000, "", "", 0, True, False)
        self.mine()

        self.log.info("Q-6: total issued and active supply")
        n0.issueunique("PASS", ["A", "B"], None, "", "", None, {"expires_in": 20})
        self.mine()
        d = n0.getassetdata("PASS#A")
        assert_equal((d["total_issued"], d["active_supply"], d["renewable"]), (1, 1, True))
        assert_equal(d["grace_end_height"], d["expiry_height"] + GRACE)
        assert_equal((n0.getassetdata("PASS")["total_issued"], n0.getassetdata("PASS")["active_supply"]), (1000, 1000))

        self.log.info("RN-1 to RN-5: renew before expiry")
        expiry = d["expiry_height"]
        txid = n0.renewunique("PASS#A", 100)
        assert_equal(self.tx_pays(txid, burn["issue_unique_asset"]), UNIQUE_BURN_MIN)
        decoded = n0.getrawtransaction(txid, True)
        assert any(o["scriptPubKey"].get("asset", {}).get("renew_blocks") == 100 for o in decoded["vout"])
        block = self.mine()[0]
        assert_equal(n0.getassetdata("PASS#A")["expiry_height"], expiry + 100)
        # DB-2: the undo of a renewal
        for n in (n0, n1):
            n.invalidateblock(block)
        assert_equal(n0.getassetdata("PASS#A")["expiry_height"], expiry)
        for n in (n0, n1):
            n.reconsiderblock(block)
        assert_equal(n0.getassetdata("PASS#A")["expiry_height"], expiry + 100)
        self.digests_agree()

        self.log.info("Q-6, RN-2: expired, then renewed in the grace period")
        expiry_b = n0.getassetdata("PASS#B")["expiry_height"]
        self.mine(expiry_b - n0.getblockcount())  # the next block is past the expiry
        d = n0.getassetdata("PASS#B")
        assert_equal((d["expired"], d["active_supply"], d["total_issued"], d["renewable"]), (True, 0, 1, True))
        assert_raises_rpc_error(None, "bad-txns-asset-expired", n0.transfer, "PASS#B", 1, n1.getnewaddress())
        n0.renewunique("PASS#B", 30)
        self.mine()
        d = n0.getassetdata("PASS#B")
        assert_equal(d["expiry_height"], n0.getblockcount() + 30)  # max(expiry, renewal block) + 30
        assert_equal((d["expired"], d["active_supply"]), (False, 1))
        n0.transfer("PASS#B", 1, n1.getnewaddress())
        self.mine()

        self.log.info("RN-2: no renewal once the grace period is over; RI-1: the name again, only then")
        n0.issueunique("PASS", ["C"], None, "", "", None, {"expires_in": 5})
        self.mine()
        holder_c = n0.getnewaddress()
        n0.transfer("PASS#C", 1, holder_c)
        self.mine()
        expiry_c = n0.getassetdata("PASS#C")["expiry_height"]
        self.mine(expiry_c + GRACE - 2 - n0.getblockcount())  # the next block is the last of the grace period
        assert_equal(n0.getassetdata("PASS#C")["renewable"], True)
        assert_raises_rpc_error(None, "bad-asset-v3-name-in-grace", n0.issueunique, "PASS", ["C"])
        self.mine()
        assert_equal(n0.getassetdata("PASS#C")["renewable"], False)
        assert_raises_rpc_error(-8, "grace period", n0.renewunique, "PASS#C", 10)
        old = n0.listmyassets("PASS#C", True)["PASS#C"]["outpoints"][0]
        n0.issueunique("PASS", ["C"], None, "", "", None, {"expires_in": 1000})
        block = self.mine()[0]
        d = n0.getassetdata("PASS#C")
        assert_equal((d["generation_height"], d["expiry_height"], d["expired"]), (n0.getblockcount(), n0.getblockcount() + 1000, False))
        self.digests_agree()

        self.log.info("RI-3: the old unit is expired for good: plainly to the global burn address only")
        coin = [u for u in n0.listunspent() if u["amount"] > 1][0]
        move_old = self.raw([{"txid": old["txid"], "vout": old["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}],
                            {n1.getnewaddress(): {"transfer": {"PASS#C": 1}}, n0.getnewaddress(): coin["amount"] - Decimal("0.01")}, n0)
        self.refused(move_old, "bad-txns-asset-expired")
        burn_old = self.raw([{"txid": old["txid"], "vout": old["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}],
                            {burn["global_burn_address"]: {"transfer": {"PASS#C": 1}}, n0.getnewaddress(): coin["amount"] - Decimal("0.01")}, n0)
        n0.sendrawtransaction(burn_old)
        self.mine()
        # the new unit moves
        n0.transfer("PASS#C", 1, n1.getnewaddress())
        self.mine()
        self.digests_agree()

        self.log.info("RI-2, DB-2: the undo of an issue again brings the old record back")
        n0.issueunique("PASS", ["D"], None, "", "", None, {"expires_in": 3})
        self.mine()
        self.mine(n0.getassetdata("PASS#D")["expiry_height"] + GRACE - 1 - n0.getblockcount())
        before = n0.getassetdata("PASS#D")
        n0.issueunique("PASS", ["D"])
        block = self.mine()[0]
        assert "expiry_height" not in n0.getassetdata("PASS#D")
        for n in (n0, n1):
            n.invalidateblock(block)
        assert_equal(n0.getassetdata("PASS#D")["expiry_height"], before["expiry_height"])
        assert "generation_height" not in n0.getassetdata("PASS#D")
        for n in (n0, n1):
            n.reconsiderblock(block)
        assert_equal(n0.getassetdata("PASS#D")["generation_height"], n0.getblockcount())
        self.digests_agree()

        self.log.info("CS-13: explicit consumption with a reason; releases without assets_v3 see a burn")
        n0.issue("VOUCHER", 100, "", "", 0, True, False, "", "", {"consumable": True})
        self.mine()
        assert_raises_rpc_error(-8, "longer than 28 bytes", n0.consume, "VOUCHER", 1, "", "", "", "x" * 29)
        assert_raises_rpc_error(-8, "not a memo", n0.consume, "VOUCHER", 1, "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E", "", "", "gate 3")
        txid = n0.consume("VOUCHER", 3, "", "", "", "redeemed at gate 3")
        decoded = n0.getrawtransaction(txid, True)
        outs = [o for o in decoded["vout"] if o["scriptPubKey"].get("asset", {}).get("consume_reason") is not None]
        assert_equal(len(outs), 1)
        assert_equal(outs[0]["scriptPubKey"]["addresses"], [burn["global_burn_address"]])
        assert_equal(outs[0]["scriptPubKey"]["asset"]["consume_reason"], "redeemed at gate 3")
        n0.consume("VOUCHER", 2)  # the transfer form stays
        block = self.mine()[0]
        d = n0.getassetdata("VOUCHER")
        assert_equal((d["consumed_total"], d["circulating"], d["active_supply"], d["total_issued"]), (5, 95, 95, 100))
        events = n0.listassetconsumptions("VOUCHER")
        assert_equal(sorted(e["amount"] for e in events), [2, 3])
        assert_equal([e.get("reason") for e in events if e["amount"] == 3], ["redeemed at gate 3"])
        for n in (n0, n1):
            n.invalidateblock(block)
        assert_equal(n0.getassetdata("VOUCHER")["consumed_total"], 0)
        for n in (n0, n1):
            n.reconsiderblock(block)
        assert_equal(n0.getassetdata("VOUCHER")["consumed_total"], 5)
        # not consumable: refused
        n0.issue("PLAINV", 10, "", "", 0, True, False)
        self.mine()
        assert_raises_rpc_error(-8, "not consumable", n0.consume, "PLAINV", 1, "", "", "", "why")
        self.digests_agree()

        self.log.info("PT-10, PT-11: a flat minimum per transaction")
        holder = n1.getnewaddress()
        assert_raises_rpc_error(-8, "toll_min needs toll_bps", n0.issue, "MINROYAL", 1000, "", "", 0, True, False, "", "",
                                {"toll_amount": Decimal("0.001"), "toll_address": holder, "toll_min": Decimal("0.5")})
        n0.issue("MINROYAL", 1000, "", "", 0, True, False, "", "",
                 {"toll_amount": Decimal("0.001"), "toll_address": holder, "toll_bps": 100, "toll_min": Decimal("0.5")})
        self.mine()
        assert_equal(n0.getassetdata("MINROYAL")["toll_min"], Decimal("0.5"))
        txid = n0.transfer("MINROYAL", 10, n0.getnewaddress())[0]  # a gift: floor 0.01, the minimum is more
        assert_equal(self.tx_pays(txid, holder), amount("0.5"))
        self.mine()
        assert_raises_rpc_error(None, "bad-asset-toll-raise", n0.updatetoll, "MINROYAL", {"toll_min": 1})
        n0.updatetoll("MINROYAL", {"toll_min": Decimal("0.2")})
        self.mine()
        assert_equal(n0.getassetdata("MINROYAL")["toll_min"], Decimal("0.2"))
        txid = n0.transfer("MINROYAL", 10, n0.getnewaddress())[0]
        assert_equal(self.tx_pays(txid, holder), amount("0.2"))
        self.mine()
        self.digests_agree()


UNIQUE_BURN_MIN = 5 * COIN // 100


if __name__ == '__main__':
    AssetsV3RenewalTest().main()
