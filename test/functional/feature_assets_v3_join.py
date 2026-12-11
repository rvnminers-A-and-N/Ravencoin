#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""assets_v3 join test: the four features together and with the assets_v2 features (section 10 of
docs/proposals/assets-v3.md): metadata updates, CIDv1 metadata, burn-mint and remint, tolls. Token-controlled
addresses are covered by feature_tolls.py and the assets_v2 tests. Restart and reorganisation keep one state digest."""

from decimal import Decimal

from test_framework.assets_v3 import CIDV1, CIDV1_DAG, COIN, INDEXES, V3Helpers, amount
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, sync_blocks


class AssetsV3JoinTest(RavenTestFramework, V3Helpers):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [INDEXES, INDEXES, INDEXES]

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.mine(500)
        assert_equal(self.status(), "active")
        burn = n0.getburnaddresses()
        holder = n2.getnewaddress()
        n0.sendtoaddress(n1.getnewaddress(), 2000)

        self.log.info("Issue: consumable, remintable, mutable metadata (CIDv1), percentage toll")
        n0.issue("JOIN", 1000, "", "", 0, True, True, CIDV1, "", {"consumable": True, "remintable": True, "metadata_mutable": True,
                                                                   "toll_amount": Decimal("0.001"), "toll_address": holder, "toll_bps": 200})
        self.mine()
        d = n0.getassetdata("JOIN")
        assert_equal((d["consumable"], d["remintable"], d["toll_bps"], d["ipfs_hash"]), (True, True, 200, CIDV1))
        start = self.digests_agree()

        self.log.info("A locked transfer with a CIDv1 message; it pays the floor")
        tip = n0.getblockcount()
        txid = n0.transfer("JOIN", 100, n1.getnewaddress(), CIDV1_DAG, 0, "", "", None, None, tip + 6)[0]
        assert_equal(self.tx_pays(txid, holder), amount("0.1"))
        self.mine()
        assert_equal(len(n1.listlockedassets()), 1)
        assert_raises_rpc_error(None, None, n1.consume, "JOIN", 1)  # locked: nothing to consume yet

        self.log.info("CS-8: consumptions pay no toll, percentage or not")
        txid = n0.consume("JOIN", 10, CIDV1)
        assert_equal(self.tx_pays(txid, holder), 0)
        self.mine()

        self.log.info("Burn-mint and remint next to consumption: separate counters (CS-7)")
        n0.transfer("JOIN", 20, burn["burn_mint_address"])
        self.mine()
        d = n0.getassetdata("JOIN")
        assert_equal((d["burned_total"], d["consumed_total"], d["circulating"]), (20, 10, 970))
        n0.remint("JOIN", 5, n0.getnewaddress())
        self.mine()
        d = n0.getassetdata("JOIN")
        assert_equal((d["currently_burned"], d["consumed_total"], d["circulating"]), (15, 10, 975))

        self.log.info("The lock matures; the holder consumes on the second node")
        self.mine(tip + 6 - 1 - n0.getblockcount())
        assert_equal(n1.listlockedassets(), [])
        n1.consume("JOIN", 30)
        self.mine()
        assert_equal(n0.getassetdata("JOIN")["consumed_total"], 40)

        self.log.info("A metadata update keeps the v3 fields; the percentage goes down")
        n0.updatemetadata("JOIN", "", CIDV1_DAG)
        self.mine()
        n0.updatetoll("JOIN", {"toll_bps": 150})
        self.mine()
        d = n0.getassetdata("JOIN")
        assert_equal((d["consumable"], d["consumed_total"], d["toll_bps"], d["ipfs_hash"]), (True, 40, 150, CIDV1_DAG))

        self.log.info("Expiring consumable unique under the same root")
        n0.issueunique("JOIN", ["PASS"], None, "", "", None, {"expires_in": 8, "consumable": True})
        self.mine()
        n0.transfer("JOIN#PASS", 1, n1.getnewaddress())
        self.mine()
        self.mine(n0.getassetdata("JOIN#PASS")["expiry_height"] - 1 - n0.getblockcount())
        assert_raises_rpc_error(None, "bad-txns-asset-expired", n1.transfer, "JOIN#PASS", 1, n0.getnewaddress())
        n1.consume("JOIN#PASS", 1)
        self.mine()
        assert_equal(n0.getassetdata("JOIN#PASS")["consumed_total"], 1)
        state = self.digests_agree()
        assert state != start

        self.log.info("Restart and reorganisation keep the state")
        self.restart_node(2, INDEXES)
        connect_nodes_bi(self.nodes, 0, 2)
        connect_nodes_bi(self.nodes, 1, 2)
        assert_equal(self.digests_agree(), state)
        fork = n0.getblockhash(tip + 1)
        for n in self.nodes:
            n.invalidateblock(fork)
        d = self.nodes[2].getassetdata("JOIN")
        assert_equal((d["consumed_total"], d["burned_total"], d["toll_bps"]), (0, 0, 200))
        for n in self.nodes:
            n.reconsiderblock(fork)
        sync_blocks(self.nodes)
        assert_equal(self.digests_agree(), state)


if __name__ == '__main__':
    AssetsV3JoinTest().main()
