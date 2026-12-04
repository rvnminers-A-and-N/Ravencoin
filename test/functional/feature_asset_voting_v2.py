#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Asset holder votes across the activation of assets_v2 (doc/asset-voting.md, section 3.1).

What an output is depends on the block it was made in. Before assets_v2 a script hash holds an asset on Evrmore
only; from the first block with it on both chains, and the records with letters Q and R count. A snapshot before
the activation stays what it was. Every count is compared on three nodes and with contrib/assetvote/assetvote.py.
"""

import time

from test_framework.util import assert_equal, assert_raises_rpc_error, set_node_times

from feature_asset_voting import CHAIN, AssetVotingTest

WINDOW = 144


# noinspection PyAttributeOutsideInit
class AssetVotingV2Test(AssetVotingTest):
    def set_test_params(self):
        super().set_test_params()
        self.v2_start = int(time.time()) + 3600
        self.extra_args = [args + ["-vbparams=assets_v2:%d:999999999999" % self.v2_start] for args in self.extra_args]
        self.assets_v2 = None

    def v2_status(self):
        return self.nodes[0].getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"]

    def holders(self, asset, height, node=0):
        shot = self.nodes[node].getvotesnapshot(asset, height, True)
        return {h["address"]: h["amount"] for h in shot["holders"]}, shot

    def activate(self):
        n0 = self.nodes[0]
        mocktime = self.v2_start + 60
        while self.v2_status() != "active":
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            self.mine(left)
            mocktime += left
        self.assets_v2 = n0.getblockcount() + 1
        assert_equal(self.assets_v2 % WINDOW, 0)

    def vote(self, asset, snapshot_height=None):
        """A vote in which node 1 chooses option 1 with every address it has; returns the final audit"""
        n0, n1, n2 = self.nodes
        settings = {} if snapshot_height is None else {"snapshot_height": snapshot_height}
        txid, record = self.propose(n0, asset, length=5, **settings)
        self.open(record)
        cast = n1.castvote(txid, 1)
        self.mine()
        self.mine_to(record["end_height"] + 60)
        audit = self.check(txid)
        assert_equal(audit["final"], True)
        return audit, cast

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.setup_assets()
        assert self.v2_status() != "active"

        self.log.info("Before assets_v2")
        key = n1.validateaddress(n1.getnewaddress())["pubkey"]
        self.ms = n1.addmultisigaddress(1, [key])  # node 1 signs for it alone
        self.fund(self.ms, 5)
        self.mine()
        before_amount = 0
        if CHAIN == "evr":
            n0.transfer("VOTECO", 111, self.ms, "", 0, "", self.a0)
            before_amount = 111
        else:
            assert_raises_rpc_error(None, None, n0.transfer, "VOTECO", 111, self.ms, "", 0, "", self.a0)
        assert_raises_rpc_error(None, None, n0.issue, "VTWO", 500, self.a1, "", 0, True, False, "", "", {"version": 2})
        self.mine()
        before = n0.getblockcount()
        held, shot_before = self.holders("VOTECO", before)
        assert_equal(held.get(self.ms, 0), before_amount)
        assert_equal(held[self.a1], 300)
        audit, cast = self.vote("VOTECO")
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal(votes[self.a1], ("counted", 300))
        if before_amount:
            assert_equal(votes[self.ms], ("counted", before_amount))
        else:
            assert self.ms not in votes  # the wallet has no ballot to cast for it

        self.log.info("Activation")
        self.activate()
        assert_equal(self.holders("VOTECO", before)[1], shot_before)

        self.log.info("With assets_v2: a script hash holds the asset on both chains")
        n0.transfer("VOTECO", 50, self.ms, "", 0, "", self.a0)
        self.mine()
        after = n0.getblockcount()
        for node in range(3):
            held, shot = self.holders("VOTECO", after, node)
            assert_equal(held[self.ms], before_amount + 50)
            assert_equal(shot["total_supply"], shot_before["total_supply"])
        audit, cast = self.vote("VOTECO")
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal(votes[self.ms], ("counted", before_amount + 50))
        assert_equal(votes[self.a1], ("counted", 300))
        assert_equal(cast["weight"], 350 + before_amount)

        self.log.info("A snapshot from before the activation, counted after it")
        assert_equal(self.holders("VOTECO", before)[1], shot_before)
        audit, cast = self.vote("VOTECO", before)
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal(votes[self.a1], ("counted", 300))
        if before_amount:
            assert_equal(votes[self.ms], ("counted", before_amount))
        else:
            assert self.ms not in votes

        self.log.info("Version 2 records: units in an issue (Q) and an update (R) output are their holder's")
        issue = n0.issue("VTWO", 500, self.a0, "", 0, True, False, "", "", {"version": 2})[0]
        self.mine()
        script = next(o["scriptPubKey"] for o in n0.getrawtransaction(issue, 1)["vout"] if o["scriptPubKey"].get("asset", {}).get("name") == "VTWO")
        assert_equal(script["asset"]["version"], 2)
        assert (CHAIN.encode() + b"Q").hex() in script["hex"]
        height = n0.getblockcount()
        for node in range(3):
            held, shot = self.holders("VTWO", height, node)
            assert_equal(held, {self.a0: 500})
            assert_equal(shot["total_supply"], 500)
        update = n0.reissue("VTWO", 70, self.ms, "", True, -1, "", "", {"version": 2})[0]
        self.mine()
        scripts = [o["scriptPubKey"]["hex"] for o in n0.getrawtransaction(update, 1)["vout"]]
        assert any((CHAIN.encode() + b"R").hex() in h for h in scripts)
        height = n0.getblockcount()
        for node in range(3):
            held, shot = self.holders("VTWO", height, node)
            assert_equal(held, {self.a0: 500, self.ms: 70})
        n0.transfer("VTWO", 200, self.a1, "", 0, "", self.a0)
        self.mine()
        audit, cast = self.vote("VTWO")
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal(votes, {self.a1: ("counted", 200), self.ms: ("counted", 70)})
        assert_equal(audit["options"][1]["weight"], 270)

        self.log.info("After a restart and a rebuilt chain state")
        text = audit["text"]
        txid = audit["proposal"]["proposal"]
        self.stop_node(1)
        self.start_node(1, self.extra_args[1] + ["-reindex-chainstate", "-mocktime=%d" % (self.v2_start + 60 + n0.getblockcount())])
        n1.waitforblockheight(n0.getblockcount(), 120000)
        assert_equal(n1.auditvote(txid, [])["text"], text)


if __name__ == '__main__':
    AssetVotingV2Test().main()
