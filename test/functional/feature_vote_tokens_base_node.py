#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Vote tokens next to a real node of the base release.

node0  upgraded; assets_v2 and vote_tokens start later
node1  Ravencoin 4.8.0, the program in the environment variable RAVEND_BASE; skipped without it

Covers: before activation both nodes give the same verdict on blocks with registration payloads (plain data, good or
malformed) and with outputs of "^" names (refused by both); after activation the base node follows a registration (owner
token, burn and data are all legacy forms) and refuses the first claim; a malformed registration is refused by the
upgraded node only.
"""

from decimal import Decimal
from io import BytesIO
import os
import time

from test_framework.messages import CBlock, CTransaction, CTxOut
from test_framework.mineable import pool_block
from test_framework.test_framework import RavenTestFramework, SkipTest
from test_framework.util import assert_equal, disconnect_nodes, set_node_times

BURN = "n1issueVoteTokenXXXXXXXXXXXXXYLbuR"
BASE_ENV = "RAVEND_BASE"
ASSET_NAMES = ("ACME", "ACME^BOARD")


class VoteTokensBaseNodeTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.start = int(time.time()) + 3600
        self.extra_args = [["-bypassdownload", "-vbparams=assets_v2:%d:999999999999" % self.start,
                            "-vbparams=vote_tokens:%d:999999999999" % self.start], ["-bypassdownload"]]

    def setup_nodes(self):
        base = os.getenv(BASE_ENV)
        if not base or not os.path.exists(base):
            raise SkipTest("%s is not set to a ravend of the base release" % BASE_ENV)
        self.add_nodes(self.num_nodes, self.extra_args, binary=[None, base])
        self.start_nodes()

    def tx(self, outputs, tokens=(), extra=()):
        """A signed transaction of node0; extra: raw output scripts added before signing"""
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
        raw = n0.createrawtransaction(inputs, outputs)
        if extra:
            t = CTransaction()
            t.deserialize(BytesIO(bytes.fromhex(raw)))
            for script in extra:
                t.vout.append(CTxOut(0, script))
            raw = t.serialize().hex()
        signed = n0.signrawtransaction(raw)
        assert_equal(signed["complete"], True)
        t = CTransaction()
        t.deserialize(BytesIO(bytes.fromhex(signed["hex"])))
        return t

    def block(self, txs=()):
        """A block with these transactions on node0's tip, made the way a pool makes one"""
        n0 = self.nodes[0]
        block = CBlock()
        block.deserialize(BytesIO(bytes.fromhex(pool_block(n0, [], n0.getnewaddress()))))
        for t in txs:
            t.rehash()
            block.vtx.append(t)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return block.serialize().hex()

    def submit(self, raw, expect0, expect1):
        first, second = self.nodes[0].submitblock(raw), self.nodes[1].submitblock(raw)
        if expect0 == "refused":
            assert first is not None, first
        else:
            assert_equal(first, expect0)
        if expect1 == "refused":
            assert second is not None, second
        else:
            assert_equal(second, expect1)

    def registration(self, part, end, junk=False):
        n0 = self.nodes[0]
        info = n0.votetokenregistrationscript("ACME", part, 3, end)
        payload = info["payload"] if not junk else "56544b4e" + "ff" * 8
        return self.tx({BURN: 100, "data": payload}, ["ACME!"])

    def transfer_script(self, name, amount):
        key = bytes.fromhex(self.nodes[0].validateaddress(self.nodes[0].getnewaddress())["scriptPubKey"])
        data = b"rvnt" + bytes([len(name)]) + name.encode() + amount.to_bytes(8, "little")
        return key + b"\xc0" + bytes([len(data)]) + data + b"\x75"

    def run_test(self):
        n0, n1 = self.nodes
        self.log.info("node1 is %s" % n1.getnetworkinfo()["subversion"])
        assert "vote_tokens" not in n1.getblockchaininfo()["bip9_softforks"]
        n0.generate(432)
        # Ravencoin's older asset deployments (always active on Evrmore)
        while "coinbase" in n0.getblockchaininfo()["bip9_softforks"] and n0.getblockchaininfo()["bip9_softforks"]["coinbase"]["status"] != "active":
            n0.generate(100)
        n0.issue("ACME", 1000)
        n0.generate(1)
        self.sync_all()
        disconnect_nodes(n0, 1)

        self.log.info("Before activation: registration payloads are plain data for both, '^' outputs refused by both")
        h = n0.getblockcount()
        self.submit(self.block([self.registration("EARLY", h + 200)]), None, None)
        self.submit(self.block([self.registration("JUNK", h + 200, junk=True)]), None, None)
        assert_equal(n0.getassetdata("ACME^EARLY"), None)
        t = self.tx({}, extra=[self.transfer_script("ACME^EARLY", 10 ** 8)])
        self.submit(self.block([t]), "refused", "refused")
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("Activate assets_v2 and vote_tokens: the base node follows")
        mocktime = self.start + 60
        for _ in range(10):
            set_node_times(self.nodes, mocktime)
            for b in n0.generate(144):
                assert_equal(n1.submitblock(n0.getblock(b, False)), None)
            mocktime += 144
            if n0.getblockchaininfo()["bip9_softforks"]["vote_tokens"]["status"] == "active":
                break
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["vote_tokens"]["status"], "active")
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("A registration is valid for both")
        h = n0.getblockcount()
        self.submit(self.block([self.registration("BOARD", h + 300)]), None, None)
        assert_equal(n0.getvotetoken("ACME^BOARD")["registration_height"], h + 1)
        self.submit(self.block(), None, None)

        self.log.info("The other way round: a malformed registration is refused by the upgraded node only")
        raw = self.block([self.registration("BAD", h + 300, junk=True)])
        assert_equal(n0.submitblock(raw), "bad-vote-payload")
        assert_equal(n1.submitblock(raw), None)
        n1.invalidateblock(n1.getbestblockhash())
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())

        self.log.info("The base node refuses the first claim")
        res = n0.claimvotetokens("ACME^BOARD")
        assert_equal(res["minted"], 1000)
        claim = n0.generate(1)[0]
        result = n1.submitblock(n0.getblock(claim, False))
        assert result is not None, result
        self.log.info("The base node says: %s" % result)
        assert_equal(n1.getblockcount(), n0.getblockcount() - 1)


if __name__ == '__main__':
    VoteTokensBaseNodeTest().main()
