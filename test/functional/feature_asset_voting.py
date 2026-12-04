#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Asset holder votes: snapshots, proposals, ballots, counts and audits.

Every result is compared with the count of contrib/assetvote/assetvote.py,
which shares no code with the node.
"""

import hashlib
import json
import os
import sys
from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, sync_blocks

sys.path.insert(0, os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "..", "contrib", "assetvote"))
import assetvote  # noqa: E402

COIN = 100000000
CHAIN = "rvn"
DOC = hashlib.sha256(b"Shall we?").hexdigest()
GLOBAL_BURN = "n1BurnXXXXXXXXXXXXXXXXXXXXXXU1qejP"
QUALIFIER_BURN = "n1issueQuaLifierXXXXXXXXXXXXUysLTj"
# Regtest starts assets_v2 at once: three windows of 144 blocks, so block 432 is the first with it
ASSETS_V2_HEIGHT = 432


# noinspection PyAttributeOutsideInit
class AssetVotingTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        # Node 0 has the indexes, nodes 1 and 2 have none
        self.extra_args = [["-assetindex", "-txindex", "-maxreorg=100000"], ["-maxreorg=100000"], ["-maxreorg=100000"]]
        # Height of the first block with assets_v2, for the reference counter
        self.assets_v2 = ASSETS_V2_HEIGHT

    # ----- helpers

    def mine(self, n=1, node=0):
        self.sync_all()
        self.nodes[node].generate(n)
        self.sync_all()

    def mine_to(self, height):
        missing = height - self.nodes[0].getblockcount()
        assert missing >= 0
        if missing:
            self.mine(missing)

    def propose(self, node, asset, options=2, length=20, **settings):
        """A proposal in a block; returns (txid, its record)"""
        tip = node.getblockcount()
        snapshot = settings.get("snapshot_height", tip)
        end = max(snapshot, tip + 1) + 60 + length
        txid = node.createvoteproposal(asset, DOC, options, end, settings)["proposal"]
        self.mine()
        record = self.nodes[0].getvoteproposal(txid)
        assert_equal(record["height"], tip + 1)
        assert_equal(record["end_height"], end)
        return txid, record

    def open(self, record):
        if self.nodes[0].getblockcount() < record["first_height"] - 1:
            self.mine_to(record["first_height"] - 1)

    def check(self, txid, ballots=None, node=None):
        """Counts with two nodes and with the reference tool; returns the audit"""
        audit = self.nodes[0].auditvote(txid, ballots or [])
        height = audit["proposal"]["height"]
        assert_equal(self.nodes[1].auditvote(txid, ballots or [], audit["tally_hash"], height)["matches"], True)
        tally = self.nodes[2].tallyvote(txid, ballots or [], height)
        for key in tally:
            assert_equal(tally[key], audit[key])
        assert_equal(hashlib.sha256(audit["text"].encode()).hexdigest(), audit["tally_hash"])

        def rpc(method, *args):
            return getattr(self.nodes[0], method)(*args)
        replay = assetvote.Replay(assetvote.Chain(CHAIN, "regtest"), rpc, 0, self.assets_v2)
        rec, _, votes, text = replay.run(txid, height, json.loads(json.dumps(ballots)) if ballots else None)
        assert_equal(text, audit["text"])
        assert_equal(rec["official"], audit["proposal"]["official"])
        assert_equal(sorted(v[3] for v in votes), sorted(v["status"] for v in audit["votes"]))
        return audit

    def status(self, audit, txid):
        """How the votes of one ballot were treated, without those of addresses that only paid a fee"""
        statuses = sorted({v["status"] for v in audit["votes"] if v["txid"] == txid})
        return [s for s in statuses if s != "no-weight"] or statuses

    def fund(self, address, amount=1):
        self.nodes[0].sendtoaddress(address, amount)

    def raw_ballot(self, node, address, data, sighash="ALL", locktime=0):
        """A ballot made by hand from a coin at an address"""
        coin = next(u for u in node.listunspent(1, 9999999, [address]) if u["amount"] >= 1)
        raw = node.createrawtransaction([{"txid": coin["txid"], "vout": coin["vout"]}],
                                        {address: coin["amount"] - Decimal("0.01"), "data": data}, locktime)
        signed = node.signrawtransaction(raw, None, None, sighash)
        assert_equal(signed["complete"], True)
        return signed["hex"]

    # ----- tests

    def setup_assets(self):
        n0, n1, n2 = self.nodes
        self.log.info("Activating assets")
        n0.generate(1)
        self.mine(431)
        if CHAIN == "rvn":  # always active on Evrmore
            assert_equal("active", n0.getblockchaininfo()["bip9_softforks"]["assets"]["status"])
        if self.assets_v2 == ASSETS_V2_HEIGHT:
            assert_equal("active", n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"])
        self.a0, self.a1, self.a2 = n0.getnewaddress(), n1.getnewaddress(), n2.getnewaddress()
        for address in (self.a0, self.a1, self.a2):
            self.fund(address, 10)
        n1.generate(1)
        self.sync_all()
        self.fund(n1.getnewaddress(), 100)
        self.fund(n2.getnewaddress(), 100)
        n0.issue("VOTECO", 1000, self.a0)
        self.mine()
        n0.transfer("VOTECO", 300, self.a1, "", 0, "", self.a0)
        self.mine()
        n0.transfer("VOTECO", 200, self.a2, "", 0, "", self.a0)
        self.mine()
        n0.transfer("VOTECO", 100, GLOBAL_BURN, "", 0, "", self.a0)
        self.mine()

    def test_snapshots(self):
        self.log.info("Snapshots")
        n0, n1, n2 = self.nodes
        height = n0.getblockcount() + 2
        n0.requestsnapshot("VOTECO", height)
        self.mine(2)
        n1.transfer("VOTECO", 50, self.a2, "", 0, "", self.a1)
        self.mine()
        n0.reissue("VOTECO", 500, self.a0)
        self.mine(3)

        expected = {self.a0: 400, self.a1: 300, self.a2: 200, GLOBAL_BURN: 100}
        stored = {o["address"]: o["amount_owned"] for o in n0.getsnapshot("VOTECO", height)["owners"]}
        assert_equal(stored, expected)
        shots = [n.getvotesnapshot("VOTECO", height, True) for n in self.nodes]
        for shot in shots:
            assert_equal({h["address"]: h["amount"] for h in shot["holders"]}, expected)
            assert_equal(shot, shots[0])
            assert_equal(shot["total_supply"], 1000)
            assert_equal(shot["eligible_supply"], 900)
            assert_equal(shot["holder_count"], 3)
            assert_equal(shot["block_hash"], n0.getblockhash(height))
        # Now, with the asset index as the other source
        now = n1.getvotesnapshot("VOTECO", n0.getblockcount(), True)
        assert_equal({h["address"]: h["amount"] for h in now["holders"]}, n0.listaddressesbyasset("VOTECO"))
        assert_equal(now["total_supply"], 1500)
        # At every height since the issue the total is what was issued
        for h in range(height - 5, n0.getblockcount() + 1):
            shot = n2.getvotesnapshot("VOTECO", h)
            assert shot["total_supply"] in (1000, 1500)
        assert_equal(n2.getvotesnapshot("VOTECO", height - 6)["total_supply"], 0)
        # An old request can't be made, the old way
        assert_raises_rpc_error(-8, "block height should be greater", n0.requestsnapshot, "VOTECO", height)
        assert_raises_rpc_error(-8, "does not exist yet", n1.getvotesnapshot, "VOTECO", 100000)
        assert_raises_rpc_error(-8, "Invalid asset name", n1.getvotesnapshot, "VOTECO!", height)

    def test_proposals(self):
        self.log.info("Proposals")
        n0, n1, n2 = self.nodes
        tip = n0.getblockcount()
        bad = n0.createvoteproposal
        assert_raises_rpc_error(-8, "2 to 16 options", bad, "VOTECO", DOC, 1)
        assert_raises_rpc_error(-8, "bad-document-hash", bad, "VOTECO", "00", 2)
        assert_raises_rpc_error(-8, "bad-asset-name", bad, "VOTECO!", DOC, 2)
        assert_raises_rpc_error(-8, "does not exist", bad, "NOTHING", DOC, 2)
        assert_raises_rpc_error(-8, "ends-before-voting-opens", bad, "VOTECO", DOC, 2, tip + 60)
        assert_raises_rpc_error(-8, "voting-too-long", bad, "VOTECO", DOC, 2, tip + 525600 + 62)
        assert_raises_rpc_error(-8, "0 to 10000", bad, "VOTECO", DOC, 2, tip + 100, {"quorum": 10001})
        assert_raises_rpc_error(-3, "Unexpected key", bad, "VOTECO", DOC, 2, tip + 100, {"quorun": 1})
        assert_raises_rpc_error(-4, "does not hold VOTECO!", n1.createvoteproposal, "VOTECO", DOC, 2, tip + 100, {"official": True})

        dry = n1.createvoteproposal("VOTECO", DOC, 16, tip + 100, {"method": "approval", "ballots": "signed", "quorum": 2500, "threshold": 6667, "broadcast": False})
        decoded = n2.decodevotedata(dry["script"])
        assert_equal(decoded, n2.decodevotedata(dry["data"]))
        assert_equal({k: decoded[k] for k in ("type", "asset_name", "options", "method", "ballots", "snapshot_height", "end_height", "quorum", "threshold", "document_hash")},
                     {"type": "proposal", "asset_name": "VOTECO", "options": 16, "method": "approval", "ballots": "signed", "snapshot_height": tip,
                      "end_height": tip + 100, "quorum": 2500, "threshold": 6667, "document_hash": DOC})
        settings = '{"method": "approval", "ballots": "signed", "quorum": 2500, "threshold": 6667, "broadcast": false}'
        assert_equal(n1.cli.createvoteproposal("VOTECO", DOC, 16, tip + 100, settings), dry)
        assert_equal(n1.getblockcount(), tip)

        owner = n0.listaddressesbyasset("VOTECO!")
        official, record = self.propose(n0, "VOTECO", official=True)
        assert_equal((record["quorum"], record["threshold"]), (1000, 5000))  # what the wallet fills in
        plain = n0.decodevotedata(n0.createvoteproposal("VOTECO", DOC, 2, None, {"broadcast": False, "quorum": 0})["data"])
        assert_equal((plain["quorum"], plain["end_height"]), (0, n0.getblockcount() + 60 + 43200))
        assert_equal(record["official"], True)
        assert_equal(record["status"], "pending")
        assert_equal(record["first_height"], record["height"] + 60)
        assert_equal(n0.listaddressesbyasset("VOTECO!"), owner)
        community, record = self.propose(n1, "VOTECO")
        assert_equal(record["official"], False)
        found = n2.listvoteproposals("VOTECO")
        assert_equal([(p["proposal"], p["official"]) for p in found], [(official, True), (community, False)])
        assert_equal(n2.listvoteproposals("OTHER"), [])
        assert_equal(n2.listvoteproposals("", record["height"])[0]["proposal"], community)
        assert_raises_rpc_error(-5, "not found", n0.getvoteproposal, "00" * 32)
        assert_raises_rpc_error(-5, "No such proposal", n2.getvoteproposal, community, record["height"] - 1)
        assert_raises_rpc_error(-8, "Voting opens with block", n1.castvote, community, 0)

    def test_chain_vote(self):
        self.log.info("Ballots on the chain, changed, double, late, forged")
        n0, n1, n2 = self.nodes
        shot = n0.getblockcount()
        assert_equal(n0.listaddressesbyasset("VOTECO"), {self.a0: 900, self.a1: 250, self.a2: 250, GLOBAL_BURN: 100})
        txid, record = self.propose(n0, "VOTECO", options=3, length=10, quorum=5000, threshold=5000, snapshot_height=shot)
        # Holders after the snapshot have no vote, sellers keep theirs
        buyer = n1.getnewaddress()
        self.fund(buyer)
        n2.transfer("VOTECO", 250, buyer)
        self.open(record)
        assert_equal(n0.getvoteproposal(txid)["status"], "pending")
        assert_raises_rpc_error(-8, "No option 3", n0.castvote, txid, 3)
        assert_raises_rpc_error(-8, "takes one option", n0.castvote, txid, [1])
        assert_raises_rpc_error(-8, "No votes at the snapshot", n1.castvote, txid, 1, [buyer], record["height"])
        assert_raises_rpc_error(-4, "can't sign", n1.castvote, txid, 1, [self.a0], record["height"])
        assert_raises_rpc_error(-8, "are transactions", n0.tallyvote, txid, [{}])

        assets = n0.listassetbalancesbyaddress(self.a0)
        v0 = n0.castvote(txid, 0)
        assert_equal([(v["address"], v["weight"]) for v in v0["votes"]], [(self.a0, 900)])
        pending = n0.verifyvoteballot(txid, v0["txids"][0])
        assert_equal((pending["valid"], pending["confirmed"], pending["votes"][0]["status"]), (True, False, "pending"))
        v1 = n1.castvote(txid, 1, [self.a1], record["height"])
        v2 = n2.castvote(txid, 2, [], record["height"])
        assert_equal([(v["address"], v["weight"]) for v in v2["votes"]], [(self.a2, 250)])
        self.mine()
        assert_equal(n0.getvoteproposal(txid)["status"], "open")
        assert_equal(n0.listassetbalancesbyaddress(self.a0), assets)
        audit = self.check(txid)
        assert_equal([o["weight"] for o in audit["options"]], [900, 250, 250])
        assert_equal((audit["winner"], audit["passed"], audit["final"], audit["cast"], audit["eligible_supply"]), (0, True, False, 1400, 1400))

        # Changed, and abstained
        v1b = n1.castvote(txid, 2, [self.a1], record["height"])
        v0b = n0.castvote(txid, -1)
        self.mine()
        audit = self.check(txid)
        assert_equal([o["weight"] for o in audit["options"]], [0, 0, 500])
        assert_equal((audit["abstain"], audit["winner"], audit["passed"]), (900, 2, True))
        assert_equal(self.status(audit, v1["txids"][0]), ["superseded"])
        assert_equal(self.status(audit, v1b["txids"][0]), ["counted"])
        assert_equal(n0.verifyvoteballot(txid, v0["txids"][0])["votes"][0]["status"], "superseded")
        assert_equal(n0.verifyvoteballot(txid, v0b["txids"][0])["votes"][0]["choice"], "abstain")

        # Two in one block: the later place in the block counts, whatever the order of sending
        first = n1.castvote(txid, 0, [self.a1], record["height"])["txids"][0]
        second = n1.castvote(txid, 1, [self.a1], record["height"])["txids"][0]
        self.mine()
        order = n0.getblock(n0.getbestblockhash())["tx"]
        last, earlier = (second, first) if order.index(second) > order.index(first) else (first, second)
        audit = self.check(txid)
        assert_equal(self.status(audit, last), ["counted"])
        assert_equal(self.status(audit, earlier), ["superseded"])

        # By hand: not signed for the whole transaction, wrong snapshot, bad choice, a stranger, two ballots in one
        n0.generate(1)
        self.sync_all()
        data = n0.createvoteballot(txid, 2)["data"]
        assert_equal(n1.decodevotedata(data)["proposal"], txid)
        for address in (self.a1, self.a1, self.a2, self.a2, buyer, self.a2):
            self.fund(address)
        self.mine()
        acp = n0.sendrawtransaction(self.raw_ballot(n1, self.a1, data, "ALL|ANYONECANPAY"))
        self.mine()
        version = n0.getvoteproposal(txid)["version"]  # 2 with assets_v2; a ballot counts only with the proposal's version
        wrong = assetvote.encode_ballot(txid, n0.getblockhash(shot - 1), 2, version).hex()
        wrong = n0.sendrawtransaction(self.raw_ballot(n2, self.a2, wrong))
        self.mine()
        choice = assetvote.encode_ballot(txid, n0.getblockhash(shot), 3, version).hex()
        choice = n0.sendrawtransaction(self.raw_ballot(n2, self.a2, choice))
        stranger = n0.sendrawtransaction(self.raw_ballot(n1, buyer, data))
        self.mine()
        audit = self.check(txid)
        assert_equal(self.status(audit, acp), ["not-signed"])
        assert_equal(self.status(audit, wrong), ["wrong-snapshot"])
        assert_equal(self.status(audit, choice), ["bad-choice"])
        assert_equal(self.status(audit, stranger), ["no-weight"])
        assert_equal(n0.verifyvoteballot(txid, acp)["valid"], False)
        assert_equal(n0.verifyvoteballot(txid, stranger)["valid"], True)

        # Closed; a late ballot does not count
        self.mine_to(record["end_height"] - 1)
        before = self.check(txid)
        late = self.raw_ballot(n2, self.a2, data)
        self.mine()
        assert_equal(n0.getvoteproposal(txid)["status"], "closed")
        assert_raises_rpc_error(-8, "Voting closed", n0.castvote, txid, 0)
        late = n0.sendrawtransaction(late)
        self.mine()
        audit = self.check(txid)
        assert_equal([o["weight"] for o in audit["options"]], [o["weight"] for o in before["options"]])
        assert_raises_rpc_error(-5, "No ballot", n0.verifyvoteballot, txid, late)
        self.mine_to(record["end_height"] + 60)
        final = self.check(txid)
        assert_equal(final["final"], True)
        assert_equal(final["tally_hash"], audit["tally_hash"])
        assert_equal(n0.auditvote(txid, [], "00" * 32)["matches"], False)
        self.final = (txid, final)

    def test_multisig_coin(self):
        """A script hash holder signs a chain ballot with its redeem script. With assets_v2 it holds the asset on both chains
        (before it on Evrmore only: feature_asset_voting_v2.py)."""
        self.log.info("Script holders")
        n0, n1, n2 = self.nodes
        keys = [n.validateaddress(n.getnewaddress())["pubkey"] for n in self.nodes]
        self.ms = n0.addmultisigaddress(2, keys)
        assert_equal(n1.addmultisigaddress(2, keys), self.ms)
        assert_equal(n2.addmultisigaddress(2, keys), self.ms)
        n0.transfer("VOTECO", 111, self.ms, "", 0, "", self.a0)
        paid = n0.sendtoaddress(self.ms, 5)
        self.mine()
        txid, record = self.propose(n0, "VOTECO", length=5)
        self.open(record)
        data = n0.createvoteballot(txid, 1)["data"]
        vout = next(o["n"] for o in n0.getrawtransaction(paid, 1)["vout"] if o["value"] == 5)
        coin = {"txid": paid, "vout": vout}
        raw = n0.createrawtransaction([{"txid": coin["txid"], "vout": coin["vout"]}], {self.ms: Decimal("4.99"), "data": data})
        part = n0.signrawtransaction(raw)
        assert_equal(part["complete"], False)
        prevtx = n0.getrawtransaction(coin["txid"], 1)["vout"][coin["vout"]]["scriptPubKey"]["hex"]
        redeem = n1.validateaddress(self.ms)["hex"]
        full = n1.signrawtransaction(part["hex"], [{"txid": coin["txid"], "vout": coin["vout"], "scriptPubKey": prevtx, "redeemScript": redeem, "amount": 5}])
        assert_equal(full["complete"], True)
        ballot = n0.sendrawtransaction(full["hex"])
        self.mine()
        audit = self.check(txid)
        assert_equal([(v["address"], v["status"], v["weight"]) for v in audit["votes"]],
                     [(self.ms, "counted", 111)])
        assert_equal(audit["votes"][0]["txid"], ballot)

    def test_signed_vote(self):
        self.log.info("Signed ballots")
        n0, n1, n2 = self.nodes
        txid, record = self.propose(n0, "VOTECO", length=5, ballots="signed")
        h = record["height"]
        self.open(record)
        assert_raises_rpc_error(-8, "use signvoteballot", n0.castvote, txid, 0)
        b0 = n0.signvoteballot(txid, 0, self.a0)
        b1 = n1.signvoteballot(txid, 1, self.a1, 5, h)
        message = n2.createvoteballot(txid, 1, self.a1, 5, h)["message"]
        assert_equal(n2.verifymessage(self.a1, b1["signatures"][0], message), True)
        # A wallet that only knows signmessage can vote too
        assert_equal(n1.signmessage(self.a1, message), b1["signatures"][0])
        assert_equal(n2.verifyvoteballot(txid, b0, h)["votes"][0]["status"], "counted")
        assert_equal(n2.cli.verifyvoteballot(txid, json.dumps(b0), h), n2.verifyvoteballot(txid, b0, h))
        assert_equal(n2.cli.createvoteballot(txid, 1, self.a1, 5, h)["message"], n2.createvoteballot(txid, 1, self.a1, 5, h)["message"])
        assert_raises_rpc_error(-8, "are transactions", n2.verifyvoteballot, self.final[0], b0, self.final[1]["proposal"]["height"])
        assert_raises_rpc_error(-8, "not transactions", n2.verifyvoteballot, txid, "00" * 32, h)
        assert_raises_rpc_error(-4, "no key", n2.signvoteballot, txid, 1, self.a1, 0, h)
        audit = self.check(txid, [b0, b1])
        assert_equal([v["status"] for v in audit["votes"]], ["counted", "counted"])
        hash1 = audit["tally_hash"]
        assert_equal(self.check(txid, [b1, b0, b1])["tally_hash"], hash1)
        # Changed, forged, replayed from another proposal, conflicting
        b1c = n1.signvoteballot(txid, 0, self.a1, 6, h)
        audit = self.check(txid, [b0, b1, b1c])
        assert_equal(sorted(v["status"] for v in audit["votes"]), ["counted", "counted", "superseded"])
        forged = dict(b1c, sequence=7)
        assert_equal(self.check(txid, [b0, b1, forged])["tally_hash"], hash1)
        assert_equal(n0.verifyvoteballot(txid, forged)["valid"], False)
        assert_equal(n0.verifyvoteballot(txid, forged)["votes"][0]["status"], "bad-signature")
        b1d = n1.signvoteballot(txid, 1, self.a1, 6, h)
        audit = self.check(txid, [b0, b1, b1c, b1d])
        assert_equal(sorted(v["status"] for v in audit["votes"]), ["conflict", "conflict", "counted", "superseded"])
        assert_equal(audit["voters"], 1)
        # Multisig: two wallets sign separately, the parts are joined
        parts = [n.signvoteballot(txid, 1, self.ms, 0, h) for n in (n0, n2)]
        assert_equal(n0.verifyvoteballot(txid, parts[0])["votes"][0]["status"], "not-enough-signatures")
        holds = CHAIN == "evr" or n0.getblockcount() >= self.assets_v2  # the outputs were made with assets_v2
        audit = self.check(txid, [b0] + parts)
        assert_equal([v["status"] for v in audit["votes"] if v.get("address") == self.ms], ["counted" if holds else "no-weight"])
        other, record2 = self.propose(n0, "VOTECO", length=5, ballots="signed")
        self.open(record2)
        assert_equal(n0.verifyvoteballot(other, b0)["valid"], False)
        self.check(other, [b0])

    def test_kinds(self):
        self.log.info("Approval votes, unique, restricted and qualifier assets")
        n0, n1, n2 = self.nodes
        n0.issueunique("VOTECO", ["ONE", "TWO", "THREE"], None, self.a0)
        n0.issuequalifierasset("#MEMBER", 10, self.a0)
        self.mine()
        n0.addtagtoaddress("#MEMBER", self.a0)
        n0.addtagtoaddress("#MEMBER", self.a1)
        self.mine()
        n0.issuerestrictedasset("$VOTECO", 100, "#MEMBER", self.a0)
        n0.transfer("VOTECO#TWO", 1, self.a1)
        n0.transferqualifier("#MEMBER", 4, self.a2, self.a0)
        self.mine()
        n0.transfer("$VOTECO", 40, self.a1, "", 0, "", self.a0)
        self.mine()
        # Frozen units have no vote
        n0.freezeaddress("$VOTECO", self.a1)
        self.mine()

        uniques, r1 = self.propose(n0, "VOTECO#", length=15, options=4, method="approval", official=True)
        assert_equal(r1["official"], True)
        restricted, r2 = self.propose(n0, "$VOTECO", length=15, official=True)
        assert_equal(r2["official"], True)
        qualifier, r3 = self.propose(n0, "#MEMBER", length=15)
        assert_raises_rpc_error(-8, "no owner token", n0.createvoteproposal, "#MEMBER", DOC, 2, r3["end_height"] + 10, {"official": True})
        self.open(r3)
        n0.castvote(uniques, [0, 2])
        n1.castvote(uniques, [2, 3], [], r1["height"])
        self.fund(self.a1, 2)
        self.mine()
        n0.castvote(restricted, 0)
        assert_raises_rpc_error(-8, "Frozen at the snapshot", n1.castvote, restricted, 1, [self.a1], r2["height"])
        assert_raises_rpc_error(-6, "was frozen", n1.castvote, restricted, 1, [], r2["height"])
        # Unfreezing it now is too late, freezing the other one too
        n0.unfreezeaddress("$VOTECO", self.a1)
        n0.freezeaddress("$VOTECO", self.a0)
        self.mine()
        by_hand = n0.sendrawtransaction(self.raw_ballot(n1, self.a1, n0.createvoteballot(restricted, 1)["data"]))
        assert_equal(n0.verifyvoteballot(restricted, by_hand)["votes"][0]["status"], "frozen")
        n0.castvote(qualifier, 0)
        n2.castvote(qualifier, 1, [], r3["height"])
        self.mine()
        audit = self.check(uniques)
        assert_equal([o["weight"] for o in audit["options"]], [2, 0, 3, 1])
        assert_equal((audit["winner"], audit["total_supply"]), (2, 3))
        audit = self.check(restricted)
        assert_equal([o["weight"] for o in audit["options"]], [60, 0])
        assert_equal((audit["total_supply"], audit["eligible_supply"], audit["frozen_supply"]), (100, 60, 40))
        assert_equal(self.status(audit, by_hand), ["frozen"])
        assert_equal(n0.verifyvoteballot(restricted, by_hand)["valid"], True)
        assert_equal([o["weight"] for o in self.check(qualifier)["options"]], [6, 4])

    def live_freezes(self):
        """The node's own present answer, to compare with later"""
        n0 = self.nodes[0]
        live = (n0.checkglobalrestriction("$VOTECO"), n0.checkaddressrestriction(self.a0, "$VOTECO"), n0.checkaddressrestriction(self.a1, "$VOTECO"))
        self.freeze_log[n0.getblockcount()] = live

    def check_freezes(self):
        for height, (everything, f0, f1) in self.freeze_log.items():
            for n in self.nodes:
                shot = n.getvotesnapshot("$VOTECO", height, True)
                holders = {h["address"]: h for h in shot["holders"]}
                assert_equal(shot["global_freeze"], everything)
                assert_equal(holders[self.a0]["frozen"], everything or f0)
                assert_equal(holders[self.a1]["frozen"], everything or f1)
                frozen = 100 if everything else (60 if f0 else 0) + (40 if f1 else 0)
                assert_equal((shot["frozen_supply"], shot["eligible_supply"]), (frozen, 100 - frozen))

    def test_freezes(self):
        self.log.info("Freezes at every height, against what the node said at the time")
        n0, n1, n2 = self.nodes
        self.freeze_log = {}
        self.live_freezes()

        def step(*calls):
            for call in calls:
                call()
            self.mine()
            self.live_freezes()
        step(lambda: n0.freezeaddress("$VOTECO", self.a1))
        step(lambda: n0.unfreezeaddress("$VOTECO", self.a0))
        step(lambda: n0.freezerestrictedasset("$VOTECO"))
        step()
        globally, r = self.propose(n0, "$VOTECO", length=5, quorum=0)
        self.live_freezes()
        step(lambda: n0.unfreezeaddress("$VOTECO", self.a1))
        step(lambda: n0.unfreezerestrictedasset("$VOTECO"))
        step(lambda: n0.freezeaddress("$VOTECO", self.a0), lambda: n0.freezeaddress("$VOTECO", self.a1))
        step(lambda: n0.unfreezeaddress("$VOTECO", self.a0))
        assert len(set(self.freeze_log.values())) > 5
        self.check_freezes()
        # The state in the databases after a restart and after disconnecting blocks
        mid = sorted(self.freeze_log)[4]
        tip = n0.getbestblockhash()
        block = n0.getblockhash(mid)
        for n in self.nodes:
            n.invalidateblock(block)
        for n in self.nodes:
            assert_equal(n.getblockcount(), mid - 1)
            shot = n.getvotesnapshot("$VOTECO", mid - 2, True)
            assert_equal(shot["global_freeze"], self.freeze_log[mid - 2][0])
            n.reconsiderblock(block)
            assert_equal(n.getbestblockhash(), tip)
        self.check_freezes()
        self.stop_node(2)
        self.start_node(2, self.extra_args[2])
        connect_nodes_bi(self.nodes, 0, 2)
        connect_nodes_bi(self.nodes, 1, 2)
        self.check_freezes()
        # A vote while everything was frozen
        self.fund(self.a0, 2)
        self.mine()
        self.open(r)
        ballot = n0.sendrawtransaction(self.raw_ballot(n0, self.a0, n0.createvoteballot(globally, 0)["data"]))
        self.mine()
        audit = self.check(globally)
        assert_equal((audit["eligible_supply"], audit["frozen_supply"], audit["cast"], audit["passed"]), (0, 100, 0, False))
        assert_equal(self.status(audit, ballot), ["frozen"])

    def test_many_holders(self, holders=2000):
        self.log.info("%d holders, %d of them with one wallet" % (holders, 250))
        n0, n1, n2 = self.nodes
        source = n0.getnewaddress()
        n0.issue("CROWD", holders * 10, source)
        self.mine()
        chain = assetvote.Chain(CHAIN, "regtest")
        mine = [n1.getnewaddress() for _ in range(250)]
        rest = [chain.address((assetvote.KEY, assetvote.sha256(b"%d" % i)[:20])) for i in range(holders - len(mine))]
        everyone = mine + rest
        left = holders * 10
        expected = {}
        for start in range(0, holders, 200):
            part = everyone[start:start + 200]
            amounts = {a: 1 + (start + i) % 7 for i, a in enumerate(part)}
            expected.update(amounts)
            utxo = n0.listmyassets("CROWD", True)["CROWD"]["outpoints"][0]
            coin = next(u for u in n0.listunspent() if u["amount"] > 10)
            left -= sum(amounts.values())
            outputs = {a: {"transfer": {"CROWD": v}} for a, v in amounts.items()}
            outputs[source] = {"transfer": {"CROWD": left}}
            outputs[n0.getnewaddress()] = coin["amount"] - 1
            raw = n0.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}], outputs)
            n0.sendrawtransaction(n0.signrawtransaction(raw)["hex"], True)
            n0.generate(1)
        expected[source] = left
        self.sync_all()
        txid, record = self.propose(n0, "CROWD", length=5)
        shot = n2.getvotesnapshot("CROWD", record["snapshot_height"], True)
        assert_equal({h["address"]: h["amount"] for h in shot["holders"]}, expected)
        assert_equal(shot["holder_count"], holders + 1)
        self.open(record)
        # 250 addresses without a coin: one payment to all of them, then three ballots of up to 100
        cast = n1.castvote(txid, 1, [], record["height"])
        assert_equal(len(cast["txids"]), 3)
        assert "funding_txid" in cast
        assert_equal(len({v["address"] for v in cast["votes"]}), 250)
        self.mine(2)
        audit = self.check(txid)
        assert_equal(audit["voters"], 250)
        assert_equal(audit["options"][1]["weight"], sum(expected[a] for a in mine))

    def test_reorg(self):
        self.log.info("A reorganisation across the snapshot")
        n0, n1, n2 = self.nodes
        n0.transfer("VOTECO", 10, self.a2)
        self.mine(2)
        shot = n0.getblockcount()
        before = n0.getvotesnapshot("VOTECO", shot, True)
        txid, record = self.propose(n1, "VOTECO", length=20)
        self.open(record)
        vote = n0.castvote(txid, 0)["txids"][0]
        self.mine()
        assert_equal(self.status(self.check(txid), vote), ["counted"])
        tip = n0.getbestblockhash()

        # Nodes 0 and 1 stay; node 2 builds another history from before the snapshot, in which a2 sends one unit
        disconnect_nodes(n1, 2)
        disconnect_nodes(n2, 1)
        disconnect_nodes(n0, 2)
        disconnect_nodes(n2, 0)
        fork = n2.getblockhash(shot)
        n2.invalidateblock(fork)
        assert_equal(n2.getblockcount(), shot - 1)
        # Node 2 got the proposal and the ballot back into its mempool. Whether they are valid on its new branch depends on
        # the coins they spend, so keep them out of its blocks: they have to come back through nodes 0 and 1
        for t in (txid, vote):
            n2.prioritisetransaction(t, 0, -COIN)
        n2.transfer("VOTECO", 1, self.a1)
        n2.generate(1)
        other = n2.getvotesnapshot("VOTECO", shot, True)
        assert other["block_hash"] != before["block_hash"]
        assert other["snapshot_hash"] != before["snapshot_hash"]
        n2.generate(90)
        for t in (txid, vote):
            n2.prioritisetransaction(t, 0, COIN)
        connect_nodes_bi(self.nodes, 0, 2)
        connect_nodes_bi(self.nodes, 1, 2)
        sync_blocks(self.nodes)
        assert n0.getbestblockhash() != tip
        assert_equal(n0.getvotesnapshot("VOTECO", shot, True), other)
        assert_equal(n1.getvotesnapshot("VOTECO", shot, True), other)

        # The proposal and the ballot come back from the mempool into later blocks
        n0.generate(2)
        sync_blocks(self.nodes)
        for t in (txid, vote):
            assert n0.getrawtransaction(t, 1)["confirmations"] >= 1
        moved = n0.getvoteproposal(txid)
        assert moved["height"] > record["height"]
        # It ends now before voting could open, so it is no vote any more
        assert_equal((moved["status"], moved["error"]), ("invalid", "ends-before-voting-opens"))
        assert_raises_rpc_error(-8, "ends-before-voting-opens", n0.tallyvote, txid)

        # The old history again; the cached snapshot is found by its block, not its height
        n2.reconsiderblock(fork)
        alt = n0.getblockhash(shot)
        for n in self.nodes:
            n.invalidateblock(alt)
        sync_blocks(self.nodes)
        assert_equal(n0.getbestblockhash(), tip)
        for n in self.nodes:
            assert_equal(n.getvotesnapshot("VOTECO", shot, True), before)
        assert_equal(self.status(self.check(txid), vote), ["counted"])

    def test_reorg_ballot(self):
        """A ballot for a snapshot block that went away, while the proposal stays valid"""
        self.log.info("A ballot made for another snapshot block")
        n0 = self.nodes[0]
        n1 = self.nodes[1]
        self.fund(self.a1, 2)
        self.mine()
        shot = n0.getblockcount() + 5
        txid, record = self.propose(n0, "VOTECO", length=40, snapshot_height=shot)
        assert_equal(record["first_height"], shot + 60)
        assert_raises_rpc_error(-8, "does not exist yet", n0.tallyvote, txid)
        assert_raises_rpc_error(-8, "does not exist yet", n0.createvoteballot, txid, 0)
        self.open(record)
        # It spends a coin from before the snapshot, and can't get into a block before voting is open
        raw = self.raw_ballot(n1, self.a1, n0.createvoteballot(txid, 0)["data"], locktime=shot + 60)
        assert_raises_rpc_error(-26, "non-final", n0.sendrawtransaction, raw)
        self.mine()
        vote = n0.sendrawtransaction(raw)
        self.mine()
        audit = self.check(txid)
        assert_equal(self.status(audit, vote), ["counted"])
        old = n0.getblockhash(shot)
        for n in self.nodes:
            n.invalidateblock(old)
        n0.generate(62)
        sync_blocks(self.nodes)
        assert n0.getblockhash(shot) != old
        if vote not in n0.getrawmempool():
            n0.sendrawtransaction(raw)
        n0.generate(1)
        sync_blocks(self.nodes)
        assert vote in n0.getblock(n0.getbestblockhash())["tx"]
        audit = self.check(txid)
        assert_equal(self.status(audit, vote), ["wrong-snapshot"])
        assert_equal(audit["cast"], 0)
        again = n0.castvote(txid, 1)["txids"][0]
        n0.generate(1)
        sync_blocks(self.nodes)
        assert_equal(self.status(self.check(txid), again), ["counted"])

    def test_restart(self):
        self.log.info("Restart and reindex")
        txid, final = self.final
        height = final["proposal"]["height"]
        for args in ([], ["-reindex-chainstate"]):
            self.stop_nodes()
            self.start_nodes([self.extra_args[0], self.extra_args[1] + args, self.extra_args[2]])
            self.nodes[1].waitforblockheight(self.nodes[0].getblockcount(), 60000)
            audit = self.nodes[1].auditvote(txid, [], final["tally_hash"], height)
            assert_equal(audit["matches"], True)
            assert_equal(audit["text"], final["text"])

    def run_test(self):
        self.setup_assets()
        self.test_snapshots()
        self.test_proposals()
        self.test_chain_vote()
        self.test_multisig_coin()
        self.test_signed_vote()
        self.test_kinds()
        self.test_freezes()
        self.test_many_holders()
        self.test_reorg()
        self.test_reorg_ballot()
        self.test_restart()


if __name__ == '__main__':
    AssetVotingTest().main()
