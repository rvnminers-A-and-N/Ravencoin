#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Data directories between Raven 4.8.0 and a version with assets_v2 (mineable assets), both ways.

The base release is the program in the environment variable RAVEND_BASE; skipped without it.

node0  with assets_v2 from the start
node1  the data directory that changes versions

Covers: assets, restricted assets, tags, freezes, verifiers, messages, snapshots, indexes, balances and the coins digest
of a directory written by the base release, read by the new version and by the base release again; first starts that
are cut short at many points; a late upgrade after activation, without and with registrations in between; going back
with registrations and claims in the chain; registrations that the base release connected or disconnected.
"""

import hashlib
import json
import os
import resource
import shutil
import subprocess
import time

from test_framework.test_framework import RavenTestFramework, SkipTest
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, set_node_times, wait_until
from test_framework.util import sync_blocks as sync_by_peers
from test_framework.mineable import pool_block

IPFS = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"
INDEXES = ["-assetindex", "-addressindex", "-txindex", "-timestampindex", "-spentindex"]


def feed(source, target):
    """Give target source's blocks that it doesn't have, from the fork on, until it refuses one. Peers can't do that past the
    activation: nodes with assets_v2 disconnect the base release there (A-8)."""
    height = target.getblockcount()
    while height > 0 and target.getblockhash(height) != source.getblockhash(min(height, source.getblockcount())):
        height -= 1
    for h in range(height + 1, source.getblockcount() + 1):
        if target.submitblock(source.getblock(source.getblockhash(h), False)) not in (None, "duplicate"):
            return


def sync_blocks(nodes, timeout=60):
    """The best tip on every node, by peers or by submitblock"""
    best = max(nodes, key=lambda n: n.getblockcount())
    for node in nodes:
        if node is not best:
            feed(best, node)
    sync_by_peers(nodes, timeout=timeout)


class MineableUpgradeTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.start = int(time.time()) + 3600
        self.old_args = INDEXES + ["-bypassdownload"]
        self.new_args = self.old_args + ["-vbparams=assets_v2:%d:999999999999" % self.start]
        self.extra_args = [self.new_args, self.old_args]
        self.clock = 0

    def setup_network(self):
        self.base = os.getenv("RAVEND_BASE")
        if not self.base or not os.path.exists(self.base):
            raise SkipTest("RAVEND_BASE is not set to a Raven 4.8.0 ravend")
        self.new = os.getenv("RAVEND", "ravend")
        self.add_nodes(2, self.extra_args, binary=[None, self.base])
        self.start_nodes()
        connect_nodes_bi(self.nodes, 0, 1)

    # -- versions

    def use(self, version, extra=()):
        """(Re)start node1 as the other version on its data directory"""
        n1 = self.nodes[1]
        if n1.running:
            self.stop_node(1)
        n1.args[0] = self.new if version == "new" else self.base
        args = (self.new_args if version == "new" else self.old_args) + list(extra)
        if self.clock:
            args.append("-mocktime=%d" % self.clock)
        self.start_node(1, args)

    def refused(self, version, extra=()):
        """What node1 says if it does not start as that version; None if it does"""
        n1 = self.nodes[1]
        if n1.running:
            self.stop_node(1)
        args = (self.new_args if version == "new" else self.old_args) + list(extra)
        if self.clock:
            args.append("-mocktime=%d" % self.clock)
        n1.args[0] = self.new if version == "new" else self.base
        log = os.path.join(self.options.tmpdir, "refused.log")
        with open(log, "w+") as f:
            try:
                n1.start(args, stderr=f)
                n1.wait_for_rpc_connection()
                return None
            except AssertionError as e:
                assert "during initialization" in str(e), e
                n1.running = False
                n1.process = None
                f.seek(0)
                return f.read()

    def rebuild(self):
        """The base release was at assets_v2's blocks: the new version says so, and rebuilds the chain state when told"""
        message = self.refused("new")
        assert message is not None and "connected by a version without it" in message and "-reindex-chainstate" in message, message
        self.use("new", ["-reindex-chainstate"])
        # the rebuild goes on after the node answers
        def done():
            info = self.nodes[1].getblockchaininfo()
            return info["blocks"] == info["headers"] or any(t["status"] == "invalid" for t in self.nodes[1].getchaintips())
        wait_until(done, err_msg="reindex-chainstate", timeout=300)

    def cut_short(self, limit, extra=()):
        """Run the new version on node1's directory until it writes a file beyond limit bytes: the system ends it there, in
        the middle of the write (status -25). With a high limit it gets through the start and stops itself."""
        def limits():
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
        args = [self.new] + self.nodes[1].args[1:] + self.new_args + list(extra) + ["-printtoconsole", "-disablewallet", "-stopafterblockimport"]
        if self.clock:
            args.append("-mocktime=%d" % self.clock)
        status = subprocess.call(args, preexec_fn=limits, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300)
        # The next start writes a new one; the framework must not read this
        cookie = os.path.join(self.nodes[1].datadir, "regtest", ".cookie")
        if os.path.exists(cookie):
            os.remove(cookie)
        return status

    # -- state

    def state(self, node, mineable=False):
        """Everything the node says about assets, balances and coins"""
        out = {"tip": node.getbestblockhash(), "coins": node.gettxoutsetinfo()}
        out["coins"].pop("disk_size", None)
        # The base release refuses "&" names as arguments, also where it lists them
        names = sorted(n for n in node.listassets("*", False, 1000) if mineable or n[0] != "&")
        out["assets"] = node.listassets("*", True, 1000)
        owners = [n + "!" for n in names if n[0] not in "#$&" and "#" not in n and "~" not in n]
        out["holders"] = {n: node.listaddressesbyasset(n) for n in names + owners}
        # without the fields that only the new version shows (version 2 records), so that both versions can be compared
        V2_FIELDS = ("version", "issue_version", "metadata_mutable", "remintable", "burned_total", "currently_burned", "reminted_total",
                     "circulating", "permanent_ipfs_hash", "permanent_txid")
        out["data"] = {n: {k: v for k, v in node.getassetdata(n).items() if k not in V2_FIELDS} for n in names}
        addresses = sorted(set(a for h in out["holders"].values() for a in h))
        out["by_address"] = {a: node.listassetbalancesbyaddress(a) for a in addresses}
        out["tags"] = {a: node.listtagsforaddress(a) for a in addresses}
        out["tagged"] = {n: sorted(node.listaddressesfortag(n)) for n in names if n[0] == "#"}
        out["restrictions"] = {a: node.listaddressrestrictions(a) for a in addresses}
        out["global"] = node.listglobalrestrictions()
        out["verifiers"] = {n: node.getverifierstring(n) for n in names if n[0] == "$"}
        out["index"] = {a: node.getaddressbalance({"addresses": [a]}, True) for a in addresses}
        out["deltas"] = {a: node.getaddressdeltas({"addresses": [a]}) for a in addresses}
        out["wallet"] = [node.getbalance(), node.listmyassets("*", True), sorted(node.listunspent(0), key=lambda u: (u["txid"], u["vout"]))]
        out["channels"] = sorted(node.viewallmessagechannels())
        out["messages"] = sorted(node.viewallmessages(), key=lambda m: json.dumps(m, sort_keys=True))
        out["snapshot_requests"] = node.listsnapshotrequests()
        out["snapshots"] = [node.getsnapshot(n, h) for n, h in self.snapshots]
        return out

    def digest(self, state):
        return hashlib.sha256(json.dumps(state, sort_keys=True, default=str).encode()).hexdigest()

    def same(self, a, b, what):
        for key in a:
            assert_equal((what, key, json.dumps(a[key], sort_keys=True, default=str)), (what, key, json.dumps(b[key], sort_keys=True, default=str)))
        assert_equal(self.digest(a), self.digest(b))

    def save(self, name):
        if self.nodes[1].running:
            self.stop_node(1)
        path = os.path.join(self.options.tmpdir, "saved-" + name)
        shutil.copytree(os.path.join(self.nodes[1].datadir, "regtest"), path)

    def load(self, name):
        if self.nodes[1].running:
            self.stop_node(1)
        path = os.path.join(self.nodes[1].datadir, "regtest")
        shutil.rmtree(path)
        shutil.copytree(os.path.join(self.options.tmpdir, "saved-" + name), path)

    def mine(self, n=1):
        self.nodes[1].generate(n)

    # -- the test

    def run_test(self):
        self.write_base_data()
        self.before_activation()
        self.activate()
        self.late_upgrade()
        self.cut_short_starts("active", ["-reindex-chainstate"])
        self.late_upgrade_with_registrations()
        self.back_with_claims()
        self.disconnected_by_base()

    def write_base_data(self):
        n1 = self.nodes[1]
        self.log.info("Write a data directory with %s" % n1.getnetworkinfo()["subversion"])
        self.mine(500)
        while any(d["status"] != "active" for k, d in n1.getblockchaininfo()["bip9_softforks"].items() if k not in ("transfer_overflow", "testdummy")):
            self.mine(100)
        n1.issue("ROOT", 1000, "", "", 2, True, True, IPFS)
        self.mine()
        n1.issue("ROOT/SUB", 500)
        n1.issue("OTHER", 10)
        self.mine()
        n1.issueunique("ROOT", ["one", "two"])
        n1.issue("ROOT~CHAN")
        n1.issuequalifierasset("#KYC", 5)
        self.mine()
        n1.issuequalifierasset("#KYC/#US", 2)
        self.mine()
        holder, frozen = n1.getnewaddress(), n1.getnewaddress()
        for address in (holder, frozen):
            n1.addtagtoaddress("#KYC", address)
        self.mine()
        n1.addtagtoaddress("#KYC/#US", holder)
        n1.issuerestrictedasset("$ROOT", 1000, "#KYC", holder)
        self.mine()
        n1.transferfromaddress("$ROOT", holder, 200, frozen)
        self.mine()
        n1.freezeaddress("$ROOT", frozen)
        n1.transfer("ROOT", 12.5, n1.getnewaddress())
        n1.reissue("ROOT", 100, n1.getnewaddress())
        self.mine()
        n1.issuerestrictedasset("$OTHER", 7, "!#KYC", n1.getnewaddress())
        self.mine()
        n1.freezerestrictedasset("$OTHER")
        self.mine()
        n1.subscribetochannel("ROOT~CHAN")
        n1.subscribetochannel("ROOT!")
        self.mine()
        n1.sendmessage("ROOT~CHAN", IPFS)
        self.mine()
        n1.sendmessage("ROOT!", IPFS)
        self.mine()
        height = n1.getblockcount() + 2
        self.snapshots = [("ROOT", height), ("$ROOT", height)]
        for name, h in self.snapshots:
            n1.requestsnapshot(name, h)
        self.mine(3)
        n1.requestsnapshot("OTHER", n1.getblockcount() + 5000)
        self.first = self.state(n1)
        assert_equal(len(self.first["messages"]), 2)
        assert_equal([len(s["owners"]) for s in self.first["snapshots"]][1], 2)
        assert_equal(len(self.first["assets"]), 10)
        sync_blocks(self.nodes)
        self.save("base")

    def before_activation(self):
        n1 = self.nodes[1]
        self.log.info("Before activation: the new version on it, the base release again, and the new version again")
        self.load("base")
        self.use("new")
        self.same(self.first, self.state(n1), "new version")
        assert_equal(n1.listmineableassets(), [])
        n1.transfer("ROOT", 1, n1.getnewaddress())
        n1.addtagtoaddress("#KYC/#US", n1.getnewaddress())
        self.mine(3)
        new = self.state(n1)
        self.use("base")
        self.same(new, self.state(n1), "base release after the new version")
        n1.transfer("ROOT", 2, n1.getnewaddress())
        self.mine(2)
        again = self.state(n1)
        self.use("base", ["-checklevel=3", "-checkblocks=50"])
        self.same(again, self.state(n1), "base release, blocks checked")
        self.use("new", ["-checklevel=3", "-checkblocks=50"])
        self.same(again, self.state(n1), "new version, blocks checked")
        self.use("new", ["-reindex-chainstate"])
        wait_until(lambda: self.nodes[1].getbestblockhash() == again["tip"], err_msg="reindex-chainstate", timeout=300)
        rebuilt = self.state(n1)
        # Messages, snapshots and their requests are not chain state
        self.same({k: v for k, v in again.items() if k in ("coins", "assets", "holders", "data", "tags", "restrictions", "global", "verifiers")},
                  {k: v for k, v in rebuilt.items() if k in ("coins", "assets", "holders", "data", "tags", "restrictions", "global", "verifiers")}, "rebuilt")
        self.cut_short_starts("base")

    def cut_short_starts(self, name, extra=()):
        """extra: what the new version needs on that directory (after a late upgrade: -reindex-chainstate)"""
        n1 = self.nodes[1]
        self.load(name)
        self.use("base")
        before = self.state(n1)
        self.stop_node(1)
        # From the first byte to past the start; ten points keep the test within the runner's time on a busy machine
        points = (0, 40, 100, 200, 400, 1000, 4000, 2**16, 2**20, 2**25)
        results = []
        for limit in points:
            self.load(name)
            results.append(self.cut_short(limit, extra))
            self.use("new", extra)
            wait_until(lambda: n1.getbestblockhash() == before["tip"], err_msg="tip after a start cut short", timeout=300)
            self.same(before, self.state(n1), "after a start cut short at %d" % limit)
            self.stop_node(1)
            # Cut short again on what is there now, then back to the base release
            self.cut_short(limit, extra)
            self.use("base")
            self.same(before, self.state(n1), "base release after it")
        self.log.info("First starts cut short (%s): exit status %s" % (name, results))
        assert any(r < 0 for r in results)
        self.load(name)

    def activate(self):
        n0, n1 = self.nodes
        self.log.info("Activate assets_v2, signalled by node0")
        self.load("base")
        self.use("base")
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes)
        n1.sendtoaddress(n0.getnewaddress(), 20000)
        n1.transfer("OTHER!", 1, n0.getnewaddress())
        n1.transfer("ROOT!", 1, n0.getnewaddress())
        self.mine()
        sync_blocks(self.nodes)
        self.clock = self.start + 60
        for _ in range(8):
            set_node_times(self.nodes, self.clock)
            n0.generate(144)
            self.clock += 144
            if n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"] == "active":
                break
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"], "active")
        n0.generate(3)
        sync_blocks(self.nodes)
        self.save("active")

    def late_upgrade(self):
        n0, n1 = self.nodes
        self.log.info("A late upgrade: the base release followed past the activation, nothing was registered")
        self.use("base")
        before = self.state(n1)
        self.rebuild()
        self.same(before, self.state(n1), "late upgrade")
        self.use("base")
        self.same(before, self.state(n1), "and back")

    def late_upgrade_with_registrations(self):
        n0, n1 = self.nodes
        self.log.info("A late upgrade with a registration in between: the chain state has to be rebuilt")
        self.load("active")
        self.use("base")
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes)
        n0.issuemineable("OTHER", 2000, 100, 5, 0, 10)
        n0.generate(4)
        sync_blocks(self.nodes)
        self.save("registered-by-base")
        message = self.refused("new")
        assert message is not None and "connected by a version without it" in message and "-reindex-chainstate" in message, message
        # Nothing is lost by trying: the base release still reads it
        self.use("base")
        assert_equal(n1.getbestblockhash(), n0.getbestblockhash())
        self.use("new", ["-reindex-chainstate"])
        wait_until(lambda: self.nodes[1].getbestblockhash() == n0.getbestblockhash(), err_msg="reindex-chainstate", timeout=300)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())
        assert_equal(n1.getassetdata("&OTHER"), n0.getassetdata("&OTHER"))
        self.save("new")

        self.log.info("The base release stops at the first claim; the new version goes on from there")
        self.load("registered-by-base")
        self.use("base")
        connect_nodes_bi(self.nodes, 0, 1)
        n0.generate(6)
        last = n0.getmineableinfo("&OTHER")["start_height"] + 4
        feed(n0, n1)
        wait_until(lambda: self.nodes[1].getblockcount() >= last, err_msg="the blocks before the claim", timeout=60)
        time.sleep(3)
        assert_equal(n1.getblockcount(), last)
        assert_equal(n0.getmineableinfo("&OTHER")["minted"], 100)
        message = self.refused("new")
        assert message is not None
        self.use("new", ["-reindex-chainstate"])
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes, timeout=120)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())
        a, b = self.state(n0, True), self.state(n1, True)
        for key in ("coins", "assets", "holders", "data", "by_address", "tags", "restrictions", "global", "verifiers", "index", "deltas"):
            assert_equal((key, json.dumps(a[key], sort_keys=True, default=str)), (key, json.dumps(b[key], sort_keys=True, default=str)))

    def back_with_claims(self):
        n0, n1 = self.nodes
        self.log.info("Back to the base release with claims among the last blocks")
        self.save("claims")
        tip = n0.getbestblockhash()
        message = self.refused("base")
        assert message is not None and "Corrupted block database detected" in message and "-reindex" in message, message
        self.use("new")
        assert_equal(n1.getbestblockhash(), tip)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())

        self.log.info("... with -reindex it stops before the first claim, and the new version needs a -reindex-chainstate after it")
        self.use("base", ["-reindex"])
        wait_until(lambda: self.nodes[1].getblockcount() >= n0.getmineableinfo("&OTHER")["start_height"] + 4, err_msg="reindex", timeout=300)
        time.sleep(3)
        assert_equal(n1.getblockcount(), n0.getmineableinfo("&OTHER")["start_height"] + 4)
        message = self.refused("new")
        assert message is not None and "connected by a version without it" in message, message
        self.save("reindexed-by-base")
        # Its -reindex marked the block with the claim as invalid, which -reindex-chainstate keeps and -reindex doesn't
        claim = n0.getblockhash(n0.getmineableinfo("&OTHER")["start_height"] + 5)
        self.use("new", ["-reindex-chainstate"])
        wait_until(lambda: self.nodes[1].getblockcount() >= n0.getmineableinfo("&OTHER")["start_height"] + 4, err_msg="reindex-chainstate", timeout=300)
        time.sleep(3)
        assert_equal(n1.getblockcount(), n0.getmineableinfo("&OTHER")["start_height"] + 4)
        assert "invalid" in [t["status"] for t in n1.getchaintips()]
        n1.reconsiderblock(claim)
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes, timeout=120)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())
        self.load("reindexed-by-base")
        self.use("new", ["-reindex"])
        wait_until(lambda: self.nodes[1].getblockcount() >= n0.getmineableinfo("&OTHER")["start_height"] + 5, err_msg="reindex", timeout=300)
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes, timeout=120)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())

        self.log.info("Back to the base release with claims only in older blocks: it starts, shows the units, and can't go on at the next claim")
        while n0.getblockcount() % 5 != n0.getmineableinfo("&OTHER")["start_height"] % 5:
            n0.generate(1)
        pool = n0.getnewaddress()
        for _ in range(8):
            assert_equal(n0.submitblock(pool_block(n0, [], pool)), None)
        sync_blocks(self.nodes)
        before = self.state(n1)
        self.use("base")
        self.same(before, self.state(n1), "base release with claims in older blocks")
        assert_equal(n1.listassets("&*"), ["&OTHER"])
        assert any("&OTHER" in b for b in before["by_address"].values())
        # It mines blocks that the new version takes, after a rebuild: what the base release connected has no undo data
        self.mine(2)
        info = n0.getmineableinfo("&OTHER")
        self.rebuild()
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.nodes)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())
        assert_equal(n1.getmineableinfo("&OTHER")["payouts_claimed"], info["payouts_claimed"])
        n0.generate(1)
        sync_blocks(self.nodes)
        assert_equal(n1.getmineableinfo("&OTHER")["backlog"], 0)
        assert_equal(n1.listmineableassets(), n0.listmineableassets())

    def disconnected_by_base(self):
        n0, n1 = self.nodes
        self.log.info("A registration that the base release disconnected: no trace of it is left, and it can be made again")
        disconnect_nodes(n0, 1)
        n0.issuemineable("ROOT", 500, 100, 50)
        block = n0.generate(1)[0]
        fund_address = n0.getmineableinfo("&ROOT")["fund_address"]
        assert_equal(n1.submitblock(n0.getblock(block, False)), None)
        for _ in range(8):
            raw = pool_block(n0, [], n0.getnewaddress())
            assert_equal(n0.submitblock(raw), None)
            assert_equal(n1.submitblock(raw), None)
        assert_equal(n1.getassetdata("&ROOT")["amount"], 0)
        self.save("registered")
        self.use("base")
        n1.invalidateblock(block)
        fork = n1.getbestblockhash()
        assert_equal(n1.submitblock(pool_block(n1, [], n1.getnewaddress())), None)  # without the registration
        new = n1.getbestblockhash()
        self.rebuild()
        wait_until(lambda: n1.getbestblockhash() == new, err_msg="reindex-chainstate", timeout=300)
        assert n1.getbestblockhash() != fork
        assert_raises_rpc_error(-8, "No mineable asset", n1.getmineableinfo, "&ROOT")
        assert_equal(n1.getassetdata("&ROOT"), None)
        assert_equal(n1.listassets("&*"), ["&OTHER"])
        # Its balance in the address index went with it (-assetindex)
        assert "&ROOT" not in n1.listassetbalancesbyaddress(fund_address)
        assert_equal(n1.listaddressesbyasset("&ROOT"), {})
        n1.reconsiderblock(block)
        assert_equal(n1.getbestblockhash(), n0.getbestblockhash())
        assert_equal(n1.listmineableassets(), n0.listmineableassets())
        assert_equal(n1.getassetdata("&ROOT")["amount"], 0)

        self.log.info("... and one that it connected again in another block, so that the old record is there: to be rebuilt")
        self.load("registered")
        self.use("base")
        n1.invalidateblock(block)
        self.mine()
        assert_equal(len(n1.getblock(n1.getbestblockhash())["tx"]), 2)
        message = self.refused("new")
        assert message is not None and "connected by a version without it" in message, message


if __name__ == '__main__':
    MineableUpgradeTest().main()
