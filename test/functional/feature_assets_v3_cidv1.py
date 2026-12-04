#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 CIDv1 transfer messages (CID-1 to CID-4 of docs/proposals/assets-v3.md)."""

from decimal import Decimal

from test_framework.assets_v3 import CIDV1, CIDV1_DAG, INDEXES, V3Helpers
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal


class AssetsV3CidV1Test(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEXES, INDEXES]

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(500)
        assert_equal(self.status(), "active")
        n0.issue("MEMO", 100, "", "", 0, True, False, "", "", {"version": 2})
        self.mine()

        self.log.info("CID-1: the transfer call with a CIDv1 message, with and without an expiry")
        txid = n0.transfer("MEMO", 1, n1.getnewaddress(), CIDV1)[0]
        txid2 = n0.transfer("MEMO", 1, n1.getnewaddress(), CIDV1_DAG, 2000000000)[0]
        self.mine()
        for t, cid in ((txid, CIDV1), (txid2, CIDV1_DAG)):
            outs = [o["scriptPubKey"].get("asset", {}) for o in n1.getrawtransaction(t, True)["vout"]]
            assert any(a.get("message") == cid for a in outs), outs
        assert any(a.get("expire_time") == 2000000000 for a in [o["scriptPubKey"].get("asset", {}) for o in n1.getrawtransaction(txid2, True)["vout"]])

        self.log.info("CID-1: raw transfers with a CIDv1, and with a lock after it")
        outpoint = n0.listmyassets("MEMO", True)["MEMO"]["outpoints"][0]
        coin = [u for u in n0.listunspent() if u["amount"] > 1][0]
        lock = n0.getblockcount() + 5
        raw = self.raw([{"txid": outpoint["txid"], "vout": outpoint["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}],
                       {n1.getnewaddress(): {"transferwithmessage": {"MEMO": outpoint["amount"], "message": CIDV1, "expire_time": 0,
                                                                     "not_before": lock}},
                        n0.getnewaddress(): coin["amount"] - Decimal("0.01")})
        decoded = n0.decoderawtransaction(raw)
        asset = [o["scriptPubKey"]["asset"] for o in decoded["vout"] if "asset" in o["scriptPubKey"]][0]
        assert_equal((asset["message"], asset["not_before"]), (CIDV1, lock))
        n0.sendrawtransaction(raw)
        self.mine()

        self.log.info("Both nodes agree on the state")
        self.digests_agree()


if __name__ == '__main__':
    AssetsV3CidV1Test().main()
