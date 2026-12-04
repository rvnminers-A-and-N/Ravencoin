#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""assets_v2 as a whole: the features with each other. docs/proposals/assets-v2.md
Each feature's own test: feature_assets_p2sh*.py, feature_p2ah.py, feature_mineable_*.py, feature_assets_v2_metadata.py

Nodes:
  node0  wallet, all indexes
  node1  second node, standard transactions only
  node2  assets_v2 never starts: the rules before it

Set RVN_OLD_RAVEND to a v4.8.0 ravend to use it as node2 instead.
"""

import hashlib
import http.client
import os
import socket
import struct
from decimal import Decimal

from feature_assets_v2_metadata import (AssetsV2MetadataTest, BURN, CID0, CID0B, COIN, METADATA, REISSUE, REMINT, WINDOW,
                                        asset_script, i64, issue_data, name_bytes, transfer_data, txid_field, update_data)
from feature_p2ah import preimage, p2ah_script, push
from test_framework.authproxy import JSONRPCException
from test_framework.messages import CTransaction, CTxOut, MsgVersion, from_hex, to_hex
from test_framework.mineable import pool_block, registration_script
from test_framework.mininode import COutPoint, CTxIn
from test_framework.script import CScript, hash160
from test_framework.util import (assert_equal, assert_raises_rpc_error, bytes_to_hex_str, connect_nodes_bi, disconnect_nodes,
                                 hex_str_to_bytes, p2p_port, set_node_times, sync_blocks, sync_mempools, wait_until)

LOCATION = "bad-txns-op-rvn-asset-not-in-right-script-location"
ENVELOPE = "bad-asset-v2-envelope"
ANYONE = b"\x51"  # redeem script: OP_TRUE


def evrlight_script(base, name, amount, pad=b"\x13"):
    """The transfer that EvrLight's library writes: a byte before the marker, in the same push"""
    return base + b"\xc0" + push(pad + b"rvn" + transfer_data(name, amount)) + b"\x75"


def p2sh_script(redeem):
    return b"\xa9\x14" + hash160(redeem) + b"\x87"


def typed(kind, hash20, name, flag):
    data = name_bytes(name) + bytes([flag])
    return b"\xc0\x15" + bytes([kind]) + hash20 + push(data)


class AssetsV2Test(AssetsV2MetadataTest):
    # ---- helpers

    def tca(self, names, m=1):
        info = self.nodes[0].addassetauthaddress(m, names)
        assert_equal(info["preimage"], bytes_to_hex_str(preimage(m, names)))
        return info["address"]

    def multisig(self):
        n0 = self.nodes[0]
        return n0.addmultisigaddress(1, [n0.validateaddress(n0.getnewaddress())["pubkey"]])

    def balance(self, address, name):
        return self.nodes[0].listassetbalancesbyaddress(address).get(name, 0)

    def line(self, start, node=None):
        return [x for x in (node or self.nodes[0]).getassetstatedigest(True)["lines"] if x.startswith(start)]

    def evrlight(self, name, when, fP2SH=True):
        """EvrLight's transfer (c0 <n+1> 13 "rvnt" ...) to P2PKH and, with assets_v2, to P2SH(OP_TRUE), through the mempool;
        the P2SH coin is then spent as P2SH"""
        n0 = self.nodes[0]
        out = max(n0.listmyassets(name, True)[name]["outpoints"], key=lambda o: o["amount"])
        token = {"txid": out["txid"], "vout": out["vout"], "amount": int(Decimal(str(out["amount"])) * COIN)}
        script_k = evrlight_script(self.base(), name, 2 * COIN)
        outputs = [(0, script_k)]
        if fP2SH:
            script_s = evrlight_script(p2sh_script(ANYONE), name, 3 * COIN)
            outputs.insert(0, (0, script_s))
        sent = 5 * COIN if fP2SH else 2 * COIN
        hextx = self.build(outputs + [(0, asset_script(self.base(), transfer_data(name, token["amount"] - sent)))], [token])
        txid = n0.sendrawtransaction(hextx)
        self.mine()
        assert_equal(n0.decodescript(bytes_to_hex_str(script_k))["asset"]["amount"], 2)
        if fP2SH:
            address_s = n0.decodescript(bytes_to_hex_str(ANYONE))["p2sh"]
            assert_equal(self.balance(address_s, name), 3)
            assert_equal(n0.decodescript(bytes_to_hex_str(script_s))["asset"]["amount"], 3)
            # spent as P2SH: the redeem script runs
            coin = self.coin()
            spend = CTransaction()
            spend.vin.append(CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff))
            spend.vin.append(CTxIn(COutPoint(int(txid, 16), 1), push(ANYONE), 0xffffffff))  # after build's change
            spend.vout.append(CTxOut(int(coin["amount"] * COIN) - COIN // 10, CScript(self.base())))
            spend.vout.append(CTxOut(0, CScript(asset_script(self.base(), transfer_data(name, 3 * COIN)))))
            signed = n0.signrawtransaction(to_hex(spend))["hex"]
            n0.sendrawtransaction(self.script_sig_input(signed, {"txid": txid, "vout": 1}, push(ANYONE)))
            self.mine()
            assert_equal(self.balance(address_s, name), 0)
        self.log.info("EvrLight's transfer %s: kept%s" % (when, " on P2SH and P2PKH, the P2SH coin spent as P2SH" if fP2SH else " on P2PKH"))

    def script_sig_input(self, hextx, prevout, script):
        """Set the scriptSig of one input"""
        tx = from_hex(CTransaction(), hextx)
        for txin in tx.vin:
            if (txin.prevout.hash, txin.prevout.n) == (int(prevout["txid"], 16), prevout["vout"]):
                txin.scriptSig = CScript(script)
        return to_hex(tx)

    def tca_output(self, address, name=None):
        """An unspent output of a token-controlled address: coin, or of an asset"""
        for u in self.nodes[0].listassetauthutxos(address):
            if u.get("asset", {}).get("name") == name:
                return {"txid": u["txid"], "vout": u["vout"], "amount": u["amount"]}
        raise AssertionError("nothing in %s: %s" % (address, name))

    def sign_tca(self, hextx, inputs, raw):
        """Sign with the wallet's keys, and reveal the preimage at the token-controlled address's inputs"""
        n0 = self.nodes[0]
        prevs = []
        for u in inputs:
            out = n0.gettxout(u["txid"], u["vout"])
            prevs.append({"txid": u["txid"], "vout": u["vout"], "scriptPubKey": out["scriptPubKey"]["hex"], "amount": out["value"],
                          "assetAuthPreimage": bytes_to_hex_str(raw)})
        signed = n0.signrawtransaction(hextx, prevs, None, "ALL", True)
        assert signed["complete"], signed
        return signed["hex"]

    def in_block(self, hextx, reason=None, node=None):
        result = self.submit([hextx] if isinstance(hextx, str) else hextx, node)
        assert_equal(result, reason)
        sync_blocks(self.live)

    # ---- tests

    def test_before(self):
        n0, n1, n2 = self.nodes
        self.log.info("Before activation: every form is kept out of the mempool, and a block is what it is for v4.8.0")
        n0.generate(432)
        self.sync_all()
        self.burn_addresses = n0.getburnaddresses()
        self.burn_mint = self.burn_addresses["burn_mint_address"]
        for name in ("ACME", "TOK", "SEC", "OLD", "UNITS"):
            n0.issue(name, 1000, "", "", 0, True, True, CID0)
        n0.issue("ACME2", 1000)
        n0.issuequalifierasset("#KYC", 10)
        self.mine()
        n0.issueunique("ACME", ["NFT"])
        self.mine()
        # The asset activation of the coinbase rule
        while n0.getblockchaininfo()["bip9_softforks"]["coinbase"]["status"] != "active":
            self.mine(50)

        k = self.base()
        self.redeem = b"\x51"  # OP_1
        s = p2sh_script(self.redeem)
        self.raw = preimage(1, ["ACME!"])
        a = p2ah_script(self.raw)
        self.hash_s, self.hash_a = hash160(self.redeem), hash160(self.raw)
        token = self.token("OLD")

        def move(script):
            return self.build([(0, script), (0, asset_script(k, transfer_data("OLD", token["amount"] - COIN)))], [token])
        data = transfer_data("OLD", COIN)
        forms = {
            "Q": (self.issue_tx("EARLY", COIN, 0, "rmb"), "bad-txns-bad-asset-transaction"),
            "R": (self.update_tx(update_data(METADATA, "ACME", 0, "rmb", meta=txid_field()), "ACME!", METADATA), LOCATION),
            "S": (move(asset_script(s, data)), LOCATION),
            "S junk": (self.build([(0, s + b"\xc0\x51")]), LOCATION),
            "A": (move(asset_script(a, data)), None),
            "A coin": (self.build([(COIN, a)]), None),
            "tag": (self.build([(0, typed(2, self.hash_s, "#KYC", 1))]), None),
            "reserved": (self.build([(0, b"\xc0\x21\x04" + b"\x11" * 32)]), None),
            "registration": (self.build([(0, registration_script("&ACME", 1000 * COIN, 100 * COIN, 1))]), None),
        }
        for what, (hextx, reason) in forms.items():
            assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, hextx)
            if reason is not None:
                assert_equal((what, self.submit([hextx], n2)), (what, reason))
                assert_equal((what, self.submit([hextx])), (what, reason))
        address_s = n0.decodescript(bytes_to_hex_str(self.redeem))["p2sh"]
        address_a = n0.getassetauthaddress("ACME")["address"]
        for address in (address_s, address_a):
            assert_raises_rpc_error(-32600, None, n0.addtagtoaddress, "#KYC", address)
        assert_raises_rpc_error(-32600, "not active", n0.issuemineable, "ACME", 1000, 100)
        assert_raises_rpc_error(-32600, "not active", n0.updatemetadata, "ACME", "", CID0B)
        self.address_a = address_a
        self.address_s = address_s

        n0.issue("LIGHT", 1000)
        self.mine()
        self.evrlight("LIGHT", "before activation", fP2SH=False)

        self.log.info("A legacy issuance can carry anything: coins and data without meaning")
        owner = asset_script(k, b"o" + name_bytes("CARRIER!"))
        issue = asset_script(k, b"q" + name_bytes("CARRIER") + i64(COIN) + bytes([0, 1, 0]))
        odd = b"\x61" * 25
        carrier = self.build([self.burn_out("issue_asset", 500 * COIN),
                              (2 * COIN, asset_script(s, transfer_data("ACME!", COIN))),
                              (2 * COIN, asset_script(s, transfer_data("ACME!", 0))),
                              (2 * COIN, asset_script(s, b"q" + name_bytes("OTHER") + i64(COIN) + bytes([0, 1, 0]))),
                              (2 * COIN, s + b"\xc0\x51"),
                              (2 * COIN, asset_script(k, issue_data("ACME", 5 * COIN, 0, "rmb"))),
                              (2 * COIN, a),
                              (0, typed(3, self.hash_a, "#KYC", 1)),
                              (0, owner), (0, issue)])
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, carrier)
        self.in_block(carrier)
        sync_blocks(self.nodes)  # node2 took the block too
        self.carrier = from_hex(CTransaction(), carrier)
        self.carrier.calc_x16r()
        for n in range(2, 8):
            assert_equal(n0.gettxout(self.carrier.hash, n)["value"], 2)
        assert_equal(n0.checkaddresstag(address_a, "#KYC"), False)
        # the old coin on "P2SH" is a hash lock: whoever shows the redeem script has it
        self.spend_old(2, odd)
        # an asset on the P2AH form is credited to the key hash of the same bytes
        self.in_block(move(asset_script(a, data)))
        assert_equal(self.balance(address_a, "OLD"), 0)

        self.log.info("A coinbase too")
        assert_equal(n0.submitblock(self.block_with_coinbase([(0, asset_script(s, transfer_data("&ACME", COIN)))])), LOCATION)
        assert_equal(n0.submitblock(self.block_with_coinbase([(0, asset_script(a, transfer_data("&ACME", COIN)))])), "bad-txns-coinbase-contains-asset-txes")
        block = self.block_with_coinbase([(0, typed(2, self.hash_s, "#KYC", 1)), (0, a)])
        assert_equal(n0.submitblock(block), None)
        sync_blocks(self.nodes)
        self.digest_old = self.digest()

    def spend_old(self, n, odd):
        """Spend output n of the carrier, which has the form of an asset on P2SH, as the hash lock it is"""
        n0 = self.nodes[0]
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(int(self.carrier.hash, 16), n), push(self.redeem), 0xffffffff))
        tx.vout.append(CTxOut(COIN, CScript(self.base())))
        self.in_block(to_hex(tx))

    def block_with_coinbase(self, outs, txs=()):
        from test_framework.blocktools import create_block, create_coinbase
        node = self.nodes[0]
        height = node.getblockcount() + 1
        template = node.getblocktemplate()
        coinbase = create_coinbase(height)
        for value, script in outs:
            coinbase.vout.append(CTxOut(value, CScript(script)))
        coinbase.rehash()
        block = create_block(int(node.getbestblockhash(), 16), coinbase, template["curtime"])
        block.nVersion = template["version"]
        block.nBits = int(template["bits"], 16)
        for hextx in txs:
            block.vtx.append(from_hex(CTransaction(), hextx))
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return bytes_to_hex_str(block.serialize(True))

    def test_boundary(self):
        n0, n1, n2 = self.nodes
        self.log.info("Activation: everything at once, in the same block")
        mocktime = self.v2_start + 60
        while True:
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if self.status(n0) == "locked_in":
                break
            self.mine(left)
            mocktime += left
        self.mocktime = mocktime
        self.mine(left - 1)

        k = self.base()
        tok, units = self.token("TOK"), self.token("UNITS")
        kyc = self.token("#KYC")
        s, a = self.base(self.address_s), self.base(self.address_a)
        # each with a coin of its own, so that they don't conflict
        update = self.update_tx(update_data(METADATA, "ACME", 0, "rmb", meta=txid_field()), "ACME!", METADATA)
        to_s = self.build([(0, asset_script(s, transfer_data("TOK", 400 * COIN))), (0, asset_script(k, transfer_data("TOK", 600 * COIN)))], [tok])
        to_a = self.build([(0, asset_script(a, transfer_data("UNITS", 400 * COIN))), (0, asset_script(k, transfer_data("UNITS", 600 * COIN)))], [units])
        coin_a = self.build([(50 * COIN, a)])
        tag = self.build([self.burn_out("add_null_qualifier_tag", COIN // 10), (0, typed(3, self.hash_a, "#KYC", 1)),
                          (0, asset_script(k, transfer_data("#KYC", kyc["amount"])))], [kyc])
        bad = self.build([(0, asset_script(s, transfer_data("#KYC", COIN)))])
        for hextx in (update, to_s, to_a, coin_a, tag):
            assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, hextx)
        for hextx in (update, to_s):
            assert_equal(self.submit([hextx]), LOCATION)
        # the last block before, with what v4.8.0 gives another meaning
        hashlock = self.build([(COIN, a)])
        early_tag = self.build([(0, typed(3, self.hash_a, "#KYC", 1))])
        self.digest_before = self.digest()
        # accepted by the old reading (non-standard), refused by the new one: it must not stay in the mempool
        old = self.token("OLD")
        odd = n0.sendrawtransaction(self.build([(0, asset_script(b"\x61" * 25, transfer_data("OLD", COIN))),
                                                (0, asset_script(k, transfer_data("OLD", old["amount"] - COIN)))], [old]))
        self.in_block([hashlock, early_tag])
        assert odd not in n0.getrawmempool()
        n0.abandontransaction(odd)
        assert_equal(n0.getbestblockhash(), n2.getbestblockhash())
        assert_equal(self.status(n0), "active")  # for the next block
        self.activation_height = n0.getblockcount() + 1
        assert_equal(self.activation_height % WINDOW, 0)
        assert_equal(n0.checkaddresstag(self.address_a, "#KYC"), False)
        assert_equal(self.digest(), self.digest_before)
        self.last_old = n0.getbestblockhash()

        # the first block with it
        self.live = self.nodes[0:2]
        for hextx in (update, to_s, to_a, coin_a, tag):
            n0.sendrawtransaction(hextx)
        registration = n0.issuemineable("ACME2", 1000, 100, 1, 0, 10)
        sync_mempools(self.live)
        block = n0.generate(1)[0]
        sync_blocks(self.live)
        assert_equal(n0.getrawmempool(), [])
        assert registration in n0.getblock(block)["tx"]
        self.check("ACME", version=2, issue_version=1)
        assert_equal(self.balance(self.address_s, "TOK"), 400)
        assert_equal(self.balance(self.address_a, "UNITS"), 400)
        assert_equal(n0.checkaddresstag(self.address_a, "#KYC"), True)
        assert_equal(n0.getmineableinfo("&ACME2")["start_height"], self.activation_height)
        assert_equal(len(self.line("M|&ACME2|")), 1)
        assert_equal(self.digest(n1), self.digest())

        self.log.info("A node without the deployment stops here")
        result = n2.submitblock(n0.getblock(block, False))
        assert result not in (None, "inconclusive"), result
        assert_equal(n2.getblockcount(), self.activation_height - 1)
        if self.old_binary:
            # and isn't a peer any more (A-8)
            for node in (n0, n1):
                wait_until(lambda: all(p["version"] >= 70031 for p in node.getpeerinfo()), err_msg="old peer", timeout=30)
        else:
            disconnect_nodes(n1, 2)

        self.log.info("Coins from before are what they were")
        self.spend_old(3, None)  # amount 0 in its "asset": a coin like any other
        self.spend_old(4, None)
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(int(self.carrier.hash, 16), 5), push(self.redeem), 0xffffffff))
        tx.vout.append(CTxOut(COIN, CScript(asset_script(self.base(), transfer_data("ACME!", COIN)))))
        tx.vout[0].nValue = 0
        assert self.submit([to_hex(tx)]).startswith("bad-tx-inputs-outputs-mismatch")
        # the hash lock of the P2AH form needs no token (the switch for early coins is off on regtest)
        lock = from_hex(CTransaction(), hashlock)
        lock.calc_x16r()
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(int(lock.hash, 16), 1), push(self.raw), 0xffffffff))
        tx.vout.append(CTxOut(COIN // 2, CScript(self.base())))
        self.in_block(to_hex(tx))
        # nothing that looks like S-5's scripts may be made any more, OP_RETURN excepted
        odd = b"\x61" * 25
        token = self.token("OLD")
        bad = self.build([(0, asset_script(odd, transfer_data("OLD", COIN))), (0, asset_script(k, transfer_data("OLD", token["amount"] - COIN)))], [token])
        self.refused(bad, "bad-txns-asset-base")
        exempt = self.build([(0, asset_script(b"\x6a" + b"\x18" + b"\x61" * 23, b"x"))])
        # (the location rule of transfers refuses it, as before; in an issuance it is data)
        owner = asset_script(k, b"o" + name_bytes("EXEMPT!"))
        issue = asset_script(k, b"q" + name_bytes("EXEMPT") + i64(COIN) + bytes([0, 1, 0]))
        with_data = self.build([self.burn_out("issue_asset", 500 * COIN), (0, asset_script(b"\x6a" + b"\x17" + b"\x61" * 23, b"x")), (0, owner), (0, issue)])
        self.in_block(with_data)
        assert exempt

    def test_forms(self):
        n0, n1, n2 = self.nodes
        self.log.info("Letters and asset types on every base, and the strict envelope")
        s, a = self.multisig(), self.tca(["TOK!"])
        for i, address in enumerate((s, a)):
            name = "FORM%d" % i
            n0.issue(name, 1000, address, "", 0, True, False, "", "", {"metadata_mutable": True, "remintable": True})
            self.mine()
            assert_equal(self.balance(address, name), 1000)
            assert_equal(self.balance(address, name + "!"), 1)  # owner tokens go with the asset
            base = bytes_to_hex_str(self.base(address))
            assert_equal(self.line("O|%s!|" % name), ["O|%s!|%s" % (name, base)])
        # from P2SH the wallet can work: reissue to the token-controlled address and to the script
        n0.reissue("FORM0", 10, a, s, True, -1, "", "", {"version": 2})
        self.mine()
        assert_equal(self.balance(a, "FORM0"), 10)
        n0.reissue("FORM0", 10, s, s)
        self.mine()
        assert_equal(self.balance(s, "FORM0"), 1010)
        n0.issueunique("FORM0", ["U1"], [CID0], s, s, None, {"metadata_mutable": True})
        n0.issue("FORM0/SUB", 5, s)
        self.mine()
        assert_equal(self.balance(s, "FORM0#U1"), 1)
        n0.updatemetadata("FORM0#U1", s, CID0B)
        self.mine()
        self.check("FORM0#U1", ipfs_hash=CID0B)
        assert_equal(self.balance(s, "FORM0#U1"), 1)  # not moved
        # messages and expiry on both
        n0.transfer("FORM0", 1, s, CID0, self.mocktime + 100000)
        n0.transfer("FORM0", 1, a, CID0, self.mocktime + 100000)
        self.mine()
        assert_equal(self.balance(a, "FORM0"), 11)

        token = self.token("OLD")
        rest = (0, asset_script(self.base(), transfer_data("OLD", token["amount"] - COIN)))
        for address in (s, a):
            good = asset_script(self.base(address), transfer_data("OLD", COIN))
            n = len(self.base(address))
            for script in (good[:-1], good + b"\x75", good[:-1] + b"\x61", good[:n + 1] + b"\x4c" + good[n + 1:], good.replace(b"rvnt", b"evrt"),
                           good.replace(b"rvnt", b"rvnz"), asset_script(self.base(address), transfer_data("OLD", COIN) + b"\x00"),
                           self.base(address) + b"\xc0"):
                self.refused(self.build([(0, script), rest], [token]), ENVELOPE)
            # value (S-7)
            self.refused(self.build([(COIN, good), rest], [token]), "bad-txns-asset-transfer-amount-isn't-zero")
        # EvrLight's transfer: that byte only, a transfer only, P2PKH and P2SH only
        self.evrlight("LIGHT", "after activation")
        assert_equal(evrlight_script(bytes.fromhex("a9141560ea68776eb3a8c5d96b221c662aaa5e492f5f87"), "GOLD", 5 * COIN).hex(),
                     "a9141560ea68776eb3a8c5d96b221c662aaa5e492f5f87c0121372766e74044" "74f4c440065cd1d0000000075")
        token = self.token("OLD")
        rest = (0, asset_script(self.base(), transfer_data("OLD", token["amount"] - COIN)))
        for script in (evrlight_script(self.base(a), "OLD", COIN), evrlight_script(self.base(s), "OLD", COIN, b"\x12"),
                       evrlight_script(self.base(s), "OLD", COIN).replace(b"rvnt", b"rvno")):
            self.refused(self.build([(0, script), rest], [token]), ENVELOPE)
        # nothing of it in a coinbase, except claims
        for script in (asset_script(self.base(s), transfer_data("OLD", COIN)), asset_script(self.base(a), transfer_data("OLD", COIN)),
                       asset_script(self.base(s), issue_data("CBASE", COIN, 0, "r")), typed(2, self.hash_s, "#KYC", 0)):
            assert_equal(n0.submitblock(self.block_with_coinbase([(0, script)])), "bad-txns-coinbase-contains-asset-txes")
        for script, reason in ((self.base(s) + b"\xc0\x51", ENVELOPE), (asset_script(b"\x61" * 25, transfer_data("OLD", COIN)), "bad-txns-coinbase-contains-asset-txes"),
                               (b"\xc0\x21\x04" + b"\x11" * 32, "bad-txns-null-data-typed")):
            assert_equal(n0.submitblock(self.block_with_coinbase([(0, script)])), reason)

        self.log.info("decodescript")
        for address, kind in ((s, "scripthash"), (a, "assetauth")):
            d = n0.decodescript(bytes_to_hex_str(asset_script(self.base(address), update_data(METADATA, "ACME", 0, "r", meta=txid_field()))))
            assert_equal(d["asset_script_type"], kind)
            assert_equal(d["asset"]["operation"], "metadata")
            assert_equal(d["addresses"], [address])

    def test_raw(self):
        n0, n1, n2 = self.nodes
        self.log.info("createrawtransaction: version 2 issues and updates")

        def send(outputs, tokens, burn, amount):
            c = self.coin()
            outs = [(n0.getnewaddress(), c["amount"] - amount - Decimal("0.1")), (self.burn_addresses[burn], amount)] + outputs
            raw = n0.createrawtransaction([{"txid": u["txid"], "vout": u["vout"]} for u in [c] + tokens], dict(outs))
            signed = n0.signrawtransaction(raw)
            assert signed["complete"], signed
            n0.sendrawtransaction(signed["hex"])
            sync_mempools(self.live)
            self.mine()
        to = n0.getnewaddress()
        send([(to, {"issue": {"asset_name": "RAWTWO", "asset_quantity": 100, "units": 0, "reissuable": 1, "has_ipfs": 1, "ipfs_hash": CID0,
                              "permanent_ipfs_hash": CID0B, "options": {"metadata_mutable": True, "remintable": True}}})], [], "issue_asset", 500)
        self.check("RAWTWO", version=2, issue_version=2, ipfs_hash=CID0, permanent_ipfs_hash=CID0B, remintable=True)
        s = self.multisig()
        send([(s, {"update": {"asset_name": "RAWTWO", "operation": "reissue", "asset_quantity": 5, "owner_change_address": n0.getnewaddress()}})],
             [self.token("RAWTWO!")], "reissue_or_remint_asset", 100)
        assert_equal(self.balance(s, "RAWTWO"), 5)
        send([(n0.getnewaddress(), {"update": {"asset_name": "RAWTWO", "operation": "metadata", "ipfs_hash": CID0B, "options": {"remintable": False}}})],
             [self.token("RAWTWO!")], "reissue_or_remint_asset", 1)
        self.check("RAWTWO", ipfs_hash=CID0B, remintable=False, metadata_mutable=True, amount=Decimal(105))
        for data, error in (({"operation": "remint", "asset_quantity": 1}, "bad-asset-v2-not-remintable"),
                            ({"operation": "metadata"}, "bad-asset-v2-no-change"), ({"operation": "other"}, "operation must be"),
                            ({"operation": "metadata", "toll": 1}, "unknown key")):
            data["asset_name"] = "RAWTWO"
            assert_raises_rpc_error(-8, error, n0.createrawtransaction, [], {to: {"update": data}})
        assert_raises_rpc_error(-8, "bad-asset-v2", n0.createrawtransaction, [], {to: {"issue": {
            "asset_name": "RAWTHREE", "asset_quantity": 1.5, "units": 0, "reissuable": 1, "has_ipfs": 0, "options": {"version": 2}}}})
        send([(to, {"issue_unique": {"root_name": "RAWTWO", "asset_tags": ["A", "B"], "ipfs_hashes": [CID0, CID0B], "permanent_ipfs_hashes": [CID0, ""],
                                     "options": {"metadata_mutable": True}}})], [self.token("RAWTWO!")], "issue_unique_asset", 10)
        self.check("RAWTWO#A", issue_version=2, permanent_ipfs_hash=CID0, metadata_mutable=True)
        self.check("RAWTWO#B", issue_version=2, permanent_ipfs_hash=None, ipfs_hash=CID0B)
        assert_equal(self.digest(n1), self.digest())

    def claim(self, name, pool):
        """A pool's block that claims one asset. Returns what its coinbase pays"""
        n0 = self.nodes[0]
        claims = [c for c in n0.getblocktemplate()["mineable"]["claims"] if c["asset"] == name]
        assert_equal(len(claims), 1)
        assert_equal(n0.getblocktemplate()["mineable"]["bases"], ["pubkeyhash", "scripthash", "assetauth"])
        assert_equal(n0.submitblock(pool_block(n0, claims, pool)), None)
        sync_blocks(self.live)
        return [(v["scriptPubKey"]["addresses"][0], v["scriptPubKey"]["asset"]["amount"])
                for v in n0.getblock(n0.getbestblockhash(), 2)["tx"][0]["vout"] if "asset" in v["scriptPubKey"]]

    def test_mineable(self):
        n0, n1, n2 = self.nodes
        self.log.info("Mineable: fund token at a token-controlled address, behind a script, and after a metadata update of the root")
        assert_equal(n0.getassetdata("ACME2")["version"], 1)
        # 10 of 1000 units are already claimed by the node's own blocks
        n0.issue("FUND", 1000, "", "", 0, True, False, "", "", {"metadata_mutable": True})
        n0.issue("FUNDKEY", 1000)
        self.mine()
        n0.issuemineable("FUND", 100000, 100, 1, 0, 10)
        self.mine()
        key_address = n0.getmineableinfo("&FUND")["fund_address"]
        tca = self.tca(["FUNDKEY!"])
        n0.transfer("FUND!", 1, tca)
        self.mine()  # this block still pays the address before it
        assert_equal(n0.getmineableinfo("&FUND")["fund_address"], tca)
        pool_s, pool_a, pool_k = self.multisig(), self.tca(["ACME2!"]), n0.getnewaddress()
        for pool in (pool_s, pool_a, pool_k):
            paid = self.claim("&FUND", pool)
            assert_equal(sorted(paid), sorted([(pool, 90), (tca, 10)]))
        # The node's own miner, paying a token-controlled address
        n0.generatetoaddress(1, pool_a)
        assert (tca, Decimal(10)) in [(v["scriptPubKey"]["addresses"][0], v["scriptPubKey"]["asset"]["amount"])
                                        for v in n0.getblock(n0.getbestblockhash(), 2)["tx"][0]["vout"] if v["scriptPubKey"].get("asset", {}).get("name") == "&FUND"]
        sync_blocks(self.live)
        assert_equal(self.line("M|&FUND|")[0].split("|")[-1], bytes_to_hex_str(self.base(tca)))

        self.log.info("Out of the token-controlled address to P2SH")
        treasury = self.multisig()
        n0.sendtoaddress(tca, 5)
        self.mine()
        n0.spendassetauth(tca, {treasury: {"transfer": {"FUND!": 1}}})
        block = self.mine()[0]
        # the block that moves it pays the holder before
        assert any(v["scriptPubKey"].get("addresses") == [tca] and v["scriptPubKey"].get("asset", {}).get("name") == "&FUND"
                   for v in n0.getblock(block, 2)["tx"][0]["vout"])
        paid = self.claim("&FUND", pool_s)
        assert_equal(sorted(paid), sorted([(pool_s, 90), (treasury, 10)]))

        self.log.info("A metadata update of the root moves the token, and the fund share with it")
        change = n0.getnewaddress()
        n0.updatemetadata("FUND", change, CID0)
        self.mine()
        assert_equal(n0.getmineableinfo("&FUND")["fund_address"], change)
        self.check("FUND", ipfs_hash=CID0)
        # the mineable asset's own record is fixed (C-10)
        assert_raises_rpc_error(None, "", n0.updatemetadata, "&FUND", "", CID0B)
        self.check("&FUND", metadata_mutable=False, remintable=False)
        paid = self.claim("&FUND", pool_a)
        assert_equal(sorted(paid), sorted([(pool_a, 90), (change, 10)]))
        assert key_address != change

        self.log.info("Claimed units: mature, then out of script and token-controlled address")
        self.mine(101)
        assert self.balance(tca, "&FUND") >= 40
        assert self.balance(pool_a, "&FUND") >= 180
        to = n0.getnewaddress()
        n0.sendtoaddress(tca, 5)
        self.mine()
        n0.spendassetauth(tca, {to: {"transfer": {"&FUND": 40}}})
        n0.transferfromaddress("&FUND", pool_s, 100, to)
        self.mine()
        assert_equal(self.balance(to, "&FUND"), 140)
        # An update of &FUND is refused in a block as well
        bad = self.update_tx(update_data(METADATA, "&FUND", 0, "r", meta=txid_field()), "FUND!", METADATA)
        self.refused(bad, "bad-asset-v2-name")

    def test_tca_burn(self):
        n0, n1, n2 = self.nodes
        self.log.info("Burn from a token-controlled address, remint with the owner token at a token-controlled address")
        n0.issue("CYCLE", 1000, "", "", 0, True, False, "", "", {"remintable": True, "metadata_mutable": True})
        self.mine()
        units, tokens = self.tca(["FUNDKEY!"]), self.tca(["FUNDKEY!", "TOK!"])
        n0.transfer("CYCLE", 300, units)
        n0.transfer("CYCLE!", 1, tokens)
        n0.sendtoaddress(units, 10)
        self.mine()
        n0.spendassetauth(units, {self.burn_mint: {"transfer": {"CYCLE": 120}}})
        self.mine()
        self.counters("CYCLE", 1000, 120, 120)
        assert_equal(self.balance(units, "CYCLE"), 180)
        # the wallet alone has no CYCLE!
        assert_raises_rpc_error(None, "", n0.remint, "CYCLE", 20, n0.getnewaddress())

        raw = preimage(1, ["FUNDKEY!", "TOK!"])
        owner = self.tca_output(tokens, "CYCLE!")
        for to, amount in ((n0.getnewaddress(), 20), (units, 30), (self.multisig(), 50)):
            owner = self.tca_output(tokens, "CYCLE!")
            key, coin = self.token("FUNDKEY!"), self.coin()
            outs = {n0.getnewaddress(): coin["amount"] - Decimal("0.3"), self.burn_addresses["reissue_or_remint_asset"]: Decimal("0.1"),
                    n0.getnewaddress(): {"transfer": {"FUNDKEY!": 1}},
                    to: {"update": {"asset_name": "CYCLE", "operation": "remint", "asset_quantity": amount, "owner_change_address": tokens}}}
            hextx = n0.createrawtransaction([{"txid": u["txid"], "vout": u["vout"]} for u in (owner, key, coin)], outs)
            # without the key it isn't authorised
            before = self.balance(to, "CYCLE")
            n0.sendrawtransaction(self.sign_tca(hextx, [owner], raw))
            sync_mempools(self.live)
            self.mine()
            assert_equal(self.balance(to, "CYCLE") - before, amount)
        self.counters("CYCLE", 1000, 120, 20)
        owner = self.tca_output(tokens, "CYCLE!")
        coin = self.coin()
        hextx = n0.createrawtransaction([{"txid": u["txid"], "vout": u["vout"]} for u in (owner, coin)], {
            n0.getnewaddress(): coin["amount"] - Decimal("0.3"), self.burn_addresses["reissue_or_remint_asset"]: Decimal("0.1"),
            n0.getnewaddress(): {"update": {"asset_name": "CYCLE", "operation": "remint", "asset_quantity": 1, "owner_change_address": tokens}}})
        self.refused(self.sign_tca(hextx, [owner], raw), "bad-txns-assetauth-insufficient-owner-movement")
        # what is left of the 120 can be reminted, not more; a legacy reissue isn't for a version 2 record
        assert_raises_rpc_error(-8, "bad-asset-v2-remint-amount", n0.createrawtransaction, [], {
            n0.getnewaddress(): {"update": {"asset_name": "CYCLE", "operation": "remint", "asset_quantity": 21}}})
        # operations of the wallet with a token at a token-controlled address use the form the record needs
        n0.sendtoaddress(tokens, 300)
        self.mine()
        n0.walletassetauthop(tokens, "reissue", {"asset_name": "CYCLE", "qty": 10, "to_address": units})
        self.mine()
        assert_equal(self.data("CYCLE")["amount"], 1010)
        n0.walletassetauthop(tokens, "update", {"asset_name": "CYCLE", "operation": "remint", "asset_quantity": 5, "to_address": units})
        self.mine()
        self.counters("CYCLE", 1010, 120, 15)
        n0.walletassetauthop(tokens, "update", {"asset_name": "CYCLE", "operation": "metadata", "ipfs_hash": CID0, "to_address": units})
        n0.walletassetauthop(tokens, "issueunique", {"root_name": "CYCLE", "asset_tags": ["V2"], "to_address": units, "options": {"metadata_mutable": True}})
        self.mine()
        self.check("CYCLE", ipfs_hash=CID0)
        self.check("CYCLE#V2", issue_version=2, metadata_mutable=True)
        assert_equal(self.balance(tokens, "CYCLE!"), 1)
        # burned units can't be burned again: the holder has no key
        assert_raises_rpc_error(None, "", n0.transferfromaddress, "CYCLE", self.burn_mint, 1, n0.getnewaddress())

    def test_nft_keys(self):
        n0, n1, n2 = self.nodes
        self.log.info("Token-controlled addresses that open with a unique whose metadata changes")
        n0.issueunique("ACME", ["KEY1"], [CID0], "", "", None, {"metadata_mutable": True})
        self.mine()
        tca = self.tca(["ACME#KEY1"])
        n0.sendtoaddress(tca, 20)
        n0.transfer("TOK", 50, tca)
        self.mine()
        n0.updatemetadata("ACME#KEY1", "", CID0B)
        self.mine()
        self.check("ACME#KEY1", ipfs_hash=CID0B)
        n0.spendassetauth(tca, {n0.getnewaddress(): {"transfer": {"TOK": 5}}})
        self.mine()
        assert_equal(self.balance(tca, "TOK"), 45)
        # the update and the spend in one transaction: an update can't have P2AH inputs missing their key
        coin, root = self.coin(), self.token("ACME!")
        u = self.tca_output(tca)
        raw = preimage(1, ["ACME#KEY1"])
        hextx = n0.createrawtransaction([{"txid": x["txid"], "vout": x["vout"]} for x in (u, coin, root)], {
            n0.getnewaddress(): coin["amount"] + u["amount"] - Decimal("1.2"), self.burn_addresses["reissue_or_remint_asset"]: 1,
            n0.getnewaddress(): {"update": {"asset_name": "ACME#KEY1", "operation": "metadata", "ipfs_hash": CID0}}})
        self.refused(self.sign_tca(hextx, [u], raw), "bad-txns-assetauth-insufficient-owner-movement")
        # with the key next to it, both happen
        key = self.token("ACME#KEY1")
        hextx = n0.createrawtransaction([{"txid": x["txid"], "vout": x["vout"]} for x in (u, coin, root, key)], {
            n0.getnewaddress(): coin["amount"] + u["amount"] - Decimal("1.2"), self.burn_addresses["reissue_or_remint_asset"]: 1,
            n0.getnewaddress(): {"transfer": {"ACME#KEY1": 1}},
            n0.getnewaddress(): {"update": {"asset_name": "ACME#KEY1", "operation": "metadata", "ipfs_hash": CID0}}})
        n0.sendrawtransaction(self.sign_tca(hextx, [u], raw))
        self.mine()
        self.check("ACME#KEY1", ipfs_hash=CID0)
        assert_equal(n0.listassetauthutxos(tca)[0]["asset"]["name"], "TOK")
        # the key itself behind a token-controlled address, updated there, chained
        outer = self.tca(["ACME!"])
        n0.transfer("ACME#KEY1", 1, outer)
        n0.sendtoaddress(outer, 5)
        self.mine()
        n0.updatemetadata("ACME#KEY1", "", CID0B)
        self.mine()
        n0.spendassetauth(tca, {n0.getnewaddress(): {"transfer": {"TOK": 5}}}, "", "", {"fee_from": "wallet"})
        self.mine()
        assert_equal(self.balance(tca, "TOK"), 40)
        assert_equal(self.balance(outer, "ACME#KEY1"), 1)

    def test_restricted(self):
        n0, n1, n2 = self.nodes
        self.log.info("Restricted assets on token-controlled addresses and scripts: tags, freezes, version 2 issue, long verifiers")
        tca, script, key = self.tca(["TOK!"]), self.multisig(), n0.getnewaddress()
        untagged = self.tca(["ACME2!"])
        for address in (tca, script, key, self.burn_mint):
            n0.addtagtoaddress("#KYC", address)
        self.mine()
        n0.issuerestrictedasset("$SEC", 10000, "#KYC", key, "", 0, True, False, "", "", {"remintable": True, "metadata_mutable": True})
        self.mine()
        self.check("$SEC", issue_version=2)
        n0.transfer("$SEC", 100, tca)
        n0.transfer("$SEC", 100, script)
        self.mine()
        assert_equal((self.balance(tca, "$SEC"), self.balance(script, "$SEC")), (100, 100))
        assert_raises_rpc_error(-8, None, n0.transfer, "$SEC", 1, untagged)
        n0.sendtoaddress(tca, 20)
        self.mine()

        self.log.info("Freeze a token-controlled address, unfreeze it; the script and the key hash of the same bytes are others")
        n0.freezeaddress("$SEC", tca)
        self.mine()
        spend = {script: {"transfer": {"$SEC": 5}}}
        assert_raises_rpc_error(-4, "rejected", n0.spendassetauth, tca, spend)
        assert_equal(len(self.line("F|$SEC|")), 1)
        n0.transferfromaddress("$SEC", script, 10, key)
        self.mine()
        n0.unfreezeaddress("$SEC", tca)
        n0.freezeaddress("$SEC", script)
        self.mine()
        n0.spendassetauth(tca, {key: {"transfer": {"$SEC": 5}}})
        self.mine()
        assert_raises_rpc_error(None, "", n0.transferfromaddress, "$SEC", script, 10, key)
        n0.unfreezeaddress("$SEC", script)
        n0.freezerestrictedasset("$SEC")
        self.mine()
        assert_raises_rpc_error(-4, "rejected", n0.spendassetauth, tca, {key: {"transfer": {"$SEC": 5}}})
        n0.unfreezerestrictedasset("$SEC")
        self.mine()

        self.log.info("Burn from the token-controlled address and remint to it (R-5)")
        n0.spendassetauth(tca, {self.burn_mint: {"transfer": {"$SEC": 15}}})
        self.mine()
        self.counters("$SEC", 10000, 15, 15)
        assert_raises_rpc_error(None, "", n0.remint, "$SEC", 5, untagged)
        n0.remint("$SEC", 5, tca)
        self.mine()
        self.counters("$SEC", 10000, 15, 10)

        self.log.info("Tags come off; several changes in a block")
        n0.removetagfromaddress("#KYC", tca)
        self.mine()
        assert_raises_rpc_error(-8, None, n0.transfer, "$SEC", 1, tca)
        n0.addtagtoaddress("#KYC", tca)
        self.mine()
        assert_equal(len([x for x in self.line("T|#KYC|") if x.endswith(bytes_to_hex_str(self.base(tca)))]), 1)

        self.log.info("Verifiers of 75 to 80 characters (V-1)")
        n0.issuequalifierasset("#AML", 1)
        self.mine()
        for length in (74, 75, 76, 79, 80):
            # the same condition, again and again
            text = "KYC" if length % 2 else "KYC&!AML"
            while len(text) + 4 <= length:
                text += "&KYC"
            if len(text) < length:
                text = "(" + text + ")"
            assert_equal(len(text), length)
            n0.reissuerestrictedasset("$SEC", 1, key, True, text)
            sync_mempools(self.live)
            self.mine()
            assert_equal(n0.getverifierstring("$SEC"), text)
            assert_equal(self.line("V|$SEC|"), ["V|$SEC|" + text])
            n0.transferfromaddress("$SEC", key, 1, tca)
            self.mine()
        assert_equal(self.digest(n1), self.digest())

    def test_checklevel(self):
        n0, n1, n2 = self.nodes
        self.log.info("-checklevel=4 over the blocks with everything but tags (v4.8.0 can't go over a block with a tag)")
        n = n0.getblockcount() - self.activation_height - 1
        before = self.digest()
        self.restart_node(0, self.extra_args[0] + ["-checklevel=4", "-checkblocks=%d" % n])
        set_node_times([n0], self.mocktime)
        assert_equal(self.digest(), before)
        connect_nodes_bi(self.nodes, 0, 1)
        sync_blocks(self.live)

    def test_peers(self):
        n0, n1, n2 = self.nodes
        self.log.info("Peers below protocol 70031 are refused (A-8)")
        for version, kept in ((70030, False), (70031, True)):
            msg = MsgVersion()
            msg.nVersion = version
            payload = msg.serialize()
            sock = socket.create_connection(("127.0.0.1", p2p_port(0)), timeout=20)
            sock.sendall(b"CROW" + b"version".ljust(12, b"\x00") + struct.pack("<i", len(payload)) +
                         hashlib.sha256(hashlib.sha256(payload).digest()).digest()[:4] + payload)
            received = b""
            try:
                while b"verack" not in received:
                    data = sock.recv(4096)
                    if not data:
                        break
                    received += data
            except ConnectionResetError:
                pass
            assert_equal((version, b"verack" in received), (version, kept))
            sock.close()

    def test_everything(self):
        n0, n1, n2 = self.nodes
        self.log.info("Every kind of change within 60 blocks")
        start = n0.getblockcount()
        tca, script = self.tca(["TOK!"]), self.multisig()
        n0.issue("LASTONE", 1000, tca, "", 0, True, True, CID0, CID0B, {"metadata_mutable": True, "remintable": True})  # Q
        n0.issue("LASTTWO", 1000, "", "", 0, True, False, "", "", {"metadata_mutable": True, "remintable": True})
        n0.reissue("UNITS", 5, script, "", True, 2)  # legacy r
        self.mine()
        n0.reissue("LASTTWO", 5, script, "", True, -1, "", CID0)  # R op 1, a permanent hash
        n0.updatemetadata("SEC", "", "", CID0)  # first R of a v1 asset, op 2
        n0.transfer("LASTTWO", 100, self.burn_mint)
        self.mine()
        n0.remint("LASTTWO", 40, tca, "", False)  # op 3, a flag cleared
        n0.issuemineable("LASTTWO", 10000, 100, 1, 0, 25)  # registration
        self.mine()
        for _ in range(13):
            assert_equal(self.submit([]), None)  # nobody claims
        info = n0.getmineableinfo("&LASTTWO")
        assert info["backlog"] > 10
        self.mine()  # a claim of part of it
        assert_equal(n0.getmineableinfo("&LASTTWO")["payouts_claimed"], 10)
        n0.transfer("LASTTWO!", 1, tca)  # fund token move
        n0.transfer("TOK", 10, tca)
        n0.sendtoaddress(tca, 30)
        self.mine()
        other = self.tca(["LASTTWO!"])
        n0.sendtoaddress(other, 10)
        n0.transfer("TOK", 7, other)
        for address in (tca, script, other):  # a tag, or its removal, of each type
            try:
                n0.addtagtoaddress("#KYC", address)
            except Exception:
                n0.removetagfromaddress("#KYC", address)
        self.mine()
        n0.freezeaddress("$SEC", tca)
        n0.freezeaddress("$SEC", script)
        n0.freezerestrictedasset("$SEC")
        self.mine()
        n0.unfreezerestrictedasset("$SEC")
        n0.unfreezeaddress("$SEC", tca)
        self.mine()
        to = n0.getnewaddress()
        n0.spendassetauth(other, {to: {"transfer": {"TOK": 3}}})  # chained: LASTTWO! is at a token-controlled address
        self.mine()
        n0.spendassetauth(tca, {to: {"transfer": {"LASTTWO!": 1}}})
        self.mine()
        assert_equal(n0.getmineableinfo("&LASTTWO")["fund_address"], to)
        assert_equal(self.balance(to, "TOK"), 3)
        self.mine(2)
        assert n0.getblockcount() - start < 55
        assert_equal(self.digest(n1), self.digest())

    def test_restart(self):
        n0, n1, n2 = self.nodes
        tip = n0.getbestblockhash()
        final = self.digest()
        for args, what in (([], "restart"), (["-checklevel=3", "-checkblocks=0"], "checklevel 3, all blocks"),
                           (["-reindex-chainstate"], "reindex-chainstate"), (["-reindex"], "reindex")):
            self.log.info(what)
            self.restart_node(0, self.extra_args[0] + args + ["-mocktime=%d" % self.mocktime])
            set_node_times([n0], self.mocktime)
            wait_until(lambda: n0.getbestblockhash() == tip, err_msg="no such block", timeout=240)
            assert_equal(self.digest(), final)
            # what is on disk is enough to go back: all the way below activation
            n0.invalidateblock(n0.getblockhash(self.activation_height - 1))
            assert_equal(self.digest(), self.digest_before)
            n0.clearmempool()
            n0.reconsiderblock(n1.getblockhash(self.activation_height - 1))
            wait_until(lambda: n0.getbestblockhash() == tip, err_msg="no such block", timeout=240)
            n0.clearmempool()
            assert_equal(self.digest(), final)
        self.restart_node(0, self.extra_args[0])
        set_node_times([n0], self.mocktime)
        assert_equal(self.digest(), final)

    def test_crash(self):
        n0, n1, n2 = self.nodes
        self.log.info("A node that stops in the middle of a flush comes back to the same state")
        final, tip = self.digest(), n0.getbestblockhash()
        fork_height = n0.getblockcount() - 25
        fork = n0.getblockhash(fork_height)
        mocktime = "-mocktime=%d" % self.mocktime
        crashes, tries, places = 0, 0, set()
        while len(places) < 3 and tries < 25:
            tries += 1
            self.stop_node(1)
            try:
                self.start_node(1, self.extra_args[1] + [mocktime, "-dbcrashratio=12", "-assetcrashratio=12", "-dbbatchsize=1000"])
                for _ in range(40):
                    # each digest flushes
                    n1.invalidateblock(fork)
                    self.digest(n1)
                    n1.reconsiderblock(fork)
                    self.digest(n1)
                    n1.clearmempool()
            except (AssertionError, OSError, http.client.HTTPException, JSONRPCException) as e:
                # (it may also end while it starts). A wrong state isn't among these: the comparisons are below
                self.log.debug("node1: %r", e)
                self.wait_for_node_exit(1, timeout=30)
                n1.running = False
                n1.process = None
                crashes += 1
            else:
                continue
            with open(os.path.join(self.options.tmpdir, "node1", "regtest", "debug.log"), encoding="utf8", errors="replace") as log:
                places.add([x for x in log if "Simulating a crash" in x][-1].split(" ", 2)[-1].split("Simulating")[-1].strip())
            # without the option it repairs itself: replay, or a rebuild of the chain state
            self.start_node(1, self.extra_args[1] + [mocktime])
            # (v4.8.0's ActivateBestChain isn't for two threads: not before the rebuild is through)
            wait_until(lambda: n1.getblockcount() >= fork_height - 1, err_msg="rebuild", timeout=240)
            n1.reconsiderblock(fork)
            wait_until(lambda: n1.getbestblockhash() == tip, err_msg="tip after a crash", timeout=240)
            assert_equal(self.digest(n1), final)
            # and what is on disk undoes as before
            n1.invalidateblock(fork)
            n0_digest = self.fork_digest
            assert_equal(self.digest(n1), n0_digest)
            n1.reconsiderblock(fork)
            assert_equal(self.digest(n1), final)
            n1.clearmempool()
        self.log.info("%d crashes: %s", crashes, sorted(places))
        assert_equal(len(places), 3)
        self.restart_node(1, self.extra_args[1] + [mocktime])
        assert_equal(self.digest(n1), final)

    def test_late_upgrade(self):
        n0, n1, n2 = self.nodes
        self.log.info("A node that is upgraded after the activation needs -reindex-chainstate, or -reindex")
        final, tip = self.digest(), n0.getbestblockhash()
        assert_equal(n2.getblockcount(), self.activation_height - 1)
        # blocks that are valid for both, connected by the one that doesn't know the rules
        for node in (n0, n1):
            disconnect_nodes(node, 2)
        n2.generate(3)
        self.stop_node(2)
        n2.args[0] = n0.args[0]
        self.assert_start_raises_init_error(2, self.extra_args[0], "You need to rebuild the database using -reindex")
        # If it marked the first block with assets_v2 invalid (it usually does), the mark stays with -reindex-chainstate and
        # the message names -reindex; else -reindex-chainstate is enough
        with open(os.path.join(self.options.tmpdir, "node2", "regtest", "debug.log"), encoding="utf8", errors="replace") as log:
            refused = [x for x in log if "connected by a version without it" in x][-1]
        option = "-reindex" if "and it refused others" in refused else "-reindex-chainstate"
        assert refused.rstrip().rstrip(".").endswith("using " + option), refused
        self.log.info("... with %s" % option)
        self.start_node(2, self.extra_args[0] + [option, "-mocktime=%d" % self.mocktime])
        set_node_times([n2], self.mocktime)
        wait_until(lambda: n2.getblockcount() == self.activation_height + 2, err_msg=option, timeout=240)
        connect_nodes_bi(self.nodes, 0, 2)
        wait_until(lambda: n2.getbestblockhash() == tip, err_msg="sync", timeout=240)
        assert_equal(self.digest(n2), final)
        self.stop_node(2)
        self.start_node(2, self.extra_args[0] + ["-mocktime=%d" % self.mocktime])
        assert_equal(self.digest(n2), final)

    def add_options(self, parser):
        super().add_options(parser)
        parser.add_option("--crash", dest="crash", default=False, action="store_true",
                          help="after the shared part: crashes during a flush and a late upgrade, instead of reorganisations and restarts")

    def run_test(self):
        self.used = set()
        self.live = self.nodes
        self.test_before()
        self.test_boundary()
        self.test_forms()
        self.test_raw()
        self.test_mineable()
        self.test_tca_burn()
        self.test_nft_keys()
        self.test_checklevel()
        self.test_restricted()
        self.test_peers()
        self.test_everything()
        if not self.options.crash:
            self.test_reorg()
            self.test_restart()
            return
        # (a run of its own, to stay within the runner's 20 minutes)
        fork = self.nodes[0].getblockhash(self.nodes[0].getblockcount() - 25)
        self.nodes[0].invalidateblock(fork)
        self.fork_digest = self.digest()
        self.nodes[0].reconsiderblock(fork)
        self.nodes[0].clearmempool()
        self.test_crash()
        self.test_late_upgrade()


if __name__ == '__main__':
    AssetsV2Test().main()
