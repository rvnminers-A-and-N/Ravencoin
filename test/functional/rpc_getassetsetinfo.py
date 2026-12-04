#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""getassetsetinfo: statistics and one digest of the asset state at the tip.

Nodes:
  node0  with -assetindex and -addressindex
  node1  without the indexes

Covers the serialization (the digest is recomputed here from the lines), the counts, a node without the asset index, balances
on key hashes and on P2SH, a block without assets, a reorganisation and its way back, restart, and the help text.
"""

import hashlib

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, connect_nodes_bi, sync_blocks

COIN = 100000000
KINDS = {"A": "assets", "O": "owner_tokens", "B": "balances", "T": "tags", "F": "frozen_addresses", "V": "verifiers",
         "G": "global_freezes", "M": "mineable_schedules"}


class GetAssetSetInfoTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [["-assetindex", "-addressindex"], []]

    def mine(self, n=1):
        hashes = self.nodes[0].generate(n)
        sync_blocks(self.nodes)
        return hashes

    def script(self, address):
        return self.nodes[0].validateaddress(address)["scriptPubKey"]

    def info(self, node=None):
        """getassetsetinfo with the lines, checked against the documented serialization; both nodes agree"""
        node = node or self.nodes[0]
        info = node.getassetsetinfo(True)
        lines = info["lines"]
        assert_equal(lines, sorted(lines, key=lambda line: line.encode()))
        assert_equal(info["digest"], hashlib.sha256(b"".join(line.encode() + b"\n" for line in lines)).hexdigest())
        other = len(lines)
        for kind, field in KINDS.items():
            count = len([line for line in lines if line.split("|")[0] == kind])
            assert_equal(info[field], count)
            other -= count
        assert_equal(info["other_records"], other)
        assert_equal(info["version"], 1)
        assert_equal(info["bestblock"], node.getbestblockhash())
        assert_equal(info["height"], node.getblockcount())
        short = node.getassetsetinfo()
        assert_equal(short.pop("lines"), len(lines))
        assert_equal(short, {k: v for k, v in info.items() if k != "lines"})
        return info

    def balances(self, info, name):
        return {line.split("|")[2]: int(line.split("|")[3]) for line in info["lines"] if line.startswith("B|%s|" % name)}

    def run_test(self):
        n0, n1 = self.nodes
        assert "getassetsetinfo" in n0.help()
        assert "SHA256 of the lines" in n0.help("getassetsetinfo")

        self.log.info("assets_v2 is active on regtest from block 432; no assets yet")
        n0.generate(432)
        sync_blocks(self.nodes)
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"], "active")
        empty = self.info()
        assert_equal((empty["assets"], empty["owner_tokens"], empty["balances"], empty["asset_outputs"], empty["lines"]), (0, 0, 0, 0, []))
        assert_equal(empty["digest"], hashlib.sha256(b"").hexdigest())
        assert_equal(self.info(n1), empty)

        self.log.info("Assets, a tag, a restricted asset with a verifier, a frozen holder and a global freeze")
        holder, tagged = n0.getnewaddress(), n0.getnewaddress()
        n0.issue("SETINFO", 1000, holder)
        n0.issue("SEC", 1)
        n0.issuequalifierasset("#KYC", 5)
        self.mine()
        n0.addtagtoaddress("#KYC", tagged)
        self.mine()
        n0.issuerestrictedasset("$SEC", 50, "#KYC", tagged)
        self.mine()
        n0.freezeaddress("$SEC", tagged)
        self.mine()
        n0.freezerestrictedasset("$SEC")
        self.mine()
        first = self.info()
        assert_equal(self.info(n1), first)
        assert_equal((first["assets"], first["owner_tokens"], first["tags"], first["frozen_addresses"], first["verifiers"],
                      first["global_freezes"]), (4, 2, 1, 1, 1, 1))
        assert_equal(self.balances(first, "SETINFO"), {self.script(holder): 1000 * COIN})
        assert_equal(self.balances(first, "$SEC"), {self.script(tagged): 50 * COIN})
        assert_equal(sum(self.balances(first, "#KYC").values()), 5 * COIN)
        assert "O|SETINFO!|" in "".join(first["lines"])
        assert "T|#KYC|" + self.script(tagged) in first["lines"]
        assert "F|$SEC|" + self.script(tagged) in first["lines"]
        assert "V|$SEC|KYC" in first["lines"]
        assert "G|$SEC" in first["lines"]
        # every output with an asset or an owner token is counted, and each balance has at least one
        assert first["asset_outputs"] >= first["balances"] + first["owner_tokens"]

        self.log.info("A block without assets: the same state at another block")
        state = n0.getassetstatedigest()["digest"]
        self.mine()
        idle = self.info()
        assert_equal(idle["height"], first["height"] + 1)
        assert_equal(idle["digest"], first["digest"])

        self.log.info("A transfer changes the balances and nothing else")
        other = n0.getnewaddress()
        n0.transfer("SETINFO", 100, other)
        moved_block = self.mine()[0]
        moved = self.info()
        assert moved["digest"] != first["digest"]
        assert_equal(n0.getassetstatedigest()["digest"], state)
        got = self.balances(moved, "SETINFO")
        assert_equal(got[self.script(other)], 100 * COIN)
        assert_equal(sum(got.values()), 1000 * COIN)
        assert_equal([line for line in moved["lines"] if not line.startswith("B|")], [line for line in first["lines"] if not line.startswith("B|")])
        assert_equal(self.info(n1), moved)

        self.log.info("Units on a P2SH address are a balance of the script hash")
        p2sh = n0.addmultisigaddress(1, [n0.validateaddress(n0.getnewaddress())["pubkey"]])
        n0.transfer("SETINFO", 7, p2sh)
        self.mine()
        hashed = self.info()
        assert_equal(self.balances(hashed, "SETINFO")[self.script(p2sh)], 7 * COIN)
        assert_equal(len(self.script(p2sh)), 46)
        assert_equal(self.info(n1), hashed)

        self.log.info("A reorganisation returns to the earlier digest, and the way back to the later one")
        for node in self.nodes:
            node.invalidateblock(moved_block)
            back = self.info(node)
            assert_equal((back["height"], back["bestblock"], back["digest"], back["lines"]),
                         (idle["height"], idle["bestblock"], idle["digest"], idle["lines"]))
            node.reconsiderblock(moved_block)
        sync_blocks(self.nodes)
        assert_equal(self.info(), hashed)
        assert_equal(self.info(n1), hashed)

        self.log.info("Restart: the same from disk")
        self.stop_nodes()
        self.start_nodes()
        connect_nodes_bi(self.nodes, 0, 1)
        assert_equal(self.info(), hashed)
        assert_equal(self.info(n1), hashed)


if __name__ == '__main__':
    GetAssetSetInfoTest().main()
