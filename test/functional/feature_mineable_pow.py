#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Mineable assets with real KAWPOW blocks at the lowest difficulty.

Regtest switches to KAWPOW in 2083 (chainparams.cpp), so the nodes' clocks are set to a later date. Nothing else is special.

node0  miner, pool and wallet
node1  checks every block again

Covers: claims by the node's own miner; a pool that uses the node's coinbase (pprpcheader, pprpcepoch, pprpcsb), also with
a wrong mix hash, and a nonce that misses the target; a pool that builds its own coinbase (submitblock), with and
without claims, with a wrong claim, mix hash and declared height; the two example coinbases of the pool guide
(docs/proposals/mineable-assets-pools.md), with only the keys, the height and the coins replaced.
"""

from io import BytesIO
import json
import os
import struct

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, sync_blocks, wait_until
from test_framework.messages import COIN, CBlock, CTransaction, CTxOut, hash256
from test_framework.mineable import pool_block, push, transfer_suffix

NAME = "&MYCORPCOIN"


class MineablePowTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [["-assetindex", "-bypassdownload"]] * 2
        self.mocktime = 3600000000  # 2084

    def clock(self):
        return ["-mocktime=%d" % self.mocktime]

    def wait_for_tip(self, tip):
        wait_until(lambda: self.nodes[0].getbestblockhash() == tip, err_msg="tip after the restart", timeout=300)

    def coinbase_assets(self, height):
        node = self.nodes[1]
        out = []
        for vout in node.getblock(node.getblockhash(height), 2)["tx"][0]["vout"]:
            if "asset" in vout["scriptPubKey"]:
                out.append((vout["scriptPubKey"]["addresses"][0], vout["scriptPubKey"]["asset"]["amount"]))
        return out

    def search(self, header_hash, height, target, hit=True):
        """What a miner does: the first nonce whose hash meets the target (or, with hit False, misses it), and its mix"""
        for nonce in range(0, 10000):
            result = self.nodes[0].getkawpowhash(header_hash, "00", "%x" % nonce, height, target)
            if (result["meets_target"] == "true") == hit:
                return nonce, result["mix_hash"]
        raise AssertionError("no nonce")

    def header(self, block, height, nonce=None, mix=None):
        """The header that is hashed, or with a nonce and a mix hash the one in a block"""
        raw = struct.pack("<i", block.nVersion) + block.hashPrevBlock.to_bytes(32, "little") + block.hashMerkleRoot.to_bytes(32, "little")
        raw += struct.pack("<III", block.nTime, block.nBits, height)
        if nonce is not None:
            raw += struct.pack("<Q", nonce) + bytes.fromhex(mix)[::-1]
        return raw

    def solve(self, block, height, declared=None, wrong_mix=False):
        """A block for submitblock. declared: another height in the header"""
        declared = height if declared is None else declared
        target = "%064x" % ((block.nBits & 0xffffff) << (8 * ((block.nBits >> 24) - 3)))
        nonce, mix = self.search(hash256(self.header(block, declared))[::-1].hex(), declared, target)
        if wrong_mix:
            mix = "%064x" % (int(mix, 16) ^ 1)
        return (self.header(block, declared, nonce, mix) + block.serialize()[80:]).hex()

    def pool(self, claims, **kwargs):
        """The pool's block, not solved"""
        block = CBlock()
        block.deserialize(BytesIO(bytes.fromhex(pool_block(self.nodes[0], claims, self.pool_address, **kwargs))))
        return block

    def submit(self, block, result=None, **kwargs):
        """The same verdict from both nodes"""
        raw = self.solve(block, self.nodes[0].getblockcount() + 1, **kwargs)
        assert_equal(self.nodes[0].submitblock(raw), result)
        second = self.nodes[1].submitblock(raw)
        if result is None:
            # It may have come from node0 already
            assert second in (None, "duplicate", "inconclusive", "duplicate-inconclusive"), second
            sync_blocks(self.nodes)
        else:
            # Blocks with good work are relayed before they are checked further, so node1 may have judged it already
            assert second in (result, "duplicate", "duplicate-invalid", "duplicate-inconclusive"), second
        assert_equal(self.nodes[0].getbestblockhash(), self.nodes[1].getbestblockhash())

    def claims(self):
        return self.nodes[0].getblocktemplate()["mineable"]["claims"]

    def guide_block(self, vector):
        """A block with the coinbase of the pool guide. Returns it and what its claim creates."""
        n0 = self.nodes[0]
        tmpl = n0.getblocktemplate()
        block = self.pool([])
        own = block.vtx[0]
        coinbase = CTransaction()
        coinbase.deserialize(BytesIO(bytes.fromhex(vector["coinbase"])))
        assert_equal(coinbase.vin[0].scriptSig, push(struct.pack("<i", vector["height"])[:3]) + push(b"pool"))
        coinbase.vin[0].scriptSig = own.vin[0].scriptSig + push(b"pool")
        keys = {b"\x11" * 20: bytes.fromhex(n0.validateaddress(self.pool_address)["scriptPubKey"])[3:23],
                b"\x22" * 20: bytes.fromhex(n0.validateaddress(self.owner_address)["scriptPubKey"])[3:23]}
        # The outputs with coins: this chain's subsidy
        assert_equal(len(coinbase.vout), len(own.vout) + 2)
        for i, out in enumerate(coinbase.vout):
            if i < len(own.vout):
                out.nValue = own.vout[i].nValue
                if i > 0:
                    out.scriptPubKey = own.vout[i].scriptPubKey
            else:
                assert_equal(out.nValue, 0)
            for old, new in keys.items():
                out.scriptPubKey = bytes(out.scriptPubKey).replace(old, new)
        # What is left of the guide is what this node's template asks for
        claim = [c for c in tmpl["mineable"]["claims"] if c["asset"] == NAME][0]
        assert_equal(claim["payouts"], vector["claim_payouts"])
        assert_equal(claim["backlog"], vector["backlog"])
        pool_script = n0.validateaddress(self.pool_address)["scriptPubKey"]
        assert_equal(coinbase.vout[-2].scriptPubKey.hex(), pool_script + claim["miner_script_suffix"])
        assert_equal(claim["miner_script_suffix"], vector["miner_script_suffix"])
        assert_equal(coinbase.vout[-1].scriptPubKey.hex(), claim["fund_script"])
        coinbase.rehash()
        block.vtx = [coinbase]
        block.hashMerkleRoot = block.calc_merkle_root()
        return block

    def run_test(self):
        n0, n1 = self.nodes
        self.log.info("The node's miner makes real blocks")
        for _ in range(27):
            n0.generate(16)  # few at a time: light hashing takes a while
        sync_blocks(self.nodes, timeout=300)
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"], "active")
        # 120 bytes: the header with height, 64-bit nonce and mix hash
        assert_equal(len(n0.getblockheader(n0.getbestblockhash(), False)) // 2, 120)

        self.pool_address = n0.getnewaddress()
        n0.issue("MYCORPCOIN", 1)
        n0.generate(1)
        self.owner_address = n0.getnewaddress()
        n0.transfer("MYCORPCOIN!", 1, self.owner_address)
        n0.generate(1)
        n0.issuemineable("MYCORPCOIN", 21000000, 1000, 1, 0, 50)
        n0.generate(1)
        sync_blocks(self.nodes)
        assert_equal(n0.getmineableinfo(NAME)["fund_address"], self.owner_address)

        srcdir = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "..")
        with open(os.path.join(srcdir, "src/test/data/mineable_coinbase.json")) as f:
            vectors = json.load(f)
        with open(os.path.join(srcdir, "docs/proposals/mineable-assets-pools.md")) as f:
            guide = f.read()
        for vector in vectors[:2]:
            assert vector["coinbase"] in guide

        self.log.info("The pool guide's first example: one payout")
        self.submit(self.guide_block(vectors[0]))
        assert_equal(self.coinbase_assets(n0.getblockcount()), [(self.pool_address, 950), (self.owner_address, 50)])

        self.log.info("The node's own miner claims")
        n0.generate(1)
        sync_blocks(self.nodes)
        assert_equal(sorted(o[1] for o in self.coinbase_assets(n0.getblockcount())), [50, 950])

        self.log.info("A pool with its own coinbase: wrong mix hash, wrong declared height, wrong claim, then a good one")
        block = self.pool(self.claims())
        height = n0.getblockcount() + 1
        raw = self.solve(block, height, wrong_mix=True)
        for node in self.nodes:
            assert_equal(node.submitblock(raw), "invalid-mix-hash")
        raw = self.solve(block, height, declared=height + 1)
        for node in self.nodes:
            assert_equal(node.submitblock(raw), "bad-blk-height")
        claim = dict(self.claims()[0])
        claim["miner_script_suffix"] = transfer_suffix(NAME, 2 * 950 * COIN).hex()
        self.submit(self.pool([claim]), "bad-cb-mineable-amounts")
        self.submit(self.pool([dict(self.claims()[0], fund_amount=0)]), "bad-cb-mineable-incomplete")
        assert_equal(n0.getblockcount(), height - 1)
        self.submit(block)
        assert_equal(self.coinbase_assets(height), [(self.pool_address, 950), (self.owner_address, 50)])

        self.log.info("A pool that doesn't claim, for 22 payouts; then the guide's second example: 10 of them")
        for _ in range(21):
            self.submit(self.pool([]))
        assert_equal(n0.getmineableinfo(NAME)["backlog"], 22)
        vector = vectors[1]
        assert_equal((vector["backlog"], vector["claim_payouts"]), (22, 10))
        self.submit(self.guide_block(vector))
        assert_equal(self.coinbase_assets(n0.getblockcount()), [(self.pool_address, 9500), (self.owner_address, 500)])
        assert_equal(n0.getmineableinfo(NAME)["backlog"], 13)

        self.log.info("A pool that uses the node's coinbase: pprpcheader, pprpcepoch and pprpcsb")
        mining_address = n0.getnewaddress()
        self.restart_node(0, self.extra_args[0] + ["-miningaddress=" + mining_address] + self.clock())
        connect_nodes_bi(self.nodes, 0, 1)
        for claimed in (10, 4, 1):
            tmpl = n0.getblocktemplate()
            assert_equal(tmpl["mineable"]["claims"][0]["payouts"], claimed)
            assert_equal(tmpl["pprpcepoch"], 0)
            header_hash = tmpl["pprpcheader"]
            assert_equal(n0.getblocktemplate()["pprpcheader"], header_hash)
            nonce, mix = self.search(header_hash, tmpl["height"], tmpl["target"], hit=False)
            assert_raises_rpc_error(-22, "does not solve the boundary", n0.pprpcsb, header_hash, mix, "%x" % nonce)
            nonce, mix = self.search(header_hash, tmpl["height"], tmpl["target"])
            assert_raises_rpc_error(-32602, "header hash not found", n0.pprpcsb, "11" * 32, mix, "%x" % nonce)
            assert_equal(n0.pprpcsb(header_hash, "%064x" % (int(mix, 16) ^ 1), "%x" % nonce), "invalid-mix-hash")
            assert_equal(n0.getblockcount(), tmpl["height"] - 1)
            assert_equal(n0.pprpcsb(header_hash, mix, "%x" % nonce), True)
            assert_equal(n0.getblockcount(), tmpl["height"])
            sync_blocks(self.nodes)
            assert_equal(self.coinbase_assets(tmpl["height"]), [(mining_address, 950 * claimed), (self.owner_address, 50 * claimed)])
        assert_equal(n0.getmineableinfo(NAME)["backlog"], 1)
        assert_equal(n0.getmineableinfo(NAME), n1.getmineableinfo(NAME))

        self.log.info("The blocks read back: -reindex and -checklevel=4")
        tip, before = n0.getbestblockhash(), n0.listmineableassets()
        for extra in (["-checklevel=4", "-checkblocks=30"], ["-reindex"]):
            self.restart_node(0, self.extra_args[0] + extra + self.clock())
            self.wait_for_tip(tip)
            assert_equal(n0.listmineableassets(), before)


if __name__ == '__main__':
    MineablePowTest().main()
