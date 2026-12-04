#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Vote tokens BASE^PART (doc/vote-tokens.md), deployment vote_tokens on top of assets_v2.

node0  owner of the assets, miner, -assetindex
node1  holders
node2  vote_tokens never starts: follows until the first claim

Covers: before activation (payload is data, the RPCs refuse, the mempool refuses); registration rules; credits on spend;
claims by key and script holders, in parts, with credited rights only; a claim straight to a tally address; delegation;
casting; partial votes; the signature rule; frozen holders of a restricted source; every unique of a root; the cap of
open votes; the mempool (one claim per holder, refresh after a block); node2 refusing the first claim; reorganisations
over the registration, claims, casts, the end and pruning blocks, compared by state digest; expiry; pruning and its undo;
restart, -reindex, -reindex-chainstate and -checklevel=4.
"""

from decimal import Decimal
from io import BytesIO
import time

from test_framework.test_framework import RavenTestFramework
from test_framework.messages import CTransaction
from test_framework.util import (assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, set_node_times,
                                 sync_blocks, sync_mempools, wait_until)

CHAIN = "rvn"
NEVER = 4102444800
BURN = "n1issueVoteTokenXXXXXXXXXXXXXYLbuR"


class VoteTokensTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.start = int(time.time()) + 3600
        common = ["-maxreorg=100000", "-bypassdownload"]
        self.extra_args = [common + ["-assetindex", "-addressindex", "-vbparams=vote_tokens:%d:999999999999" % self.start],
                           common + ["-vbparams=vote_tokens:%d:999999999999" % self.start],
                           common + ["-vbparams=vote_tokens:%d:%d" % (NEVER, NEVER + 1)]]

    # ----- helpers

    def wait(self, predicate, timeout=60):
        wait_until(predicate, err_msg="vote token test condition", timeout=timeout)

    def status(self, node, name="vote_tokens"):
        return node.getblockchaininfo()["bip9_softforks"][name]["status"]

    def mine(self, n=1, node=0, sync=True):
        # What the other node sent should be in the block (relay takes a moment)
        try:
            sync_mempools(self.nodes[:2], timeout=10)
        except AssertionError:
            pass
        hashes = self.nodes[node].generate(n)
        if sync:
            sync_blocks(self.nodes[:2])
        return hashes

    def digest(self, node):
        return self.nodes[node].getassetstatedigest()["digest"]

    def same_state(self):
        sync_blocks(self.nodes[:2])
        if self.digest(0) != self.digest(1):
            a, b = (set(self.nodes[i].getassetstatedigest(True)["lines"]) for i in (0, 1))
            self.log.error("only node0: %s; only node1: %s" % (sorted(a - b), sorted(b - a)))
        assert_equal(self.digest(0), self.digest(1))
        return self.digest(0)

    def fund(self, address, amount=10):
        self.nodes[0].sendtoaddress(address, amount)

    def registration_tx(self, source, part, options, end=None, settings=None, burn=100, with_owner=True, node=0, extra_outputs=None):
        """A signed registration made by hand (votetokenregistrationscript + createrawtransaction)"""
        n = self.nodes[node]
        args = [source, part, options, end] + ([settings] if settings is not None else [])
        info = n.votetokenregistrationscript(*args)
        assert_equal(info["burn_address"], BURN)
        base = info["authority"][:-1]
        inputs, outputs = [], {}
        if with_owner:
            owner = n.listmyassets(base + "!", True)[base + "!"]["outpoints"][0]
            inputs.append({"txid": owner["txid"], "vout": owner["vout"]})
            outputs[n.getnewaddress()] = {"transfer": {base + "!": 1}}
        rvn = [u for u in n.listunspent() if u["amount"] > burn + 1][0]
        inputs.append({"txid": rvn["txid"], "vout": rvn["vout"]})
        if burn:
            outputs[BURN] = burn
        outputs[n.getnewaddress()] = rvn["amount"] - burn - Decimal("0.01")
        outputs["data"] = info["payload"]
        if extra_outputs:
            outputs.update(extra_outputs)
        signed = n.signrawtransaction(n.createrawtransaction(inputs, outputs))
        assert_equal(signed["complete"], True)
        return signed["hex"], info

    def transfer_tx(self, node, name, amount, to, from_address=None, sighash="ALL"):
        """Moves amount of name (and the rest back) from node's coins, signed with the hash type"""
        n = self.nodes[node]
        coins = n.listmyassets(name, True)[name]["outpoints"]
        inputs, have = [], Decimal(0)
        for c in coins:
            inputs.append({"txid": c["txid"], "vout": c["vout"]})
            have += c["amount"]
            if have >= amount:
                break
        rvn = [u for u in n.listunspent() if u["amount"] > 1][0]
        inputs.append({"txid": rvn["txid"], "vout": rvn["vout"]})
        outputs = {to: {"transfer": {name: amount}}, n.getnewaddress(): rvn["amount"] - Decimal("0.01")}
        if have > amount:
            outputs[n.getnewaddress()] = {"transfer": {name: float(have - amount)}}
        signed = n.signrawtransaction(n.createrawtransaction(inputs, outputs), None, None, sighash)
        assert_equal(signed["complete"], True)
        return signed["hex"]

    def vote(self, name, node=0):
        return self.nodes[node].getvotetoken(name)

    def tallies(self, name, node=0):
        return [o["votes"] for o in self.nodes[node].getvotetokentally(name)["options"]]

    # ----- the test

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.log.info("Assets and assets_v2 active, vote_tokens not yet")
        n0.generate(432)
        self.sync_all()
        while self.status(n0, "assets_v2") != "active":
            self.mine(144)
        self.sync_all()
        assert self.status(n0) in ("defined", "started")
        self.a0 = n0.getnewaddress()
        self.b1, self.b2, self.b3 = n1.getnewaddress(), n1.getnewaddress(), n1.getnewaddress()
        for a in (self.a0, self.a0, self.b1, self.b2, self.b3):
            self.fund(a, 20)
        n0.issue("ACME", 1000, self.a0)
        n0.issue("ZED", 50, self.a0)
        self.mine()
        n0.transfer("ACME", 300, self.b1, "", 0, "", self.a0)
        n0.transfer("ACME", 200, self.b2, "", 0, "", self.a0)
        self.mine()

        self.test_before_activation()
        self.activate()
        self.test_registration()
        self.test_claims()
        self.test_claims_in_one_mempool()
        self.test_cast_and_delegate()
        self.test_signature_rule()
        self.check_level4(self.nodes[0].getblockcount() - self.P + 2)
        self.test_kinds()
        self.test_reorg()
        self.test_expiry_and_pruning()
        self.test_restart_and_reindex()

    def test_before_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Before activation: the RPCs refuse, the mempool refuses, a block takes the payload as data")
        assert_raises_rpc_error(-32600, "vote_tokens is not active", n0.issuevotetoken, "ACME", "EARLY", 2)
        raw, info = self.registration_tx("ACME", "EARLY", 2)
        assert_raises_rpc_error(-26, "vote-tokens-not-active", n0.sendrawtransaction, raw)
        # Mined by hand: plain data, no asset, no vote
        self.mine_raw([raw])
        assert_equal(n0.getassetdata("ACME^EARLY"), None)
        assert_raises_rpc_error(-5, "Unknown vote token", n0.getvotetoken, "ACME^EARLY")
        assert_equal(n0.listvotetokens(), [])
        self.sync_all()

    def mine_raw(self, raws, node=0, expect=None):
        """A block with these transactions on node's tip, made the way a pool makes one"""
        from test_framework.messages import CBlock
        from test_framework.mineable import pool_block
        n = self.nodes[node]
        block = CBlock()
        block.deserialize(BytesIO(bytes.fromhex(pool_block(n, [], n.getnewaddress()))))
        for raw in raws:
            tx = CTransaction()
            tx.deserialize(BytesIO(bytes.fromhex(raw)))
            tx.rehash()
            block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        result = n.submitblock(block.serialize().hex())
        assert_equal(result, expect)
        return block.hash

    def activate(self):
        n0, n1, n2 = self.nodes
        self.log.info("Activate vote_tokens")
        mocktime = self.start + 60
        for _ in range(10):
            set_node_times(self.nodes, mocktime)
            self.mine(144)
            mocktime += 144
            if self.status(n0) == "active":
                break
        assert_equal(self.status(n0), "active")
        assert_equal(self.status(n2), "defined")
        self.sync_all()

    def test_registration(self):
        n0, n1, n2 = self.nodes
        self.log.info("Registration: refusals")
        h = n0.getblockcount()
        raw, _ = self.registration_tx("ACME", "BOARD", 3, h + 200, with_owner=False)
        assert_raises_rpc_error(-26, "bad-vote-missing-owner-token", n0.sendrawtransaction, raw)
        raw, _ = self.registration_tx("ACME", "BOARD", 3, h + 200, burn=99)
        assert_raises_rpc_error(-26, "bad-vote-burn", n0.sendrawtransaction, raw)
        raw, _ = self.registration_tx("ACME", "BOARD", 3, h + 200, burn=0)
        assert_raises_rpc_error(-26, "bad-vote-burn", n0.sendrawtransaction, raw)
        raw, _ = self.registration_tx("NOPE", "BOARD", 3, h + 200, with_owner=False)
        assert_raises_rpc_error(-26, "bad-vote-source-not-found", n0.sendrawtransaction, raw)
        # The snapshot can't be before the block, the window must be 60 blocks at least
        assert_raises_rpc_error(-8, "Invalid heights", n0.votetokenregistrationscript, "ACME", "BOARD", 3, h + 30)
        assert_raises_rpc_error(-8, "1 to 15 options", n0.issuevotetoken, "ACME", "BOARD", 16)
        assert_raises_rpc_error(-8, "source must be", n0.issuevotetoken, "#KYC", "BOARD", 2)
        assert_raises_rpc_error(-8, "bad-vote-name", n0.issuevotetoken, "ACME", "lower", 2)

        self.log.info("Registration: ACME^BOARD with the wallet, snapshot = its block")
        res = n0.issuevotetoken("ACME", "BOARD", 3, None, {"document_hash": "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"})
        assert_equal(len(res["tally_addresses"]), 3)
        self.tally_addresses = res["tally_addresses"]
        # One registration per name in the mempool
        raw, _ = self.registration_tx("ACME", "BOARD", 3)
        assert_raises_rpc_error(-26, "vote-registration-already-in-mempool", n0.sendrawtransaction, raw)
        self.reg_block = self.mine()[0]
        self.P = n0.getblockcount()
        v = self.vote("ACME^BOARD")
        assert_equal((v["source"], v["snapshot_height"], v["registration_height"], v["state"]), ("ACME", self.P, self.P, "open"))
        assert_equal(v["end_height"], self.P + 43200)
        assert_equal([t["tally_address"] for t in v["tallies"]], self.tally_addresses)
        data = n0.getassetdata("ACME^BOARD")
        assert_equal((data["amount"], data["units"], data["reissuable"], data["vote_token"]), (0, 0, 0, True))
        assert_raises_rpc_error(-26, "bad-vote-already-exists", n0.sendrawtransaction, self.registration_tx("ACME", "BOARD", 3)[0])
        # A shorter vote on the same source, for expiry and pruning
        self.E2 = n0.getblockcount() + 1 + 80
        raw, _ = self.registration_tx("ACME", "SHORT", 2, self.E2)
        n0.sendrawtransaction(raw)
        self.mine()
        self.S2 = n0.getblockcount()
        # The cap: four open votes per source
        n0.issuevotetoken("ACME", "THIRD", 2)
        n0.issuevotetoken("ACME", "FOURTH", 2)
        self.mine()
        raw, _ = self.registration_tx("ACME", "FIFTH", 2)
        assert_raises_rpc_error(-26, "bad-vote-too-many-open", n0.sendrawtransaction, raw)
        # node2 (no vote_tokens) took the registrations as data
        self.wait(lambda: n2.getblockcount() == n0.getblockcount())
        assert_equal(n2.getassetdata("ACME^BOARD"), None)
        self.same_state()

    def raw_claim(self, node, address, name, amount, used=()):
        """A claim made by hand: a coin of the holder authorises it"""
        n = self.nodes[node]
        coins = [u for u in n.listunspent(1, 9999999, [address]) if u["amount"] >= 1 and (u["txid"], u["vout"]) not in used]
        if not coins:
            self.fund(address, 5)
            self.mine()
            coins = [u for u in n.listunspent(1, 9999999, [address]) if u["amount"] >= 1 and (u["txid"], u["vout"]) not in used]
        coin = coins[0]
        self.last_coin = (coin["txid"], coin["vout"])
        raw = n.createrawtransaction([{"txid": coin["txid"], "vout": coin["vout"]}],
                                     {address: {"transfer": {name: amount}}, n.getnewaddress(): coin["amount"] - Decimal("0.01")})
        signed = n.signrawtransaction(raw)
        assert_equal(signed["complete"], True)
        return signed["hex"]

    def test_claims(self):
        n0, n1, n2 = self.nodes
        self.log.info("Claims: node1 holds 500 in two addresses, node0 500, of which it moves 100 on without claiming")
        assert_equal(self.vote("ACME^BOARD")["state"], "open")
        rights = n1.getvotetokenrights("ACME^BOARD", self.b1)
        assert_equal((rights["credited"], rights["unspent_snapshot"], rights["claimable"]), (0, 300, 300))
        # node0 moves 100 to b3: the whole snapshot coin is spent, so its 500 are credited to a0 (the change is newer than S)
        n0.transfer("ACME", 100, self.b3, "", 0, "", self.a0)
        self.mine()
        rights = n0.getvotetokenrights("ACME^BOARD", self.a0)
        assert_equal((rights["credited"], rights["unspent_snapshot"], rights["available"]), (500, 0, 500))
        assert_equal(n1.getvotetokenrights("ACME^BOARD", self.b3)["claimable"], 0)

        # Credited rights are claimed with any coin of the holder; one claim per holder in the mempool
        self.fund(self.a0, 5)
        self.fund(self.a0, 5)
        self.mine()
        first = self.raw_claim(0, self.a0, "ACME^BOARD", 100)
        second = self.raw_claim(0, self.a0, "ACME^BOARD", 100, used=[self.last_coin])
        n0.sendrawtransaction(first)
        assert_raises_rpc_error(-26, "vote-claim-already-in-mempool", n0.sendrawtransaction, second)
        self.first_claim = self.mine()[0]
        # node2 refuses the block with the first claim
        time.sleep(3)
        assert_equal(n2.getblockcount(), n0.getblockcount() - 1)
        n0.sendrawtransaction(second)
        self.mine()
        assert_raises_rpc_error(-26, "bad-vote-claim-exceeds-rights", n0.sendrawtransaction, self.raw_claim(0, self.a0, "ACME^BOARD", 301))

        # node1: spends its snapshot coins back to the same addresses and mints
        res = n1.claimvotetokens("ACME^BOARD")
        assert_equal(res["minted"], 500)
        self.mine()
        assert_equal(n1.listmyassets("ACME^BOARD")["ACME^BOARD"], 500)
        assert_equal(n1.getvotetokenrights("ACME^BOARD", self.b1)["claimed"], 300)
        assert_equal(n1.listmyassets("ACME")["ACME"], 600)

        # node0: the rest, in part and to an address of the wallet
        assert_equal(n0.listvotetokenbalances("ACME^BOARD")[0]["claimable"], 300)
        assert_equal(n0.claimvotetokens("ACME^BOARD", None, 120)["minted"], 120)
        self.mine()
        assert_equal(n0.claimvotetokens("ACME^BOARD")["minted"], 180)
        self.mine()
        assert_raises_rpc_error(-6, "Nothing to claim", n0.claimvotetokens, "ACME^BOARD")
        # b3 got its 100 after S: nothing
        self.fund(self.b3, 5)
        self.mine()
        assert_raises_rpc_error(-26, "bad-vote-claim-exceeds-rights", n1.sendrawtransaction, self.raw_claim(1, self.b3, "ACME^BOARD", 1))
        v = self.vote("ACME^BOARD")
        assert_equal((v["minted"], v["claimed"], v["credited"]), (1000, 1000, 1000))
        assert_equal(n0.getassetdata("ACME^BOARD")["amount"], 1000)
        self.same_state()

    def test_claims_in_one_mempool(self):
        n0, n1, n2 = self.nodes
        self.log.info("Claims of two votes on the same source in one mempool; one unconfirmed claim per vote and holder (VP-6)")
        holder = n1.getnewaddress()
        n0.issue("DUO", 100, self.a0)
        self.mine()
        n0.transfer("DUO", 40, holder, "", 0, "", self.a0)
        self.mine()
        for part in ("A", "B", "C"):
            n0.issuevotetoken("DUO", part, 2)
        self.mine()
        # The first claim spends the snapshot coin; the second spends the coin the first sent back and draws on the
        # credit the first gives, so a block has to take them in this order
        first = n1.claimvotetokens("DUO^A")
        assert_equal(first["minted"], 40)
        second = n1.claimvotetokens("DUO^B")
        assert_equal(second["minted"], 40)
        assert first["txid"] in [i["txid"] for i in n1.getrawtransaction(second["txid"], True)["vin"]]
        sync_mempools(self.nodes[:2], timeout=30)
        assert second["txid"] in n0.getrawmempool()
        self.mine()
        assert_equal(n0.getrawmempool(), [])
        assert_equal((self.vote("DUO^A")["minted"], self.vote("DUO^B")["minted"]), (40, 40))
        assert_equal(n1.listmyassets("DUO^B")["DUO^B"], 40)
        # Part of C, then the rest while the first part waits: refused with the reason; after the block it works
        assert_equal(n1.claimvotetokens("DUO^C", None, 15)["minted"], 15)
        assert_raises_rpc_error(-6, "is waiting in the mempool", n1.claimvotetokens, "DUO^C")
        self.mine()
        assert_equal(n1.claimvotetokens("DUO^C")["minted"], 25)
        self.mine()
        assert_raises_rpc_error(-6, "all claimed", n1.claimvotetokens, "DUO^C")
        self.same_state()

    def test_cast_and_delegate(self):
        n0, n1, n2 = self.nodes
        self.log.info("Delegation (a transfer), partial votes, casting; the node keeps the tallies")
        n1.transfer("ACME^BOARD", 200, self.a0)
        self.mine()
        res = n1.castvotetoken("ACME^BOARD", 0, 100)
        assert_equal(res["tally_address"], self.tally_addresses[0])
        self.mine()
        n1.castvotetoken("ACME^BOARD", 2)
        n0.castvotetoken("ACME^BOARD", 1)
        self.mine()
        assert_equal(self.tallies("ACME^BOARD"), [100, 700, 200])
        tally = n0.getvotetokentally("ACME^BOARD", True)
        assert_equal((tally["cast"], tally["not_cast"], tally["winner"], tally["final"]), (1000, 0, 1, False))
        assert_equal(tally["eligible_supply"], 1000)
        assert_equal((tally["quorum_met"], tally["passed"]), (True, True))
        assert_equal(n1.getvotetokentally("ACME^BOARD")["tally_hash"], tally["tally_hash"])
        # A cast vote can't move: nobody has the key of a tally address
        assert self.tally_addresses[0] not in [a for a in n0.listreceivedbyaddress(0, True, True)]
        self.same_state()

    def test_signature_rule(self):
        n0, n1, n2 = self.nodes
        self.log.info("A transaction with a vote token output needs SIGHASH_ALL signatures (VC-8)")
        n0.claimvotetokens("ACME^THIRD", None, 10)
        self.mine()
        raw = self.transfer_tx(0, "ACME^THIRD", 5, n1.getnewaddress(), sighash="SINGLE|ANYONECANPAY")
        assert_raises_rpc_error(-26, "mandatory-script-verify-flag-failed", n0.sendrawtransaction, raw)
        raw = self.transfer_tx(0, "ACME^THIRD", 5, n1.getnewaddress(), sighash="ALL")
        n0.sendrawtransaction(raw)
        self.mine()

    def address_index(self, name, address):
        """node0's address index for one asset and address: unspent outpoints, balance, deltas"""
        n0 = self.nodes[0]
        utxos = n0.getaddressutxos({"addresses": [address], "assetName": name})
        balance = [b["balance"] for b in n0.getaddressbalance({"addresses": [address]}, True) if b["assetName"] == name]
        deltas = [d for d in n0.getaddressdeltas({"addresses": [address], "assetName": name})]
        return set((u["txid"], u["outputIndex"]) for u in utxos), (balance[0] if balance else 0), deltas

    def mocktime_args(self):
        # The clocks were moved forward for the activation: a node on real time would find the blocks too new
        return ["-mocktime=%d" % (self.nodes[0].getblockheader(self.nodes[0].getbestblockhash())["time"] + 60)]

    def check_level4(self, depth):
        """-checklevel=4 over the last depth blocks (disconnect and connect again). Not over blocks with tag or freeze
        transactions: the released node can't do that either (feature-findings.md)."""
        state = self.same_state()
        self.log.info("-checklevel=4 over the last %d blocks" % depth)
        self.restart_node(0, self.extra_args[0] + self.mocktime_args() + ["-checklevel=4", "-checkblocks=%d" % depth])
        assert_equal(self.digest(0), state)
        connect_nodes_bi(self.nodes, 0, 1)

    def test_kinds(self):
        n0, n1, n2 = self.nodes
        self.log.info("Every unique of a root; a restricted source with a frozen holder")
        n0.issue("ART", 1, self.a0)
        n0.issue("BANK", 1, self.a0)
        self.mine()
        n0.issueunique("ART", ["ONE", "TWO", "THREE"], None, self.a0)
        n0.issuequalifierasset("#MEMBER", 10, self.a0)
        self.mine()
        n0.transfer("ART#TWO", 1, self.b1)
        n0.addtagtoaddress("#MEMBER", self.a0)
        n0.addtagtoaddress("#MEMBER", self.b2)
        self.mine()
        n0.issuerestrictedasset("$BANK", 100, "#MEMBER", self.a0)
        self.mine()
        n0.transfer("$BANK", 40, self.b2, "", 0, "", self.a0)
        self.mine()
        n0.issuevotetoken("ART#", "CURATOR", 2)
        n0.issuevotetoken("$BANK", "AGM", 2)
        self.mine()
        assert_equal(n1.claimvotetokens("ART^CURATOR")["minted"], 1)
        assert_equal(n0.claimvotetokens("ART^CURATOR")["minted"], 2)
        self.mine()
        # b2 spends its snapshot coin (to itself): credited; then it is frozen, and can't claim
        n1.transfer("$BANK", 40, self.b2, "", 0, "", self.b2)
        self.mine()
        n0.freezeaddress("$BANK", self.b2)
        self.fund(self.b2, 5)
        self.mine()
        assert_raises_rpc_error(-26, "bad-vote-claim-frozen", n1.sendrawtransaction, self.raw_claim(1, self.b2, "BANK^AGM", 40))
        n0.unfreezeaddress("$BANK", self.b2)
        self.mine()
        assert_equal(n1.claimvotetokens("BANK^AGM")["minted"], 40)
        assert_equal(n0.claimvotetokens("BANK^AGM")["minted"], 60)
        self.mine()
        self.same_state()
        self.kinds_end = n0.getblockcount()

    def test_reorg(self):
        n0, n1, n2 = self.nodes
        self.log.info("Reorganisations: back over claims, casts and the registration, and forward again")
        top = self.same_state()
        height = n0.getblockcount()
        n0.invalidateblock(self.first_claim)
        v = self.vote("ACME^BOARD")
        assert_equal((v["minted"], v["credited"]), (0, 500))
        assert_equal(self.tallies("ACME^BOARD"), [0, 0, 0])
        n0.invalidateblock(self.reg_block)
        assert_raises_rpc_error(-5, "Unknown vote token", n0.getvotetoken, "ACME^BOARD")
        assert_equal(n0.getassetdata("ACME^BOARD"), None)
        n0.reconsiderblock(self.reg_block)
        assert_equal(n0.getblockcount(), height)
        assert_equal(self.digest(0), top)
        # A competing branch on node1, then node0's longer one wins
        disconnect_nodes(n0, 1)
        fork = n1.getblockhash(height - 2)
        n1.invalidateblock(fork)
        n1.generate(5)
        n1.reconsiderblock(fork)  # node1 stays on its own branch (longer), but may take a longer one again
        n0.generate(6)
        connect_nodes_bi(self.nodes, 0, 1)
        self.same_state()

    def test_expiry_and_pruning(self):
        n0, n1, n2 = self.nodes
        self.log.info("ACME^SHORT: claims, then the end; nothing moves after it, and its coins go from E + 61")
        n1.claimvotetokens("ACME^SHORT")
        self.mine()
        n1.castvotetoken("ACME^SHORT", 1, 100)
        self.mine()
        coins = n1.listmyassets("ACME^SHORT", True)["ACME^SHORT"]["outpoints"]
        assert len(coins) >= 1
        while n0.getblockcount() < self.E2 - 1:
            self.mine(min(20, self.E2 - 1 - n0.getblockcount()))
        # A transfer that would land after E stays out of the mempool
        raw = self.transfer_tx(1, "ACME^SHORT", 1, self.b1)
        self.mine()  # block E
        assert_raises_rpc_error(-26, "vote-token-expired", n1.sendrawtransaction, raw)
        assert_equal(self.vote("ACME^SHORT")["state"], "expired")
        assert_equal(n1.listvotetokenbalances("ACME^SHORT")[0]["state"], "expired")
        assert "ACME^SHORT" not in n1.listmyassets()
        # By hand in a block: refused
        self.mine_raw([raw], node=1, expect="bad-vote-expired")
        tally_before = self.tallies("ACME^SHORT")
        self.mine(60)  # up to E + 60
        coin = coins[0]
        assert n1.gettxout(coin["txid"], coin["vout"]) is not None
        holder = n1.gettxout(coin["txid"], coin["vout"])["scriptPubKey"]["addresses"][0]
        held = self.address_index("ACME^SHORT", holder)
        assert (coin["txid"], coin["vout"]) in held[0], held
        before_prune = self.same_state()
        prune_block = self.mine()[0]  # E + 61
        assert_equal(n1.gettxout(coin["txid"], coin["vout"]), None)
        # node0's address index: the pruned coins are no longer unspent, the balance is 0, the history says when
        pruned = self.address_index("ACME^SHORT", holder)
        assert_equal((pruned[0], pruned[1]), (set(), 0))
        prune_height = n0.getblockcount()
        assert any(d["height"] == prune_height and d["satoshis"] < 0 for d in pruned[2]), pruned[2]
        v = self.vote("ACME^SHORT")
        assert_equal((v["state"], v["pruned"], v["live_coins"]), ("pruned", True, 0))
        assert_equal(self.tallies("ACME^SHORT"), tally_before)
        after_prune = self.same_state()
        # Undo of the pruning puts the coins back
        n0.invalidateblock(prune_block)
        assert_equal(self.digest(0), before_prune)
        assert n0.gettxout(coin["txid"], coin["vout"]) is not None
        assert_equal(self.address_index("ACME^SHORT", holder), held)
        n0.reconsiderblock(prune_block)
        assert_equal(self.digest(0), after_prune)
        assert_equal(n0.gettxout(coin["txid"], coin["vout"]), None)
        assert_equal(self.address_index("ACME^SHORT", holder), pruned)
        self.prune_height = n0.getblockcount()

    def test_restart_and_reindex(self):
        n0, n1, n2 = self.nodes
        self.log.info("Restart, -reindex, -reindex-chainstate, -checklevel=4")
        state = self.same_state()
        height = n0.getblockcount()
        mock = self.mocktime_args()
        self.restart_node(0, self.extra_args[0] + mock)
        assert_equal(self.digest(0), state)
        self.restart_node(1, self.extra_args[1] + mock + ["-reindex"])
        self.wait(lambda: n1.getblockcount() == height, timeout=120)
        assert_equal(self.digest(1), state)
        self.restart_node(1, self.extra_args[1] + mock + ["-reindex-chainstate"])
        self.wait(lambda: n1.getblockcount() == height, timeout=120)
        assert_equal(self.digest(1), state)
        connect_nodes_bi(self.nodes, 0, 1)
        self.same_state()
        # Level 4 over the reorganisations, the end and the pruning (after the tag blocks of test_kinds)
        self.check_level4(height - self.kinds_end)


if __name__ == '__main__':
    VoteTokensTest().main()
