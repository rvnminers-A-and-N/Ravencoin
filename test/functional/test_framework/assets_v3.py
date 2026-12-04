#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Helpers of the assets_v3 functional tests (docs/proposals/assets-v3.md)."""

from decimal import Decimal

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTransaction, from_hex
from test_framework.util import assert_equal, bytes_to_hex_str, hex_str_to_bytes, sync_blocks, sync_mempools

COIN = 100000000
WINDOW = 144
NEVER = 4102444800
INDEXES = ["-assetindex", "-addressindex", "-spentindex", "-timestampindex", "-txindex", "-fallbackfee=0.0001"]
# A CIDv1 (raw codec, sha2-256) of 32 bytes 0x11, as RPCs write it
CIDV1 = "bafkreiarceirceirceirceirceirceirceirceirceirceirceirceirce"
CIDV1_DAG = "bafybeibceirceirceirceirceirceirceirceirceirceirceirceircei"


def push(data):
    return bytes([len(data)]) + data if len(data) < 76 else b"\x4c" + bytes([len(data)]) + data


def name_bytes(s):
    return bytes([len(s)]) + s.encode()


def i64(n):
    return (n & 0xFFFFFFFFFFFFFFFF).to_bytes(8, "little")


def u32(n):
    return n.to_bytes(4, "little")


def issue_data(name, amount, units, flags, extra=b"", toll=None):
    """Q data (version 2, or 3 with a toll section); extra: what follows the hashes (the expiry of EX-1)"""
    version = 3 if toll is not None else 2
    return b"Q" + bytes([version, flags]) + name_bytes(name) + i64(amount) + bytes([units]) + extra + (toll or b"")


def toll_section(amount, holder, flags=3, bps=None):
    return i64(amount) + bytes([len(holder)]) + holder + bytes([flags]) + (bps.to_bytes(2, "little") if bps is not None else b"")


def transfer_data(name, amount, not_before=None, message=b""):
    return b"t" + name_bytes(name) + i64(amount) + message + (b"NB" + u32(not_before) if not_before else b"")


def asset_script(base, data):
    return base + b"\xc0" + push(b"rvn" + data) + b"\x75"


def amount(v):
    return int(Decimal(str(v)) * COIN)


class V3Helpers:
    """Mixed into the test classes; self.nodes[0] is the miner"""

    def status(self, name="assets_v3", node=None):
        return (node or self.nodes[0]).getblockchaininfo()["bip9_softforks"][name]["status"]

    def mine(self, n=1, nodes=None):
        sync_mempools(nodes or self.nodes)
        hashes = self.nodes[0].generate(n)
        sync_blocks(nodes or self.nodes)
        return hashes

    def script(self, address, node=None):
        return hex_str_to_bytes((node or self.nodes[0]).validateaddress(address)["scriptPubKey"])

    def asset_utxos(self, address, name, node=None):
        node = node or self.nodes[0]
        return node.getaddressutxos({"addresses": [address], "assetName": name})

    def coin_utxo(self, address, node=None):
        node = node or self.nodes[0]
        utxos = [u for u in node.listunspent(1, 9999999, [address]) if u["spendable"]]
        assert utxos, "no coin at " + address
        return max(utxos, key=lambda u: u["amount"])

    def raw(self, inputs, outputs, node=None):
        """createrawtransaction + signrawtransaction; inputs: list of {"txid", "vout"}"""
        node = node or self.nodes[0]
        unsigned = node.createrawtransaction(inputs, outputs)
        signed = node.signrawtransaction(unsigned)
        assert signed["complete"], signed
        return signed["hex"]

    def raw_with_outputs(self, inputs, vouts, node=None):
        """A transaction with given (value, script bytes) outputs, signed by the wallet"""
        node = node or self.nodes[0]
        tx = CTransaction()
        from test_framework.mininode import COutPoint, CTxIn
        from test_framework.messages import CTxOut
        for u in inputs:
            tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        for value, script in vouts:
            tx.vout.append(CTxOut(value, script))
        signed = node.signrawtransaction(bytes_to_hex_str(tx.serialize()))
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
        return node.submitblock(bytes_to_hex_str(block.serialize(True)))

    def refused(self, hextx, reason, block_reason=None, node=None):
        """Refused by the mempool with reason, and by blocks with block_reason (default: the same)"""
        node = node or self.nodes[0]
        try:
            node.sendrawtransaction(hextx)
            raise AssertionError("accepted, expected " + reason)
        except Exception as e:
            assert reason in str(e), "%s not in %s" % (reason, e)
        tip = node.getbestblockhash()
        assert_equal(self.submit([hextx], node), block_reason or reason)
        assert_equal(node.getbestblockhash(), tip)

    def digests_agree(self, nodes=None):
        nodes = nodes or self.nodes
        sync_blocks(nodes)
        digests = [n.getassetstatedigest()["digest"] for n in nodes]
        assert all(d == digests[0] for d in digests), digests
        return digests[0]

    def tx_pays(self, txid, address, node=None):
        node = node or self.nodes[0]
        tx = node.getrawtransaction(txid, True)
        return sum(amount(o["value"]) for o in tx["vout"] if address in o["scriptPubKey"].get("addresses", []))
