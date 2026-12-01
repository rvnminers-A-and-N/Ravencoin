#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Mineable assets next to a real node of the base release.

node0  upgraded, assets_v2 starts later
node1  Ravencoin 4.8.0, the program in the environment variable RAVEND_BASE; skipped without it

Covers: before activation both nodes give the same verdict on every block that concerns mineable assets (registration
payloads are plain data, "&" assets can't be moved or put in a coinbase on any base script); after it, the base node
follows blocks without claims, registrations included, refuses the first claim, and refuses nothing else;
a block with a malformed registration is the other direction: only the upgraded node refuses it.
"""

from io import BytesIO
import os
import time

from test_framework.test_framework import RavenTestFramework, SkipTest
from test_framework.util import assert_equal, disconnect_nodes, set_node_times, Decimal
from test_framework.messages import COIN, CBlock, CTransaction, CTxOut
from test_framework.mineable import burn_address, pool_block, push, registration_script, transfer_suffix

NAME = "&MYCOIN"
BURN = burn_address("n1issueMineabLeAsset")


class MineableBaseNodeTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.start = int(time.time()) + 3600
        self.extra_args = [["-assetindex", "-bypassdownload", "-vbparams=assets_v2:%d:999999999999" % self.start],
                           ["-assetindex", "-bypassdownload"]]

    def setup_nodes(self):
        base = os.getenv("RAVEND_BASE")
        if not base or not os.path.exists(base):
            raise SkipTest("RAVEND_BASE is not set to an Ravencoin 4.8.0 ravend")
        self.add_nodes(self.num_nodes, self.extra_args, binary=[None, base])
        self.start_nodes()

    def signed(self, outputs, tokens=()):
        """A signed transaction of node0 with the outputs, spending the owner tokens. Returns a CTransaction."""
        n0 = self.nodes[0]
        inputs, outputs = [], dict(outputs)
        for token in tokens:
            owner = n0.listmyassets(token, True)[token]["outpoints"][0]
            inputs.append({"txid": owner["txid"], "vout": owner["vout"]})
            outputs[n0.getnewaddress()] = {"transfer": {token: 1}}
        need = sum(v for k, v in outputs.items() if k != "data" and not isinstance(v, dict)) + 1
        rvn = [u for u in n0.listunspent() if u["amount"] > need][0]
        inputs.append({"txid": rvn["txid"], "vout": rvn["vout"]})
        outputs[n0.getnewaddress()] = rvn["amount"] - need + Decimal("0.9")
        signed = n0.signrawtransaction(n0.createrawtransaction(inputs, outputs))
        assert_equal(signed["complete"], True)
        tx = CTransaction()
        tx.deserialize(BytesIO(bytes.fromhex(signed["hex"])))
        return tx

    def block(self, txs=(), coinbase=(), claims=()):
        """A block on node0's tip with the transactions, extra coinbase output scripts and claims"""
        block = CBlock()
        block.deserialize(BytesIO(bytes.fromhex(pool_block(self.nodes[0], claims, self.nodes[0].getnewaddress()))))
        for script in coinbase:
            block.vtx[0].vout.append(CTxOut(0, script))
        block.vtx[0].rehash()
        for tx in txs:
            tx.rehash()
            block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return block.serialize().hex()

    def submit(self, raw, expect0, expect1):
        assert_equal(self.nodes[0].submitblock(raw), expect0)
        assert_equal(self.nodes[1].submitblock(raw), expect1)

    def run_test(self):
        n0, n1 = self.nodes
        self.log.info("node1 is %s" % n1.getnetworkinfo()["subversion"])
        assert "assets_v2" not in n1.getblockchaininfo()["bip9_softforks"]
        n0.generate(432)
        while n0.getblockchaininfo()["bip9_softforks"]["coinbase"]["status"] != "active":
            n0.generate(100)
        n0.issue("MYCOIN", 1000)
        n0.issue("OTHER", 1000)
        n0.generate(1)
        self.sync_all()
        disconnect_nodes(n0, 1)
        good = registration_script(NAME, 1000 * COIN, 100 * COIN, 5, 0, 10 * COIN)
        bad = b"\x6a" + push(b"MNBL junk")

        self.log.info("Before activation: registration payloads, good or bad, are plain data in blocks")
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())
        tx = self.signed({BURN: 500, "data": good[2:].hex()}, ["MYCOIN!"])
        self.submit(self.block([tx, ]), None, None)
        tx = self.signed({"data": bad[2:].hex()})
        self.submit(self.block([tx]), None, None)
        assert_equal(n0.listmineableassets(), [])
        assert_equal(n0.getassetdata(NAME), None)
        # ... and in a coinbase, at any time
        self.submit(self.block(coinbase=[good]), None, None)

        self.log.info("Before activation: no mineable asset in a coinbase or in a transaction, on any base")
        key = bytes.fromhex(n0.validateaddress(n0.getnewaddress())["scriptPubKey"])
        p2sh = b"\xa9\x14" + b"\x33" * 20 + b"\x87"
        for base in (key, p2sh, p2sh + b"\x61\x61", b"\x61" + key[1:24] + b"\x61"):
            for name in (NAME, "MYCOIN", "&MYCOIN/SUB", "&mycoin"):
                # The reasons differ: for 4.8.0 an "&" name is no name, and an asset on P2SH is in the wrong place
                raw = self.block(coinbase=[base + transfer_suffix(name, COIN)])
                first, second = n0.submitblock(raw), n1.submitblock(raw)
                assert first is not None and second is not None, (first, second)
            tx = self.signed({})
            tx.vout.append(CTxOut(0, base + transfer_suffix(NAME, COIN)))
            signed = n0.signrawtransaction(tx.serialize().hex())
            tx.deserialize(BytesIO(bytes.fromhex(signed["hex"])))
            raw = self.block([tx])
            first, second = n0.submitblock(raw), n1.submitblock(raw)
            assert first is not None and second is not None, (first, second)
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("Activate assets_v2: the base node follows")
        mocktime = self.start + 60
        for _ in range(8):
            set_node_times(self.nodes, mocktime)
            for block in n0.generate(144):
                assert_equal(n1.submitblock(n0.getblock(block, False)), None)
            mocktime += 144
            if n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"] == "active":
                break
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"], "active")
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("A registration and the blocks up to the first payout are valid for both")
        n0.sendrawtransaction(self.signed({BURN: 500, "data": good[2:].hex()}, ["MYCOIN!"]).serialize().hex())
        for block in n0.generate(5):
            assert_equal(n1.submitblock(n0.getblock(block, False)), None)
        assert_equal(n0.getmineableinfo(NAME)["total"], 1000)
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("The base node refuses the first claim, and follows a chain without claims")
        fork = n0.getblockcount()
        claim = n0.generate(1)[0]
        assert_equal(n0.getmineableinfo(NAME)["minted"], 100)
        assert_equal(n1.submitblock(n0.getblock(claim, False)), "bad-txns-transfer-asset-name-invalid")
        assert_equal(n1.getblockcount(), fork)
        n0.invalidateblock(claim)
        for _ in range(12):
            self.submit(self.block(), None, None)
        assert_equal(n0.getmineableinfo(NAME)["backlog"], 3)
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("The other way round: a malformed registration is refused by the upgraded node only")
        tx = self.signed({"data": bad[2:].hex()})
        raw = self.block([tx])
        assert_equal(n0.submitblock(raw), "bad-mineable-payload")
        assert_equal(n1.submitblock(raw), None)
        n1.invalidateblock(n1.getbestblockhash())
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("A claim of the backlog, again refused by the base node only")
        raw = self.block(claims=n0.getblocktemplate()["mineable"]["claims"])
        self.submit(raw, None, "bad-txns-transfer-asset-name-invalid")
        assert_equal(n0.getmineableinfo(NAME)["minted"], 300)


if __name__ == '__main__':
    MineableBaseNodeTest().main()
