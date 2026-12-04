#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Before assets_v2 a node agrees with a real node of the base release, on every new form (joint text, A-6).

node0  this version; the deployment starts later (--deployment, default assets_v2)
node1  the base release: the program in the environment variable RAVEND_BASE (EVRMORED_BASE); skipped without it

Every form that assets_v2 gives a meaning (an asset on P2SH, P2AH, the letters Q and R, typed null asset data, a
mineable registration, Evrmore's P2SH script with two more bytes) is put in a coinbase, in a transfer transaction and, as
an extra output, in an issue transaction, which the base release does not check for the place of the asset opcode.
Both nodes get the same blocks and must take or refuse each of them alike. The coins that both take are then spent the
way the base release reads them, before and after activation, again with the same verdicts.
"""

from io import BytesIO
import os
import struct
import time

from test_framework.test_framework import RavenTestFramework as TestFramework, SkipTest
from test_framework.util import assert_equal, connect_nodes_bi, disconnect_nodes, set_node_times, sync_blocks
from test_framework.messages import COIN, CBlock, CTransaction, CTxIn, CTxOut, COutPoint
from test_framework.blocktools import create_block, create_coinbase

NAME = "FORMS"


def push(data):
    if len(data) < 0x4c:
        return bytes([len(data)]) + data
    return b"\x4c" + bytes([len(data)]) + data


class AssetsV2BeforeTest(TestFramework):
    def add_options(self, parser):
        parser.add_option("--deployment", dest="deployment", default="assets_v2", help="deployments of the new forms, comma separated; every deployment the base release does not know must be named")

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.start = int(time.time()) + 3600

    def setup_network(self):
        base = os.getenv("RAVEND_BASE") or os.getenv("EVRMORED_BASE")
        if not base or not os.path.exists(base):
            raise SkipTest("RAVEND_BASE (EVRMORED_BASE) is not set to a program of the base release")
        self.deployments = self.options.deployment.split(",")
        self.extra_args = [["-assetindex", "-bypassdownload"] + ["-vbparams=%s:%d:999999999999" % (d, self.start) for d in self.deployments],
                           ["-assetindex", "-bypassdownload"]]
        self.add_nodes(2, self.extra_args, binary=[None, base])
        self.start_nodes()
        connect_nodes_bi(self.nodes, 0, 1)

    # -- helpers

    def marker(self):
        return b"evr" if "Evrmore" in self.nodes[0].getnetworkinfo()["subversion"] else b"rvn"

    def asset_data(self, letter, name=NAME, amount=COIN):
        n = name.encode()
        return self.marker() + letter + bytes([len(n)]) + n + struct.pack("<q", amount)

    def suffix(self, letter=b"t", name=NAME, amount=COIN):
        return b"\xc0" + push(self.asset_data(letter, name, amount)) + b"\x75"

    def hash_of(self, redeem):
        """HASH160 of redeem, from its P2SH script"""
        script = bytes.fromhex(self.nodes[0].validateaddress(self.nodes[0].decodescript(redeem.hex())["p2sh"])["scriptPubKey"])
        return script[2:22]

    def forms(self):
        """name -> (script, redeem that spends it as the base release reads it, or None)"""
        key = bytes.fromhex(self.nodes[0].validateaddress(self.nodes[0].getnewaddress())["scriptPubKey"])
        out = {}
        # A redeem script that fails when run, so that "spent as P2SH" and "spent as the hash lock" differ
        lock = b"\x00"
        h = self.hash_of(lock)
        out["asset on P2SH"] = (b"\xa9\x14" + h + b"\x87" + self.suffix(), lock)
        # For the base release these two are assets: one unit of FORMS
        out["P2AH"] = (b"\x76\xa9\x14" + h + b"\x87\x77" + self.suffix(), lock)
        out["P2SH, two bytes, asset"] = (b"\xa9\x14" + h + b"\x87\x61\x61" + self.suffix(), lock)
        out["letter Q"] = (key + b"\xc0" + push(self.marker() + b"Q\x02\x00\x05FORMS" + struct.pack("<q", COIN) + b"\x00") + b"\x75", None)
        out["letter R"] = (key + b"\xc0" + push(self.marker() + b"R\x02\x01\x05FORMS") + b"\x75", None)
        out["typed tag"] = (b"\xc0\x15\x02" + key[3:23] + push(b"\x04#KYC\x01"), None)
        out["typed global"] = (b"\xc0\x21\x04" + b"\x11" * 32 + push(b"\x04#KYC\x01"), None)
        out["registration"] = (b"\x6a" + push(b"MNBL\x01\x00" + struct.pack("<QQQHBB", COIN, COIN, 0, 1, 0, 4) + b"&ABC"), None)
        return out

    def block(self, txs=(), coinbase_scripts=()):
        n0 = self.nodes[0]
        tmpl = n0.getblocktemplate()
        coinbase = create_coinbase(tmpl["height"])
        coinbase.vout = [CTxOut(tmpl["coinbasevalue"], bytes.fromhex(n0.validateaddress(n0.getnewaddress())["scriptPubKey"]))]
        for script in coinbase_scripts:
            coinbase.vout.append(CTxOut(0, script))
        coinbase.rehash()
        block = create_block(int(tmpl["previousblockhash"], 16), coinbase, tmpl["curtime"])
        block.nVersion = tmpl["version"]
        block.nBits = int(tmpl["bits"], 16)
        for tx in txs:
            tx.rehash()
            block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return block.serialize().hex()

    def submit(self, label, raw):
        """Both nodes judge the block; they must agree. Returns True if both took it. Keeps them on one chain."""
        n0, n1 = self.nodes
        tip = n0.getbestblockhash()
        verdicts = [n.submitblock(raw) for n in self.nodes]
        took = [v is None for v in verdicts]
        self.results.append((label, verdicts[0], verdicts[1]))
        if took[0] != took[1]:
            self.log.info("DIFFERENT %s: this version %s, base release %s" % (label, verdicts[0], verdicts[1]))
            # back to the common chain
            node = n0 if took[0] else n1
            node.invalidateblock(node.getbestblockhash())
            assert_equal(node.getbestblockhash(), tip)
            return False
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())
        return took[0]

    def signed(self, extra_outputs, issue=None, keep_one=True):
        """A transaction of node0's wallet with these extra outputs first (value 0); with issue the name of a new asset.
        A transfer also spends units of FORMS and sends all but one on, so that an extra output read as a transfer of one
        unit balances."""
        n0 = self.nodes[0]
        utxo = [u for u in n0.listunspent() if u["amount"] > 600][0]
        inputs = [{"txid": utxo["txid"], "vout": utxo["vout"]}]
        outputs = {}
        if issue:
            outputs[self.burn] = 500
        outputs[n0.getnewaddress()] = utxo["amount"] - (501 if issue else 1)
        if issue:
            outputs[n0.getnewaddress()] = {"issue": {"asset_name": issue, "asset_quantity": 10, "units": 0, "reissuable": 1, "has_ipfs": 0}}
        else:
            units = n0.listmyassets(NAME, True)[NAME]["outpoints"][0]
            inputs.append({"txid": units["txid"], "vout": units["vout"]})
            outputs[n0.getnewaddress()] = {"transfer": {NAME: units["amount"] - (1 if keep_one else 0)}}
        tx = CTransaction()
        tx.deserialize(BytesIO(bytes.fromhex(n0.createrawtransaction(inputs, outputs))))
        for i, script in enumerate(extra_outputs):
            tx.vout.insert(i, CTxOut(0, script))
        tx.deserialize(BytesIO(bytes.fromhex(n0.signrawtransaction(tx.serialize().hex())["hex"])))
        tx.rehash()
        return tx

    def spend(self, coin, redeem, read_as_asset=False):
        """Spend a coin made by the test as the base release reads it: push the redeem script, no asset outputs"""
        n0 = self.nodes[0]
        utxo = [u for u in n0.listunspent() if u["amount"] > 2][0]
        tx = CTransaction()
        raw = n0.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}], {n0.getnewaddress(): utxo["amount"] - 1})
        if read_as_asset:
            # The base release reads the coin as one unit of FORMS: it goes to an address of the wallet
            raw = n0.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}],
                                          {n0.getnewaddress(): utxo["amount"] - 1, n0.getnewaddress(): {"transfer": {NAME: 1}}})
        tx.deserialize(BytesIO(bytes.fromhex(raw)))
        tx.vin.insert(0, CTxIn(COutPoint(int(coin[0], 16), coin[1]), push(redeem), 0xffffffff))
        signed = n0.signrawtransaction(tx.serialize().hex())
        tx.deserialize(BytesIO(bytes.fromhex(signed["hex"])))
        tx.vin[0].scriptSig = push(redeem)
        tx.rehash()
        return tx

    def read_as_asset(self, label):
        """Is the form an asset for the base release? (P2AH; Evrmore also reads the P2SH forms)"""
        return "P2AH" in label or "two bytes" in label or (self.marker() == b"evr" and "P2SH" in label)

    # -- the test

    def run_test(self):
        n0, n1 = self.nodes
        self.results = []
        self.log.info("node1 is %s; deployment %s" % (n1.getnetworkinfo()["subversion"], self.options.deployment))
        # Before activation means: only what the base release knows is active
        unknown = set(n0.getblockchaininfo()["bip9_softforks"]) - set(n1.getblockchaininfo()["bip9_softforks"]) - set(self.deployments)
        assert not unknown, "the base release does not know %s: name it in --deployment" % ",".join(sorted(unknown))
        n0.generate(432)
        forks = n0.getblockchaininfo()["bip9_softforks"]
        while any(d["status"] not in ("active", "failed") for k, d in forks.items() if k not in self.deployments + ["testdummy"]):
            n0.generate(100)
            forks = n0.getblockchaininfo()["bip9_softforks"]
        sync_blocks(self.nodes, timeout=300)
        for d in self.deployments:
            assert_equal(forks[d]["status"], "defined")
        self.burn = [b for b in ("n1issueAssetXXXXXXXXXXXXXXXXWdnemQ",) if n0.validateaddress(b)["isvalid"]][0]
        n0.issue(NAME, 1000)
        n0.generate(1)
        sync_blocks(self.nodes)
        disconnect_nodes(n0, 1)

        self.log.info("Before activation: every new form in a coinbase, a transfer and an issue transaction")
        coins = []
        for i, (label, (script, redeem)) in enumerate(self.forms().items()):
            self.submit("coinbase: " + label, self.block(coinbase_scripts=[script]))
            tx = self.signed([script], keep_one=self.read_as_asset(label) or "asset on P2SH" in label)
            if self.submit("transfer: " + label, self.block([tx])) and redeem is not None:
                coins.append(("transfer: " + label, (tx.hash, 0), redeem))
            # Twice, so that a coin of each is left for after activation
            for n in range(2):
                tx = self.signed([script], issue="FORMS%d%d" % (i, n))
                if self.submit("issue %d: %s" % (n, label), self.block([tx])) and redeem is not None:
                    coins.append(("issue %d: %s" % (n, label), (tx.hash, 0), redeem))

        self.log.info("Before activation: spend half of the coins as the base release reads them")
        later = [c for c in coins if c[0].startswith("issue 1") or c[0].startswith("transfer") and "P2AH" in c[0]]
        for label, coin, redeem in [c for c in coins if c not in later]:
            self.submit("spend before: " + label, self.block([self.spend(coin, redeem, self.read_as_asset(label))]))

        self.log.info("Activate %s" % self.options.deployment)
        mocktime = self.start + 60
        for _ in range(8):
            set_node_times(self.nodes, mocktime)
            for block in n0.generate(144):
                assert_equal(n1.submitblock(n0.getblock(block, False)), None)
            mocktime += 144
            if all(n0.getblockchaininfo()["bip9_softforks"][d]["status"] == "active" for d in self.deployments):
                break
        for d in self.deployments:
            assert_equal(n0.getblockchaininfo()["bip9_softforks"][d]["status"], "active")

        self.log.info("After activation: the other coins from before, spent the same way")
        for label, coin, redeem in later:
            self.submit("spend after: " + label, self.block([self.spend(coin, redeem, self.read_as_asset(label))]))

        for label, a, b in self.results:
            self.log.info("%-45s this version: %-45s base release: %s" % (label, a, b))
        different = [r for r in self.results if (r[1] is None) != (r[2] is None)]
        assert_equal(different, [])


if __name__ == '__main__':
    AssetsV2BeforeTest().main()
