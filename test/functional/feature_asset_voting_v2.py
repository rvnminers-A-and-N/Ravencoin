#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Asset holder votes across the activation of assets_v2 (doc/asset-voting.md, section 3.1).

What an output is depends on the block it was made in. Before assets_v2 a script hash holds an asset on Evrmore
only; from the first block with it on both chains, and the records with letters Q and R count. A snapshot before
the activation stays what it was. A proposal of version 2 (section 10) counts token-controlled addresses, and the
wallet votes for them with their tokens. Typed freezes of script hashes are read. Every count is compared on three
nodes and with contrib/assetvote/assetvote.py.
"""

import time

from test_framework.util import assert_equal, assert_raises_rpc_error, set_node_times

from feature_asset_voting import CHAIN, DOC, AssetVotingTest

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

    def vote(self, asset, **settings):
        """A vote in which node 1 chooses option 1 with every address it has; returns the final audit"""
        n0, n1, n2 = self.nodes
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
        assert_raises_rpc_error(-8, "needs assets_v2", n0.createvoteproposal, "VOTECO", DOC, 2, None, {"version": 2})
        assert_equal(n0.getvotesnapshot("VOTECO", n0.getblockcount())["version"], 1)  # the default before assets_v2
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
        # The same snapshot; only the default version it is asked for with is 2 now
        again = self.holders("VOTECO", before)[1]
        assert_equal((shot_before["version"], again["version"]), (1, 2))
        assert_equal({k: v for k, v in again.items() if k != "version"}, {k: v for k, v in shot_before.items() if k != "version"})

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
        # The same snapshot; only the default version it is asked for with is 2 now
        again = self.holders("VOTECO", before)[1]
        assert_equal((shot_before["version"], again["version"]), (1, 2))
        assert_equal({k: v for k, v in again.items() if k != "version"}, {k: v for k, v in shot_before.items() if k != "version"})
        audit, cast = self.vote("VOTECO", snapshot_height=before)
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

        self.log.info("Version 2: a token-controlled address holds the asset and votes with its token")
        n0.issue("TOK", 1)
        self.mine()
        n0.transfer("TOK!", 1, n1.getnewaddress())
        self.mine()
        controlled = n1.getassetauthaddress("TOK")["address"]
        n0.transfer("VOTECO", 40, controlled, "", 0, "", self.a0)
        n0.sendtoaddress(controlled, 2)
        self.mine()
        height = n0.getblockcount()
        for node in range(3):
            one = self.nodes[node].getvotesnapshot("VOTECO", height, True, 1)
            assert_equal(self.nodes[node].getvotesnapshot("VOTECO", height)["version"], 2)  # the default now
            two = self.nodes[node].getvotesnapshot("VOTECO", height, True, 2)
            assert_equal((one["version"], two["version"]), (1, 2))
            assert controlled not in [h["address"] for h in one["holders"]]
            entry = next(h for h in two["holders"] if h["address"] == controlled)
            assert_equal((entry["type"], entry["amount"], entry["eligible"]), ("token_controlled", 40, True))
            assert_equal(one["total_supply"], two["total_supply"])
            assert_equal(two["eligible_supply"] - one["eligible_supply"], 40)
            assert one["snapshot_hash"] != two["snapshot_hash"]
        audit, cast = self.vote("VOTECO")  # version 2 is the default with assets_v2
        assert_equal(audit["proposal"]["version"], 2)
        assert audit["text"].startswith("assetvote-tally 2\n")
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal(votes[controlled], ("counted", 40))
        assert_equal(votes[self.ms], ("counted", before_amount + 50))
        assert_equal(votes[self.a1], ("counted", 300))
        assert_equal(cast["weight"], 390 + before_amount)
        ballot = next(v["txid"] for v in cast["votes"] if v["address"] == controlled)
        assert_equal(n1.decodevotedata(next(o["scriptPubKey"]["hex"] for o in n1.getrawtransaction(ballot, 1)["vout"]
                                            if o["scriptPubKey"]["type"] == "nulldata"))["version"], 2)
        # The token and what the address holds are where they were
        assert_equal(n1.getassetauthaddress("TOK")["address"], controlled)
        assert controlled not in [h["address"] for h in n0.getvotesnapshot("VOTECO", n0.getblockcount(), True, 1)["holders"]]  # version 1: no holder
        assert_equal(next(h["amount"] for h in n0.getvotesnapshot("VOTECO", n0.getblockcount(), True, 2)["holders"] if h["address"] == controlled), 40)

        self.log.info("The same holders in a proposal of version 1: the address has no vote")
        audit, cast = self.vote("VOTECO", version=1)
        assert_equal(audit["proposal"]["version"], 1)
        assert audit["text"].startswith("assetvote-tally 1\n")
        assert controlled not in [v["address"] for v in audit["votes"]]
        assert_equal(cast["weight"], 350 + before_amount)

        self.log.info("Restricted asset: a script hash frozen after the snapshot votes, one frozen at it does not")
        n0.issue("RST", 1)
        n0.issuequalifierasset("#MEMBER", 10, self.a0)
        self.mine()
        for address in (self.a0, self.a1, self.ms):
            n0.addtagtoaddress("#MEMBER", address)
            self.mine()
        n0.issuerestrictedasset("$RST", 100, "#MEMBER", self.a0)
        self.mine()
        n0.transfer("$RST", 30, self.ms, "", 0, "", self.a0)
        self.mine()
        n0.transfer("$RST", 20, self.a1, "", 0, "", self.a0)
        self.mine()
        free = n0.getblockcount()
        n0.freezeaddress("$RST", self.ms)
        self.mine()
        frozen = n0.getblockcount()
        for node in range(3):
            shot = self.nodes[node].getvotesnapshot("$RST", free, True)
            assert_equal((shot["eligible_supply"], shot["frozen_supply"]), (100, 0))
            shot = self.nodes[node].getvotesnapshot("$RST", frozen, True)
            assert_equal((shot["eligible_supply"], shot["frozen_supply"]), (70, 30))
            assert_equal(next(h["frozen"] for h in shot["holders"] if h["address"] == self.ms), True)
        audit, cast = self.vote("$RST", snapshot_height=free)
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal((votes[self.ms], votes[self.a1]), (("counted", 30), ("counted", 20)))
        audit, cast = self.vote("$RST", snapshot_height=frozen)
        votes = {v["address"]: (v["status"], v["weight"]) for v in audit["votes"]}
        assert_equal(votes[self.a1], ("counted", 20))
        assert self.ms not in votes  # the wallet casts no ballot for frozen units
        n0.unfreezeaddress("$RST", self.ms)
        self.mine()
        assert_equal(n0.getvotesnapshot("$RST", frozen)["frozen_supply"], 30)
        assert_equal(n0.getvotesnapshot("$RST", n0.getblockcount())["frozen_supply"], 0)
        audit = self.check(audit["proposal"]["proposal"])

        self.log.info("After a restart and a rebuilt chain state")
        text = audit["text"]
        txid = audit["proposal"]["proposal"]
        self.stop_node(1)
        self.start_node(1, self.extra_args[1] + ["-reindex-chainstate", "-mocktime=%d" % (self.v2_start + 60 + n0.getblockcount())])
        n1.waitforblockheight(n0.getblockcount(), 120000)
        again = n1.auditvote(txid, [], audit["tally_hash"], audit["proposal"]["height"])  # the height: no -txindex needed
        assert_equal((again["text"], again["matches"]), (text, True))


if __name__ == '__main__':
    AssetVotingV2Test().main()
