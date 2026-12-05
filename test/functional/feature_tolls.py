#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Tolls (asset royalties): docs/proposals/tolls.md, appendix A of the joint text.

Tolls were first written by Evrmore's developers (Evrmore 2.0.0test, feature_assets_tolls_burn.py); the cases here follow
the joint text, which corrects that code.

Nodes:
  node0  wallet, all indexes; pays tolls
  node1  second wallet, standard transactions only; holds the toll addresses
  node2  the tolls deployment never starts: the rules before it (RVN_OLD_RAVEND: a real v4.8.0 instead)
"""

import os
import time
from decimal import Decimal

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTransaction, CTxOut, from_hex, to_hex
from test_framework.mininode import COutPoint, CTxIn
from test_framework.key import ECKey
from test_framework.script import (CScript, OP_1, OP_CHECKLOCKTIMEVERIFY, OP_CHECKSIG, OP_DROP, OP_ELSE, OP_ENDIF, OP_EQUAL, OP_EQUALVERIFY,
                                   OP_IF, OP_SHA256, OP_SIZE, SIGHASH_ALL, hash160, sha256)
from test_framework.mininode import hash256
from test_framework.test_framework import RavenTestFramework
from test_framework.util import (assert_equal, assert_raises_rpc_error, bytes_to_hex_str, connect_nodes_bi, disconnect_nodes,
                                 hex_str_to_bytes, set_node_times, sync_blocks, sync_mempools, wait_until)

NEVER = 4102444800  # Jan 1 2100
WINDOW = 144
COIN = 100000000
MAX_MONEY = 21000000000 * COIN
MIN_TOLL = 5000
MAX_TOLL = 1000000000 * COIN
ANYONE = b"\x51"  # redeem script: OP_TRUE
REISSUE, METADATA = 1, 2


def calc_toll(tollable, toll_amount):
    return min(MAX_TOLL, max(MIN_TOLL, tollable * toll_amount // COIN))


def push(data):
    return bytes([len(data)]) + data if len(data) < 76 else b"\x4c" + bytes([len(data)]) + data


def name_bytes(s):
    return bytes([len(s)]) + s.encode()


def i64(n):
    return (n & 0xFFFFFFFFFFFFFFFF).to_bytes(8, "little")


def toll_section(amount, holder, am=True, hm=True):
    return i64(amount) + bytes([len(holder)]) + holder + bytes([(1 if am else 0) | (2 if hm else 0)])


def issue_data(name, amount, units, flags, toll=None):
    version = 3 if toll is not None else 2
    return b"Q" + bytes([version, flags]) + name_bytes(name) + i64(amount) + bytes([units]) + (toll or b"")


def update_data(op, name, amount, flags, toll=None):
    version = 3 if toll is not None else 2
    return b"R" + bytes([version, op, flags]) + name_bytes(name) + i64(amount) + b"\xff" + (toll or b"")


def transfer_data(name, amount):
    return b"t" + name_bytes(name) + i64(amount)


def asset_script(base, data):
    return base + b"\xc0" + push(b"rvn" + data) + b"\x75"


def sighash_all(redeem, tx, n):
    """Legacy SIGHASH_ALL of input n (the redeem script has no OP_CODESEPARATOR)"""
    tmp = from_hex(CTransaction(), to_hex(tx))
    for i, txin in enumerate(tmp.vin):
        txin.scriptSig = redeem if i == n else b""
    return hash256(tmp.serialize_without_witness() + SIGHASH_ALL.to_bytes(4, "little"))


def p2sh(redeem):
    return b"\xa9\x14" + hash160(redeem) + b"\x87"


class TollsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.v2_start = int(time.time()) + 3600
        self.toll_start = self.v2_start + 5000
        self.old_binary = os.getenv("RVN_OLD_RAVEND")
        indexes = ["-assetindex", "-addressindex", "-spentindex", "-timestampindex", "-txindex", "-fallbackfee=0.0001"]
        vb = ["-vbparams=assets_v2:%d:999999999999" % self.v2_start, "-vbparams=tolls:%d:999999999999" % self.toll_start]
        self.extra_args = [
            indexes + vb,
            indexes + vb + ["-acceptnonstdtxn=0"],
            indexes + ([] if self.old_binary else [vb[0], "-vbparams=tolls:%d:%d" % (NEVER, NEVER + 1)]),
        ]

    def setup_nodes(self):
        self.add_nodes(self.num_nodes, self.extra_args, False, binary=[None, None, self.old_binary])
        self.start_nodes()

    # ---- helpers

    def mine(self, n=1):
        hashes = self.nodes[0].generate(n)
        sync_blocks(self.live)
        return hashes

    def status(self, node, name="tolls"):
        return node.getblockchaininfo()["bip9_softforks"][name]["status"]

    def script(self, address):
        return hex_str_to_bytes(self.nodes[0].validateaddress(address)["scriptPubKey"])

    def base(self, address=None):
        return self.script(address or self.nodes[0].getnewaddress())

    def outpoints(self, name, node=None):
        node = node or self.nodes[0]
        # only P2PKH coins: a coin on a token-controlled address needs its owner token in the same transaction
        return [{"txid": o["txid"], "vout": o["vout"], "amount": int(Decimal(str(o["amount"])) * COIN)}
                for o in node.listmyassets(name, True)[name]["outpoints"]
                if self.plain(node.gettxout(o["txid"], o["vout"], True))]

    @staticmethod
    def plain(txout):
        return txout is not None and hex_str_to_bytes(txout["scriptPubKey"]["hex"])[23:25] == b"\x88\xac"

    def coin(self, amount=1000):
        for u in self.nodes[0].listunspent():
            if u["spendable"] and u["amount"] > amount and u["txid"] not in self.used:
                self.used.add(u["txid"])
                return u
        raise AssertionError("no coin")

    def build(self, vout, assets=(), coin=None, sign=True):
        """One coin, the assets, coin change first, then vout ((value, script) pairs)"""
        coin = coin or self.coin()
        tx = CTransaction()
        for u in [coin] + list(assets):
            tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        spent = sum(v for v, _ in vout)
        tx.vout.append(CTxOut(int(coin["amount"] * COIN) - spent - COIN // 10, CScript(self.base())))
        for value, script in vout:
            tx.vout.append(CTxOut(value, CScript(script)))
        if not sign:
            return tx
        signed = self.nodes[0].signrawtransaction(to_hex(tx))
        assert signed["complete"], signed
        return signed["hex"]

    def submit(self, txs, node=None):
        """A block with exactly these transactions. Returns the reject reason, None if it was accepted"""
        node = node or self.nodes[0]
        height = node.getblockcount() + 1
        template = node.getblocktemplate()
        coinbase = create_coinbase(height)
        coinbase.vout[0].nValue = COIN
        coinbase.rehash()
        block = create_block(int(node.getbestblockhash(), 16), coinbase, template["curtime"])
        block.nVersion = template["version"]
        block.nBits = int(template["bits"], 16)
        for hextx in txs:
            block.vtx.append(from_hex(CTransaction(), hextx))
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        self.last_block = bytes_to_hex_str(block.serialize(True))
        return node.submitblock(self.last_block)

    def refused(self, hextx, reason):
        n0 = self.nodes[0]
        assert_raises_rpc_error(-26, reason, n0.sendrawtransaction, hextx)
        tip = n0.getbestblockhash()
        assert_equal(self.submit([hextx]), reason)
        assert_equal(n0.getbestblockhash(), tip)

    def send(self, hextx):
        txid = self.nodes[0].sendrawtransaction(hextx)
        sync_mempools(self.live[0:2])
        self.mine()
        return txid

    def digest(self, node=None):
        return (node or self.nodes[0]).getassetstatedigest()["digest"]

    def tolls_paid(self, txid, holder_script):
        sync_mempools(self.live[0:2])
        tx = self.nodes[0].getrawtransaction(txid, True)
        return sum(int(Decimal(str(o["value"])) * COIN) for o in tx["vout"] if hex_str_to_bytes(o["scriptPubKey"]["hex"]) == holder_script)

    def issue_tx(self, name, amount, units, flags, toll=None):
        base = self.base()
        return self.build([(500 * COIN, self.base(self.burn["issue_asset"])), (0, asset_script(base, b"o" + name_bytes(name + "!"))),
                           (0, asset_script(base, issue_data(name, amount, units, flags, toll)))])

    def transfer_out(self, name, amount, script):
        return (0, asset_script(script, transfer_data(name, amount)))

    # ---- tests

    def origin(self, txid, name=None):
        """getassetdata's toll_set_by for an output of txid: the last one, or the one that issues name"""
        n0 = self.nodes[0]
        txid = txid[0] if isinstance(txid, list) else txid
        tx = n0.getrawtransaction(txid, True)
        n = len(tx["vout"]) - 1
        if name is not None:
            n = [o["n"] for o in tx["vout"] if o["scriptPubKey"].get("asset", {}).get("name") == name][0]
        return {"txid": txid, "vout": n, "height": n0.getblock(tx["blockhash"])["height"]}

    def test_before_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Before activation")
        n0.generate(432)
        self.sync_all()
        self.holder = n1.getnewaddress()
        self.holder_script = self.script(self.holder)
        mocktime = self.v2_start + 60
        while self.status(n0, "assets_v2") != "active":
            set_node_times(self.nodes, mocktime)
            n0.generate(WINDOW)
            # a released node can be let go before it has the last blocks of the window: only the new nodes must agree here
            sync_blocks(self.live[0:2] if self.old_binary else self.live)
            mocktime += WINDOW
        if self.old_binary:
            # A released node has no assets_v2: the new nodes let it go at the activation (as in feature_assets_v2.py).
            # It keeps what it had of the same chain, at most up to the activation.
            wait_until(lambda: n2.getconnectioncount() == 0, err_msg="the released node let go", timeout=60)
            self.v2_height = n2.getblockcount()
            assert self.v2_height <= n0.getblockcount()
            assert_equal(n2.getbestblockhash(), n0.getblockhash(self.v2_height))
            self.live = [n0, n1]
        assert_equal(self.status(n0), "defined")
        quote = n0.getcalculatedtoll("", 4, 0, Decimal("0.1"))
        assert_equal((quote["deployed"], quote["est_calculated_toll"]), (False, Decimal("0.4")))
        assert_raises_rpc_error(-32600, "tolls are not active", n0.issue, "EARLY", 10, "", "", 0, True, False, "", "",
                                {"toll_amount": 1, "toll_address": self.holder})
        early = self.issue_tx("EARLY", 10 * COIN, 0, 1, toll_section(COIN, self.holder_script))
        self.refused(early, "tolls-not-active")
        self.mocktime = max(mocktime, self.toll_start + 60)

    def test_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Activation boundary")
        mocktime = self.mocktime
        while True:
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if self.status(n0) == "locked_in":
                break
            self.mine(left)
            mocktime += left
        self.mine(left - 1)
        early = self.issue_tx("EARLY", 10 * COIN, 0, 1, toll_section(COIN, self.holder_script))
        assert_raises_rpc_error(-26, "tolls-not-active", n0.sendrawtransaction, early)
        assert_equal(self.submit([]), None)  # the last block without tolls
        sync_blocks(self.live)
        assert_equal(self.status(n0), "active")
        if not self.old_binary:
            assert_equal(n0.getbestblockhash(), n2.getbestblockhash())
        self.mocktime = mocktime
        self.early = early

    def test_issue(self):
        n0, n1, n2 = self.nodes
        self.log.info("Issue with a toll; the node without tolls splits off at the first one")
        txid = n0.sendrawtransaction(self.early)
        tip = n2.getbestblockhash()
        self.mine_to([n0, n1])
        assert_equal(n2.getbestblockhash(), tip)  # refused by the old rules
        if not self.old_binary:
            disconnect_nodes(n0, 2)
            disconnect_nodes(n1, 2)
        self.live = [n0, n1]
        assert txid in n0.getblock(n0.getbestblockhash())["tx"]

        # RPC: root with a P2PKH holder, a unique with a P2SH holder, a sub with a token-controlled address
        tolled = n0.issue("TOLLED", 1000, "", "", 0, True, False, "", "", {"toll_amount": Decimal("0.1"), "toll_address": self.holder})
        self.mine()
        d = n0.getassetdata("TOLLED")
        self.log.info("getassetdata names the output that set the toll terms (item 49)")
        assert_equal(d["toll_set_by"], self.origin(tolled))
        assert_equal((d["toll_amount"], d["toll_address"], d["toll_amount_mutable"], d["toll_address_mutable"]),
                     (Decimal("0.1"), self.holder, True, True))
        assert_equal(d["toll_holder"], bytes_to_hex_str(self.holder_script))
        self.p2sh_holder = n0.decodescript(bytes_to_hex_str(ANYONE))["p2sh"]
        art = n0.issueunique("TOLLED", ["ART"], None, "", "", None, {"toll_amount": 5, "toll_address": self.p2sh_holder, "toll_address_mutable": False})
        self.mine()
        d = n0.getassetdata("TOLLED#ART")
        assert_equal(d["toll_set_by"], self.origin(art, "TOLLED#ART"))
        assert_equal((d["toll_amount"], d["toll_address"], d["toll_address_mutable"]), (5, self.p2sh_holder, False))
        self.vault = n0.getassetauthaddress("TOLLED")["address"]
        n0.issue("TOLLED/SUB", 100, "", "", 2, False, False, "", "", {"toll_amount": Decimal("0.00000001"), "toll_address": self.vault})
        self.mine()
        assert_equal(n0.getassetdata("TOLLED/SUB")["toll_address"], self.vault)
        # decoded issue data shows the terms
        issue_tx = n0.getrawtransaction(n0.getblock(n0.getbestblockhash())["tx"][1], True)
        assert any("toll_amount" in o["scriptPubKey"].get("asset", {}) for o in issue_tx["vout"])

        self.log.info("No toll where the text says none")
        assert_raises_rpc_error(-8, "only root, sub, unique and restricted", n0.issue, "TOLLED~CHAN", 1, "", "", 0, False, False, "", "",
                                {"toll_amount": 1, "toll_address": self.holder})
        qual = self.build([(1000 * COIN, self.base(self.burn["issue_qualifier_asset"])),
                           (0, asset_script(self.base(), issue_data("#QTOLL", COIN, 0, 0, toll_section(COIN, self.holder_script))))])
        assert_raises_rpc_error(-26, "bad-asset-v2", n0.sendrawtransaction, qual)
        assert_raises_rpc_error(-5, "toll_address must be", n0.issue, "BADHOLDER", 1, "", "", 0, False, False, "", "",
                                {"toll_amount": 1, "toll_address": "not an address"})
        assert_raises_rpc_error(-8, "a toll needs toll_amount and toll_address", n0.issue, "HALF", 1, "", "", 0, False, False, "", "",
                                {"toll_amount": 1})
        assert_raises_rpc_error(-8, "bad-asset-toll-amount", n0.issue, "ZERO", 1, "", "", 0, False, False, "", "",
                                {"toll_amount": 0, "toll_address": self.holder})
        assert_raises_rpc_error(-8, "a toll needs version 3", n0.issue, "VTWO", 1, "", "", 0, False, False, "", "",
                                {"toll_amount": 1, "toll_address": self.holder, "version": 2})

    def mine_to(self, nodes, n=1):
        self.nodes[0].generate(n)
        sync_blocks(nodes)

    def test_wallet_transfer(self):
        n0, n1, n2 = self.nodes
        self.log.info("Wallet: the toll output is added, change goes back for free, the toll is shown")
        before = n1.getreceivedbyaddress(self.holder, 0)
        estimate = n0.estimatetransfertoll("TOLLED", 30, n1.getnewaddress())
        assert_equal(estimate["total_toll"], Decimal("3"))
        assert_equal(len(estimate["tolls"]), 1)
        assert_equal(estimate["tolls"][0]["toll_address"], self.holder)
        txid = n0.transfer("TOLLED", 30, n1.getnewaddress())[0]
        assert_equal(self.tolls_paid(txid, self.holder_script), 3 * COIN)
        tolls = n0.gettransaction(txid)["tolls"]
        assert_equal([(t["asset_name"], t["toll"], t["paid"]) for t in tolls], [("TOLLED", Decimal("3"), Decimal("3"))])
        sync_mempools(self.live)
        self.mine()
        assert_equal(n1.getreceivedbyaddress(self.holder, 0) - before, 3)
        # the change went back to the script the units came from: one toll, for the 30 only
        tx = n0.getrawtransaction(txid, True)
        assets = [o for o in tx["vout"] if o["scriptPubKey"].get("asset", {}).get("name") == "TOLLED"]
        assert_equal(sorted(o["scriptPubKey"]["asset"]["amount"] for o in assets), [30, 970])
        assert_equal(n0.getcalculatedtoll("TOLLED", 30)["est_calculated_toll"], Decimal("3"))
        assert_equal(n0.getcalculatedtoll("TOLLED", 30)["deployed"], True)
        assert_equal(n0.getcalculatedtoll("TOLLED", 100, 70)["est_calculated_toll"], Decimal("3"))
        assert_equal(n0.getcalculatedtoll("", 1, 0, Decimal("0.00000001"))["est_calculated_toll"], Decimal("0.00005"))

        self.log.info("The receiver pays when it sends on; sending to the global burn address is free")
        txid = n1.transfer("TOLLED", 10, n0.getnewaddress())[0]
        assert_equal(self.tolls_paid(txid, self.holder_script), COIN)
        sync_mempools(self.live)
        self.mine()
        txid = n0.transfer("TOLLED", 1, self.global_burn)[0]
        assert_equal(self.tolls_paid(txid, self.holder_script), 0)
        self.mine()

        self.log.info("A unique to a buyer pays its P2SH holder; the sub pays its token-controlled address")
        txid = n0.transfer("TOLLED#ART", 1, n1.getnewaddress())[0]
        assert_equal(self.tolls_paid(txid, self.script(self.p2sh_holder)), 5 * COIN)
        txid = n0.transfer("TOLLED/SUB", Decimal("0.01"), n1.getnewaddress())[0]
        assert_equal(self.tolls_paid(txid, self.script(self.vault)), MIN_TOLL)
        sync_mempools(self.live)
        self.mine()

    def test_consensus(self):
        n0, n1, n2 = self.nodes
        self.log.info("Consensus: the toll must be paid, to the holder's script, per output")
        h = self.holder_script
        src = [o for o in self.outpoints("TOLLED") if o["amount"] > 10 * COIN][0]
        dest = self.base(n1.getnewaddress())
        rest = src["amount"] - 10 * COIN
        # the change script: the script of the input
        prev = n0.getrawtransaction(src["txid"], True)["vout"][src["vout"]]["scriptPubKey"]["hex"]
        src_base = hex_str_to_bytes(prev)[:25]
        unpaid = self.build([self.transfer_out("TOLLED", 10 * COIN, dest), self.transfer_out("TOLLED", rest, src_base)], [src])
        self.refused(unpaid, "bad-txns-toll-insufficient")
        short = self.build([self.transfer_out("TOLLED", 10 * COIN, dest), self.transfer_out("TOLLED", rest, src_base), (COIN - 1, h)], [src])
        self.refused(short, "bad-txns-toll-insufficient")
        other_form = self.build([self.transfer_out("TOLLED", 10 * COIN, dest), self.transfer_out("TOLLED", rest, src_base),
                                 (COIN, b"\xa9\x14" + h[3:23] + b"\x87")], [src])
        self.refused(other_form, "bad-txns-toll-insufficient")
        fresh_change = self.build([self.transfer_out("TOLLED", 10 * COIN, dest), self.transfer_out("TOLLED", rest, self.base()), (COIN, h)], [src])
        self.refused(fresh_change, "bad-txns-toll-insufficient")
        split = self.build([self.transfer_out("TOLLED", 10 * COIN, dest), self.transfer_out("TOLLED", rest, src_base), (COIN // 2, h), (COIN // 2, h)], [src])
        self.send(split)

        self.log.info("Credit: per script, used up in output order")
        src = [o for o in self.outpoints("TOLLED") if o["amount"] > 100 * COIN][0]
        prev_base = hex_str_to_bytes(n0.getrawtransaction(src["txid"], True)["vout"][src["vout"]]["scriptPubKey"]["hex"])[:25]
        amt = src["amount"]
        # twice back to the input script: the second is credited only with what is left
        over = self.build([self.transfer_out("TOLLED", amt - 5 * COIN, prev_base), self.transfer_out("TOLLED", 5 * COIN, prev_base)], [src])
        txid = self.send(over)
        assert_equal(self.tolls_paid(txid, h), 0)

        self.log.info("Two assets to one holder: the sum; the minimum per output")
        n0.issue("TOLLTWO", 100, "", "", 0, False, False, "", "", {"toll_amount": Decimal("0.00000001"), "toll_address": self.holder})
        self.mine()
        a = min((o for o in self.outpoints("TOLLED") if o["amount"] >= 10 * COIN), key=lambda o: o["amount"])
        b = self.outpoints("TOLLTWO")[0]
        outs = [self.transfer_out("TOLLED", a["amount"], dest), self.transfer_out("TOLLTWO", COIN, self.base()), self.transfer_out("TOLLTWO", COIN, self.base()),
                self.transfer_out("TOLLTWO", b["amount"] - 2 * COIN, dest)]
        need = calc_toll(a["amount"], COIN // 10) + 3 * MIN_TOLL
        self.refused(self.build(outs + [(need - 1, h)], [a, b]), "bad-txns-toll-insufficient")
        txid = self.send(self.build(outs + [(need, h)], [a, b]))
        assert_equal(self.tolls_paid(txid, h), need)

        self.log.info("Owner tokens never pay; the global burn address is free")
        owner = self.outpoints("TOLLED!")[0]
        self.send(self.build([self.transfer_out("TOLLED!", COIN, self.base())], [owner]))
        src = [o for o in self.outpoints("TOLLED") if o["amount"] >= COIN][0]
        outs = [self.transfer_out("TOLLED", COIN, self.script(self.global_burn))]
        if src["amount"] > COIN:
            outs.append(self.transfer_out("TOLLED", src["amount"] - COIN, hex_str_to_bytes(n0.getrawtransaction(src["txid"], True)["vout"][src["vout"]]["scriptPubKey"]["hex"])[:25]))
        self.send(self.build(outs, [src]))

    def test_p2sh_base(self):
        n0, n1, n2 = self.nodes
        self.log.info("Assets on a P2SH base: credit to the same script; a token-controlled address as receiver pays")
        h = self.holder_script
        lock = p2sh(ANYONE)
        n0.transfer("TOLLED", 20, n0.decodescript(bytes_to_hex_str(ANYONE))["p2sh"])
        self.mine()
        utxo = [u for u in n0.getaddressutxos({"addresses": [n0.decodescript(bytes_to_hex_str(ANYONE))["p2sh"]], "assetName": "TOLLED"})][0]
        coin = self.coin()
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff), CTxIn(COutPoint(int(utxo["txid"], 16), utxo["outputIndex"]), b"", 0xffffffff)]
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - COIN // 10, CScript(self.base())), CTxOut(0, CScript(asset_script(lock, transfer_data("TOLLED", 20 * COIN))))]
        signed = from_hex(CTransaction(), n0.signrawtransaction(to_hex(tx))["hex"])
        signed.vin[1].scriptSig = CScript([ANYONE])
        self.send(to_hex(signed))  # back to the same P2SH script: free
        utxo = [u for u in n0.getaddressutxos({"addresses": [n0.decodescript(bytes_to_hex_str(ANYONE))["p2sh"]], "assetName": "TOLLED"})][0]
        vault_base = self.script(self.vault)
        for paid, reason in ((0, "bad-txns-toll-insufficient"), (2 * COIN, None)):
            coin = self.coin()
            tx = CTransaction()
            tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff), CTxIn(COutPoint(int(utxo["txid"], 16), utxo["outputIndex"]), b"", 0xffffffff)]
            tx.vout = [CTxOut(int(coin["amount"] * COIN) - COIN // 10 - paid, CScript(self.base())), CTxOut(0, CScript(asset_script(vault_base, transfer_data("TOLLED", 20 * COIN))))]
            if paid:
                tx.vout.append(CTxOut(paid, CScript(h)))
            signed = from_hex(CTransaction(), n0.signrawtransaction(to_hex(tx))["hex"])
            signed.vin[1].scriptSig = CScript([ANYONE])
            if reason:
                self.refused(to_hex(signed), reason)
            else:
                self.send(to_hex(signed))

    def test_restricted(self):
        n0, n1, n2 = self.nodes
        self.log.info("Restricted asset with a toll: the change must pass the verifier, and goes back to the input script")
        tagged = n0.getnewaddress()
        n0.issuequalifierasset("#TOLLKYC", 5)
        n0.issue("RTOLL", 10)
        self.mine()
        for address in (tagged, self.holder):
            n0.addtagtoaddress("#TOLLKYC", address)
            self.mine()
        n0.issuerestrictedasset("$RTOLL", 100, "#TOLLKYC", tagged, "", 0, True, False, "", "", {"toll_amount": 1, "toll_address": self.holder})
        self.mine()
        assert_equal(n0.getassetdata("$RTOLL")["toll_amount"], 1)
        to = n1.getnewaddress()
        assert_raises_rpc_error(-8, None, n0.transfer, "$RTOLL", 5, to)  # untagged receiver
        n0.addtagtoaddress("#TOLLKYC", to)
        self.mine()
        self.tag_height = n0.getblockcount()  # -checklevel=4 can't go over a block with a tag (as in 4.8.0, feature-findings.md)
        txid = n0.transfer("$RTOLL", 5, to)[0]
        assert_equal(self.tolls_paid(txid, self.holder_script), 5 * COIN)
        tx = n0.getrawtransaction(txid, True)
        outs = sorted((o["scriptPubKey"]["asset"]["amount"], o["scriptPubKey"]["addresses"][0]) for o in tx["vout"]
                      if o["scriptPubKey"].get("asset", {}).get("name") == "$RTOLL")
        assert_equal(outs, sorted([(5, to), (95, tagged)]))
        sync_mempools(self.live)
        self.mine()

        self.log.info("Frozen holders: a frozen address can't send, a frozen toll address still collects")
        frozen, other = n1.getnewaddress(), n0.getnewaddress()
        for address in (frozen, other):  # several tags in one block
            n0.addtagtoaddress("#TOLLKYC", address)
        self.mine()
        n0.transfer("$RTOLL", 30, frozen)
        n0.transfer("$RTOLL", 30, self.holder)
        sync_mempools(self.live)
        self.mine()
        n0.freezeaddress("$RTOLL", frozen)
        n0.freezeaddress("$RTOLL", self.holder)
        sync_mempools(self.live)
        self.mine()
        self.tag_height = n0.getblockcount()
        assert_raises_rpc_error(None, None, n1.transferfromaddress, "$RTOLL", frozen, 5, tagged)
        before = n1.getreceivedbyaddress(self.holder, 0)
        n0.transfer("$RTOLL", 10, tagged)  # to the script it came from: free
        txid = n0.transfer("$RTOLL", 10, other)[0]
        assert_equal(self.tolls_paid(txid, self.holder_script), 10 * COIN)
        sync_mempools(self.live)
        assert_equal(n1.getreceivedbyaddress(self.holder, 0) - before, 10)
        self.mine()

    def test_updates(self):
        n0, n1, n2 = self.nodes
        self.log.info("updatetoll: lower, never raise, never from 0; one-way flags; parent's terms in a block")
        assert_raises_rpc_error(-26, "bad-asset-toll-raise", n0.updatetoll, "TOLLED", {"toll_amount": 1})
        set_by_issue = n0.getassetdata("TOLLED")["toll_set_by"]
        lowered = n0.updatetoll("TOLLED", {"toll_amount": Decimal("0.05")})
        self.mine()
        assert_equal(n0.getassetdata("TOLLED")["toll_amount"], Decimal("0.05"))
        assert_equal(n0.getassetdata("TOLLED")["toll_set_by"], self.origin(lowered))
        assert set_by_issue != self.origin(lowered)
        new_holder = n1.getnewaddress()
        moved = n0.updatetoll("TOLLED", {"toll_address": new_holder, "toll_address_mutable": False})
        self.mine()
        d = n0.getassetdata("TOLLED")
        assert_equal((d["toll_address"], d["toll_address_mutable"]), (new_holder, False))
        self.set_by_before_update = self.origin(moved)
        assert_equal(d["toll_set_by"], self.set_by_before_update)
        assert_equal(n1.getassetdata("TOLLED")["toll_set_by"], self.set_by_before_update)
        assert_raises_rpc_error(-26, "bad-asset-toll-holder-immutable", n0.updatetoll, "TOLLED", {"toll_address": self.holder})
        assert_raises_rpc_error(-26, "bad-asset-v2-flag", n0.updatetoll, "TOLLED", {"toll_address_mutable": True})
        assert_raises_rpc_error(-8, "bad-asset-toll-none", n0.updatetoll, "RTOLL", {"toll_amount": 0})
        assert_raises_rpc_error(-26, "bad-asset-toll-holder-immutable", n0.updatetoll, "TOLLED#ART", {"toll_address": self.holder})
        n0.updatetoll("TOLLED#ART", {"toll_amount": 1})  # a unique, with the root's owner token
        self.mine()
        assert_equal(n0.getassetdata("TOLLED#ART")["toll_amount"], 1)
        self.holder_script = self.script(new_holder)
        self.holder2 = new_holder

        self.log.info("Terms of the parent: an update and a transfer in one block")
        h_old = self.holder_script
        src = [o for o in self.outpoints("TOLLED") if o["amount"] >= 10 * COIN][0]
        src_base = hex_str_to_bytes(n0.getrawtransaction(src["txid"], True)["vout"][src["vout"]]["scriptPubKey"]["hex"])[:25]
        dest = self.base(n1.getnewaddress())
        owner = self.outpoints("TOLLED!")[0]
        lower = self.build([(COIN, self.base(self.burn["reissue_or_remint_asset"])), self.transfer_out("TOLLED!", COIN, self.base()),
                            (0, asset_script(self.base(), update_data(METADATA, "TOLLED", 0, 1, toll_section(COIN // 100, h_old, True, False))))], [owner])
        outs = [self.transfer_out("TOLLED", 10 * COIN, dest)]
        if src["amount"] > 10 * COIN:
            outs.append(self.transfer_out("TOLLED", src["amount"] - 10 * COIN, src_base))
        pays_new = self.build(outs + [(calc_toll(10 * COIN, COIN // 100), h_old)], [src])
        pays_old = self.build(outs + [(calc_toll(10 * COIN, COIN // 20), h_old)], [src], coin=self.coin())
        tip = n0.getbestblockhash()
        assert_equal(self.submit([lower, pays_new]), "bad-txns-toll-insufficient")
        assert_equal(n0.getbestblockhash(), tip)
        self.digest_before_update = self.digest()
        assert_equal(self.submit([lower, pays_old]), None)
        sync_blocks(self.live)
        self.update_block = n0.getbestblockhash()
        assert_equal(n0.getassetdata("TOLLED")["toll_amount"], Decimal("0.01"))
        assert_equal(n0.getassetdata("TOLLED")["toll_set_by"], self.origin(n0.decoderawtransaction(lower)["txid"]))

        self.log.info("Raw update rules")
        owner = self.outpoints("TOLLED!")[0]
        raise_ = self.build([(COIN, self.base(self.burn["reissue_or_remint_asset"])), self.transfer_out("TOLLED!", COIN, self.base()),
                             (0, asset_script(self.base(), update_data(METADATA, "TOLLED", 0, 1, toll_section(COIN, h_old, True, False))))], [owner])
        self.refused(raise_, "bad-asset-toll-raise")
        remint = self.build([(COIN // 10, self.base(self.burn["reissue_or_remint_asset"])), self.transfer_out("TOLLED!", COIN, self.base()),
                             (0, asset_script(self.base(), b"R\x03\x03\x05" + name_bytes("TOLLED") + i64(COIN) + b"\xff" + toll_section(0, h_old, True, False)))], [owner])
        self.refused(remint, "bad-asset-v2-operation")

    def test_mempool(self):
        n0, n1, n2 = self.nodes
        self.log.info("Mempool: a transfer paid by the old terms goes when a block changes the holder")
        n0.issue("MTOLL", 100, "", "", 0, True, False, "", "", {"toll_amount": 1, "toll_address": self.holder})
        self.mine()
        txid = n0.transfer("MTOLL", 3, n1.getnewaddress())[0]
        assert txid in n0.getrawmempool()
        owner = self.outpoints("MTOLL!")[0]
        update = self.build([(COIN, self.base(self.burn["reissue_or_remint_asset"])), self.transfer_out("MTOLL!", COIN, self.base()),
                             (0, asset_script(self.base(), update_data(METADATA, "MTOLL", 0, 1, toll_section(COIN, self.script(n1.getnewaddress())))))], [owner])
        assert_equal(self.submit([update]), None)
        sync_blocks(self.live)
        assert txid not in n0.getrawmempool()
        assert_equal(n0.getassetdata("MTOLL")["toll_address"] != self.holder, True)

    def test_reorg_restart(self):
        n0, n1, n2 = self.nodes
        self.log.info("Reorg back over the update: the terms come back; restart, reindex, checklevel 4")
        digest = self.digest()
        terms = n0.getassetdata("TOLLED")
        n0.invalidateblock(self.update_block)
        assert_equal(n0.getassetdata("TOLLED")["toll_amount"], Decimal("0.05"))
        assert_equal(n0.getassetdata("TOLLED")["toll_set_by"], self.set_by_before_update)
        assert_equal(self.digest(), self.digest_before_update)
        n0.reconsiderblock(self.update_block)
        assert_equal(n0.getassetdata("TOLLED"), terms)
        assert_equal(self.digest(), digest)
        sync_blocks(self.live)
        height, best = n0.getblockcount(), n0.getbestblockhash()
        for args in ([], ["-reindex"], ["-checklevel=4", "-checkblocks=%d" % (height - self.tag_height - 2)]):
            self.restart_node(0, self.extra_args[0] + args + ["-mocktime=%d" % self.mocktime])
            wait_until(lambda: n0.getblockcount() == height and n0.getbestblockhash() == best, err_msg="node0 back at the tip", timeout=120)
            assert_equal(n0.getassetdata("TOLLED"), terms)
            assert_equal(self.digest(), digest)
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.live)
        assert_equal(self.digest(n1), digest)

    # ---- G3, G4, G9 (impact matrix gaps)

    def terms(self, name="TOLLED"):
        d = self.nodes[0].getassetdata(name)
        return int(d["toll_amount"] * COIN), hex_str_to_bytes(d["toll_holder"])

    def test_burn_mint(self):
        n0, n1, n2 = self.nodes
        self.log.info("G9: a burn is not a sale: the burn-mint address is toll-free too")
        amount, holder = self.terms()
        burn_mint = self.burn["burn_mint_address"]
        txid = n0.transfer("TOLLED", 1, burn_mint)[0]
        assert_equal(self.tolls_paid(txid, holder), 0)
        assert_equal(n0.estimatetransfertoll("TOLLED", 1, burn_mint)["total_toll"], 0)
        self.mine()
        src = [o for o in self.outpoints("TOLLED") if o["amount"] > 2 * COIN][0]
        src_base = hex_str_to_bytes(n0.getrawtransaction(src["txid"], True)["vout"][src["vout"]]["scriptPubKey"]["hex"])[:25]
        outs = [self.transfer_out("TOLLED", COIN, self.script(burn_mint)), self.transfer_out("TOLLED", src["amount"] - COIN, src_base)]
        txid = self.send(self.build(outs, [src]))
        assert_equal(self.tolls_paid(txid, holder), 0)

    def htlc(self, sisyphus, secret_hash, recipient, refund, locktime):
        """asset-offers.md 2.1 (evrlight) and 2.2 (sisyphus)"""
        if sisyphus:
            return CScript([OP_IF, OP_SIZE, b"\x20", OP_EQUALVERIFY, OP_SHA256, secret_hash, OP_EQUALVERIFY, recipient,
                            OP_ELSE, locktime, OP_CHECKLOCKTIMEVERIFY, OP_DROP, refund, OP_ENDIF, OP_CHECKSIG])
        return CScript([OP_SIZE, b"\x20", OP_EQUALVERIFY, OP_SHA256, secret_hash, OP_EQUAL, OP_IF, recipient,
                        OP_ELSE, locktime, OP_CHECKLOCKTIMEVERIFY, OP_DROP, refund, OP_ENDIF, OP_CHECKSIG])

    def spend_htlc(self, redeem, key, unlock, outs, locktime=0):
        """A coin input and the HTLC's asset coin; outs: (value, script). unlock: the pushes before the redeem script"""
        n0 = self.nodes[0]
        address = n0.decodescript(bytes_to_hex_str(redeem))["p2sh"]
        utxo = n0.getaddressutxos({"addresses": [address], "assetName": "TOLLED"})[0]
        coin = self.coin()
        tx = CTransaction()
        tx.nLockTime = locktime
        tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xfffffffe),
                  CTxIn(COutPoint(int(utxo["txid"], 16), utxo["outputIndex"]), b"", 0xfffffffe)]
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - COIN // 10 - sum(v for v, _ in outs), CScript(self.base()))]
        tx.vout += [CTxOut(v, CScript(s)) for v, s in outs]
        signed = from_hex(CTransaction(), n0.signrawtransaction(to_hex(tx))["hex"])
        sighash = sighash_all(redeem, signed, 1)
        sig = key.sign_ecdsa(sighash) + bytes([SIGHASH_ALL])
        signed.vin[1].scriptSig = CScript([sig] + unlock + [redeem])
        return to_hex(signed)

    def test_htlc(self):
        n0, n1, n2 = self.nodes
        self.log.info("G4: a swap pays the toll once, when the asset is locked into the HTLC; claim and refund pay none")
        amount, holder = self.terms()
        recipient, refund = ECKey(), ECKey()
        recipient.generate()
        refund.generate()
        height = n0.getblockcount()
        for sisyphus in (False, True):
            secret = os.urandom(32)
            redeem = self.htlc(sisyphus, sha256(secret), recipient.get_pubkey().get_bytes(), refund.get_pubkey().get_bytes(), height + 1000)
            address = n0.decodescript(bytes_to_hex_str(redeem))["p2sh"]
            # locking it in: an ordinary transfer to a new script, the wallet adds the toll
            txid = n0.transfer("TOLLED", 10, address)[0]
            assert_equal(self.tolls_paid(txid, holder), calc_toll(10 * COIN, amount))
            self.mine()
            # the claim sends it on, split to two fresh scripts: no toll output, accepted
            unlock = [secret, OP_1] if sisyphus else [secret]
            outs = [self.transfer_out("TOLLED", 4 * COIN, self.base(n1.getnewaddress())), self.transfer_out("TOLLED", 6 * COIN, self.base(n1.getnewaddress()))]
            claim = self.spend_htlc(redeem, recipient, unlock, outs)
            assert_equal(n0.decoderawtransaction(claim)["vout"][-1]["scriptPubKey"]["asset"]["amount"], 6)
            txid = self.send(claim)
            assert_equal(self.tolls_paid(txid, holder), 0)

        self.log.info("G4: the refund path out of an HTLC is free too; more out than the HTLC held pays")
        secret = os.urandom(32)
        redeem = self.htlc(False, sha256(secret), recipient.get_pubkey().get_bytes(), refund.get_pubkey().get_bytes(), height)
        address = n0.decodescript(bytes_to_hex_str(redeem))["p2sh"]
        n0.transfer("TOLLED", 10, address)
        self.mine()
        src = [o for o in self.outpoints("TOLLED") if o["amount"] >= 5 * COIN][0]
        # with a wallet asset coin, all to one fresh script: only what didn't come out of the HTLC pays
        need = calc_toll(src["amount"], amount)
        for paid, reason in ((need - 1, "bad-txns-toll-insufficient"), (need, None)):
            hextx = self.refund_with_extra(redeem, refund, height, src, paid, holder)
            if reason:
                self.refused(hextx, reason)
            else:
                txid = self.send(hextx)
                assert_equal(self.tolls_paid(txid, holder), need)

    def refund_with_extra(self, redeem, key, locktime, src, paid, holder):
        """Refund of the HTLC plus a wallet asset coin, all to one fresh script"""
        n0 = self.nodes[0]
        address = n0.decodescript(bytes_to_hex_str(redeem))["p2sh"]
        utxo = n0.getaddressutxos({"addresses": [address], "assetName": "TOLLED"})[0]
        coin = self.coin()
        tx = CTransaction()
        tx.nLockTime = locktime
        tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xfffffffe),
                  CTxIn(COutPoint(int(utxo["txid"], 16), utxo["outputIndex"]), b"", 0xfffffffe),
                  CTxIn(COutPoint(int(src["txid"], 16), src["vout"]), b"", 0xfffffffe)]
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - COIN // 10 - paid, CScript(self.base())),
                   CTxOut(0, CScript(asset_script(self.base(), transfer_data("TOLLED", 10 * COIN + src["amount"])))), CTxOut(paid, CScript(holder))]
        signed = from_hex(CTransaction(), n0.signrawtransaction(to_hex(tx))["hex"])
        sighash = sighash_all(redeem, signed, 1)
        signed.vin[1].scriptSig = CScript([key.sign_ecdsa(sighash) + bytes([SIGHASH_ALL]), bytes(32), redeem])
        return to_hex(signed)

    def test_assetauth(self):
        n0, n1, n2 = self.nodes
        self.log.info("G3: spends from a token-controlled address pay the tolls of what leaves it")
        amount, holder = self.terms()
        n0.transfer("TOLLED", 30, self.vault)
        self.mine()
        dest = n1.getnewaddress()
        result = n0.spendassetauth(self.vault, {dest: {"transfer": {"TOLLED": 5}}})
        need = calc_toll(5 * COIN, amount)
        assert_equal(result["tolls"], Decimal(need) / COIN)
        assert_equal(self.tolls_paid(result["txid"], holder), need)
        self.mine()
        assert_equal(n1.listassetbalancesbyaddress(dest)["TOLLED"], 5)

        # createassetauthtx: the unsigned transaction has the toll output
        created = n0.createassetauthtx(self.vault, {n1.getnewaddress(): {"transfer": {"TOLLED": 2}}})
        need = calc_toll(2 * COIN, amount)
        assert_equal(created["tolls"], Decimal(need) / COIN)
        decoded = n0.decoderawtransaction(created["hex"])
        assert_equal(sum(int(o["value"] * COIN) for o in decoded["vout"] if hex_str_to_bytes(o["scriptPubKey"]["hex"]) == holder), need)
        signed = n0.signrawtransaction(created["hex"], created.get("prevtxs", []), None, "ALL", True)
        assert signed["complete"], signed
        self.send(signed["hex"])

        # walletassetauthop moves only owner tokens and qualifiers (never tolled) and issues new units: nothing owed
        n0.issue("TOLLAUTH", 100, "", "", 0, True, False, "", "", {"toll_amount": 1, "toll_address": self.holder})
        self.mine()
        n0.transfer("TOLLAUTH!", 1, self.vault)
        self.mine()
        txid = n0.walletassetauthop(self.vault, "reissue", {"asset_name": "TOLLAUTH", "qty": 5, "to_address": n1.getnewaddress()},
                                    {"fee_from": "wallet"})
        assert_equal(self.tolls_paid(txid, self.script(self.holder)), 0)
        self.mine()
        assert_equal(n0.getassetdata("TOLLAUTH")["amount"], 105)

    def test_old_node(self):
        n0, n1, n2 = self.nodes
        if self.old_binary:
            self.log.info("The released node stays where the new nodes let it go (at most the assets_v2 activation), on the same chain")
            assert_equal(n2.getblockcount(), self.v2_height)
        else:
            self.log.info("The node without tolls stays at the block before the first toll issuance")
        assert n2.getblockcount() < n0.getblockcount()
        assert_equal(n2.getblockhash(n2.getblockcount()), n0.getblockhash(n2.getblockcount()))

    def run_test(self):
        self.used = set()
        self.live = self.nodes
        self.burn = self.nodes[0].getburnaddresses()
        self.global_burn = self.burn["global_burn_address"]
        self.test_before_activation()
        self.test_activation()
        self.test_issue()
        self.test_wallet_transfer()
        self.test_consensus()
        self.test_p2sh_base()
        self.test_restricted()
        self.test_updates()
        self.test_mempool()
        self.test_reorg_restart()
        self.test_burn_mint()
        self.test_htlc()
        self.test_assetauth()
        self.test_old_node()


if __name__ == '__main__':
    TollsTest().main()
