#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Mineable assets: the registration payload, the coinbase outputs and the burn address derivation, written
from docs/proposals/mineable-assets-format.md and independent of the C++ code. Used by the functional test and
by contrib/testgen/gen_mineable_vectors.py."""

import hashlib
import struct

MAGIC = b"MNBL"
VERSION = 1
COIN = 100000000
B58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"


def b58decode(text, size=None):
    n = 0
    for c in text:
        n = n * 58 + B58.index(c)
    raw = n.to_bytes((n.bit_length() + 7) // 8, "big")
    raw = b"\x00" * (len(text) - len(text.lstrip("1"))) + raw
    return raw if size is None else raw.rjust(size, b"\x00")


def b58encode(raw):
    n = int.from_bytes(raw, "big")
    text = ""
    while n:
        n, r = divmod(n, 58)
        text = B58[r] + text
    return "1" * (len(raw) - len(raw.lstrip(b"\x00"))) + text


def burn_address(text):
    """The text padded with X to 34 characters, its first 21 bytes kept, the checksum recomputed"""
    body = b58decode(text.ljust(34, "X"), 25)[:21]
    return b58encode(body + hashlib.sha256(hashlib.sha256(body).digest()).digest()[:4])


def hash_field(text):
    """An IPFS CIDv0 (Qm...) or a txid in hex, as the 34 bytes in the payload"""
    if len(text) == 46:
        raw = b58decode(text)
        assert len(raw) == 34 and raw[:2] == b"\x12\x20"
        return raw
    raw = bytes.fromhex(text)
    assert len(raw) == 32
    return b"\x54\x20" + raw


def payload(name, total, per_block, nth_block, units=0, fund_amount=0, ipfs_hash=""):
    """Amounts in base units"""
    name = name.encode("ascii")
    return (MAGIC + struct.pack("<BBQQQHBB", VERSION, 1 if ipfs_hash else 0, total, per_block, fund_amount,
                                nth_block, units, len(name)) + name + (hash_field(ipfs_hash) if ipfs_hash else b""))


def push(data):
    if len(data) < 0x4c:
        return bytes([len(data)]) + data
    assert len(data) <= 0xff
    return b"\x4c" + bytes([len(data)]) + data


def registration_script(*args, **kwargs):
    return b"\x6a" + push(payload(*args, **kwargs))


def p2pkh(key_hash):
    return b"\x76\xa9\x14" + key_hash + b"\x88\xac"


def transfer_suffix(name, amount, marker=b"rvnt"):
    """What follows a P2PKH script to make it carry amount base units of an asset (Evrmore's marker is evrt)"""
    name = name.encode("ascii")
    return b"\xc0" + push(marker + bytes([len(name)]) + name + struct.pack("<q", amount)) + b"\x75"


def pool_block(node, claims, pool_address):
    """A block the way a pool makes it: from getblocktemplate, with its own coinbase and no transactions. Returns hex."""
    from .blocktools import create_block, create_coinbase
    from .messages import CTxOut

    tmpl = node.getblocktemplate()
    pool_script = node.validateaddress(pool_address)["scriptPubKey"]
    coinbase = create_coinbase(tmpl["height"])
    subsidy = tmpl["coinbasevalue"] - sum(t["fee"] for t in tmpl["transactions"])
    coinbase.vout = [CTxOut(subsidy, bytes.fromhex(pool_script))]
    for claim in claims:
        coinbase.vout.append(CTxOut(0, bytes.fromhex(pool_script + claim["miner_script_suffix"])))
        if claim["fund_amount"] > 0:
            coinbase.vout.append(CTxOut(0, bytes.fromhex(claim["fund_script"])))
    coinbase.rehash()
    block = create_block(int(tmpl["previousblockhash"], 16), coinbase, tmpl["curtime"])
    block.nVersion = tmpl["version"]
    block.nBits = int(tmpl["bits"], 16)
    block.hashMerkleRoot = block.calc_merkle_root()
    block.solve()
    return block.serialize().hex()
