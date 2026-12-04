#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""An asset coin with the base OP_DUP OP_HASH160 <20> OP_EQUAL OP_NIP from before assets_v2.

Before assets_v2 such a base is read as the key hash of the same 20 bytes: ExtractDestination, the asset database
(listassetbalancesbyaddress) and the vote token credit (VoteTokenHolder) all file the coin under that P2PKH address.
The address index must do the same: the coin, its spend in the mempool and in a block, and the undo of that block.
The mempool refuses the shape before assets_v2, so the coin goes into a block of our own.
"""

from decimal import Decimal
from io import BytesIO
import time

from test_framework.test_framework import RavenTestFramework
from test_framework.messages import CBlock, CTransaction
from test_framework.mineable import pool_block
from test_framework.util import assert_equal, assert_raises_rpc_error, set_node_times


class VoteTokensOldShapeTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.start = int(time.time()) + 3600
        self.extra_args = [["-maxreorg=100000", "-bypassdownload", "-assetindex", "-addressindex",
                            "-vbparams=assets_v2:%d:999999999999" % self.start,
                            "-vbparams=vote_tokens:%d:999999999999" % self.start]]

    def status(self, name):
        # Evrmore has assets from the start: no such deployment is listed
        return self.nodes[0].getblockchaininfo()["bip9_softforks"].get(name, {"status": "active"})["status"]

    def mine_raw(self, raws):
        n = self.nodes[0]
        block = CBlock()
        block.deserialize(BytesIO(bytes.fromhex(pool_block(n, [], n.getnewaddress()))))
        for raw in raws:
            tx = CTransaction()
            tx.deserialize(BytesIO(bytes.fromhex(raw)))
            tx.rehash()
            block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        assert_equal(n.submitblock(block.serialize().hex()), None)
        return block.hash

    def index(self, address):
        """The address index for ACME at address: unspent outpoints, balance, deltas, mempool deltas"""
        n = self.nodes[0]
        utxos = n.getaddressutxos({"addresses": [address], "assetName": "ACME"})
        balance = [b["balance"] for b in n.getaddressbalance({"addresses": [address]}, True) if b["assetName"] == "ACME"]
        deltas = [d["satoshis"] for d in n.getaddressdeltas({"addresses": [address], "assetName": "ACME"})]
        pool = [d["satoshis"] for d in n.getaddressmempool({"addresses": [address]}, True) if d["assetName"] == "ACME"]
        return set((u["txid"], u["outputIndex"]) for u in utxos), (balance[0] if balance else 0), sorted(deltas), pool

    def run_test(self):
        n = self.nodes[0]
        self.log.info("Assets active, assets_v2 and vote_tokens not yet")
        n.generate(432)
        assert_equal(self.status("assets"), "active")
        assert self.status("assets_v2") != "active"
        issuer, k, d = n.getnewaddress(), n.getnewaddress(), n.getnewaddress()
        n.sendtoaddress(issuer, 50)
        n.issue("ACME", 1000, issuer)
        n.generate(1)

        self.log.info("100 ACME to OP_DUP OP_HASH160 <k> OP_EQUAL OP_NIP, mined by hand")
        h = n.validateaddress(k)["scriptPubKey"][6:46]
        acme = [o for o in n.listmyassets("ACME", True)["ACME"]["outpoints"] if o["amount"] >= 1000][0]
        coin = [u for u in n.listunspent() if u["amount"] > 10][0]
        raw = n.createrawtransaction(
            [{"txid": acme["txid"], "vout": acme["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]}],
            {k: {"transfer": {"ACME": 100}}, n.getnewaddress(): {"transfer": {"ACME": 900}},
             n.getnewaddress(): coin["amount"] - Decimal("0.01")})
        p2pkh, old = "76a914" + h + "88acc0", "76a914" + h + "8777c0"
        assert_equal(raw.count(p2pkh), 1)
        signed = n.signrawtransaction(raw.replace(p2pkh, old))
        assert_equal(signed["complete"], True)
        assert_raises_rpc_error(-26, "assets-v2-not-active", n.sendrawtransaction, signed["hex"])
        self.mine_raw([signed["hex"]])
        tx = n.decoderawtransaction(signed["hex"])
        vout = [o["n"] for o in tx["vout"] if o["scriptPubKey"]["hex"].startswith(old)][0]
        outpoint = (tx["txid"], vout)

        # The asset database and the address index agree: the coin is k's
        assert_equal(n.listassetbalancesbyaddress(k)["ACME"], 100)
        assert_equal(self.index(k), ({outpoint}, 100 * 10**8, [100 * 10**8], []))

        self.log.info("Activate assets_v2 and vote_tokens; the coin keeps its reading")
        mocktime = self.start + 60
        for _ in range(12):
            set_node_times(self.nodes, mocktime)
            n.generate(144)
            mocktime += 144
            if self.status("vote_tokens") == "active":
                break
        assert_equal((self.status("assets_v2"), self.status("vote_tokens")), ("active", "active"))
        assert_equal(self.index(k)[:2], ({outpoint}, 100 * 10**8))

        self.log.info("The spend in the credit window: the credit and the index name the same holder")
        n.issuevotetoken("ACME", "BOARD", 2, n.getblockcount() + 61)
        n.generate(1)
        pub = n.validateaddress(k)["pubkey"]
        fee = [u for u in n.listunspent() if u["amount"] > 1][0]
        raw = n.createrawtransaction([{"txid": outpoint[0], "vout": outpoint[1]}, {"txid": fee["txid"], "vout": fee["vout"]}],
                                     {d: {"transfer": {"ACME": 100}}, n.getnewaddress(): fee["amount"] - Decimal("0.01")})
        spend = CTransaction()
        spend.deserialize(BytesIO(bytes.fromhex(n.signrawtransaction(raw)["hex"])))
        pubkey = bytes.fromhex(pub)
        spend.vin[0].scriptSig = bytes([len(pubkey)]) + pubkey  # a hash lock before assets_v2: the key is the answer
        n.sendrawtransaction(spend.serialize().hex())
        assert_equal(self.index(k)[3], [-100 * 10**8])
        block = n.generate(1)[0]
        assert_equal(n.getvotetokenrights("ACME^BOARD", k)["credited"], 100)
        assert_equal(self.index(k), (set(), 0, [-100 * 10**8, 100 * 10**8], []))

        self.log.info("Undo: the coin comes back in the index")
        n.invalidateblock(block)
        assert_equal(self.index(k), ({outpoint}, 100 * 10**8, [100 * 10**8], [-100 * 10**8]))
        assert_equal(n.getvotetokenrights("ACME^BOARD", k)["credited"], 0)
        n.reconsiderblock(block)
        assert_equal(n.getbestblockhash(), block)
        assert_equal(self.index(k)[:3], (set(), 0, [-100 * 10**8, 100 * 10**8]))


if __name__ == '__main__':
    VoteTokensOldShapeTest().main()
