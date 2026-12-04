#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Version 2 asset records of assets_v2: metadata, permanent hash, flags, burn and remint.
docs/proposals/assets-v2-metadata.md

Nodes:
  node0  wallet, all indexes
  node1  second node, standard transactions only
  node2  assets_v2 never starts: the rules before it

Set RVN_OLD_RAVEND to a v4.8.0 ravend to use it as node2 instead.
"""

import copy
import os
import shutil
import time
from decimal import Decimal

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTransaction, CTxOut, from_hex, to_hex
from test_framework.mininode import COutPoint, CTxIn
from test_framework.script import CScript
from test_framework.test_framework import RavenTestFramework
from test_framework.util import (assert_equal, assert_raises_rpc_error, bytes_to_hex_str, connect_nodes_bi, disconnect_nodes,
                                 hex_str_to_bytes, set_node_times, sync_blocks, sync_mempools, wait_until)

NEVER = 4102444800  # Jan 1 2100
WINDOW = 144
COIN = 100000000
CID0 = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"
CID0B = "Qmd286K6pohQcTKYqnS1YhWrCiS4gz7Xi34sdwMe9USZ7u"
CID0C = "QmcvyefkqQX3PpjpY5L8B2yMd47XrVwAipr6cxUt2zvYU8"
TXID = "00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f"
CID1 = "bafkreifzjut3te2nhyekklss27nh3k72ysco7y32koao5eei66wof36n5e"
NOT_ACTIVE = "bad-txns-op-rvn-asset-not-in-right-script-location"

REISSUE, METADATA, REMINT = 1, 2, 3
BURN = {REISSUE: 100 * COIN, METADATA: COIN, REMINT: COIN // 10}


def push(data):
    return bytes([len(data)]) + data if len(data) < 76 else b"\x4c" + bytes([len(data)]) + data


def name_bytes(s):
    return bytes([len(s)]) + s.encode()


def i64(n):
    return n.to_bytes(8, "little", signed=True)


def txid_field(text=TXID):
    return b"\x54\x20" + hex_str_to_bytes(text)


def flag_bits(flags, meta=b"", perm=b""):
    """flags: string of r (reissuable), m (metadata_mutable), b (remintable)"""
    return sum({"r": 1, "m": 2, "b": 4}[c] for c in flags) | (8 if meta else 0) | (16 if perm else 0)


def issue_data(name, amount, units, flags, meta=b"", perm=b"", version=2):
    return b"Q" + bytes([version, flag_bits(flags, meta, perm)]) + name_bytes(name) + i64(amount) + bytes([units]) + meta + perm


def update_data(op, name, amount, flags, units=0xff, meta=b"", perm=b"", version=2):
    return b"R" + bytes([version, op, flag_bits(flags, meta, perm)]) + name_bytes(name) + i64(amount) + bytes([units]) + meta + perm


def asset_script(base, data):
    return base + b"\xc0" + push(b"rvn" + data) + b"\x75"


def transfer_data(name, amount):
    return b"t" + name_bytes(name) + i64(amount)


class AssetsV2MetadataTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.v2_start = int(time.time()) + 3600
        vb = "-vbparams=assets_v2:%d:999999999999" % self.v2_start
        self.old_binary = os.getenv("RVN_OLD_RAVEND")
        indexes = ["-assetindex", "-addressindex", "-spentindex", "-timestampindex", "-txindex", "-fallbackfee=0.0001"]
        self.extra_args = [
            indexes + [vb],
            indexes + [vb, "-acceptnonstdtxn=0"],
            indexes + ([] if self.old_binary else ["-vbparams=assets_v2:%d:%d" % (NEVER, NEVER + 1)]),
        ]

    def setup_nodes(self):
        self.add_nodes(self.num_nodes, self.extra_args, False, binary=[None, None, self.old_binary])
        self.start_nodes()

    # ---- helpers

    def mine(self, n=1):
        hashes = self.nodes[0].generate(n)
        sync_blocks(self.live)
        return hashes

    def status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"]

    def base(self, address=None):
        address = address or self.nodes[0].getnewaddress()
        return hex_str_to_bytes(self.nodes[0].validateaddress(address)["scriptPubKey"])

    def token(self, name):
        out = self.nodes[0].listmyassets(name, True)[name]["outpoints"][0]
        return {"txid": out["txid"], "vout": out["vout"], "amount": int(Decimal(str(out["amount"])) * COIN)}

    def coin(self, amount=1000):
        for u in self.nodes[0].listunspent():
            if u["spendable"] and u["amount"] > amount and u["txid"] not in self.used:
                self.used.add(u["txid"])
                return u
        raise AssertionError("no coin")

    def build(self, vout, assets=(), coin=None):
        """A signed transaction: one coin, the assets, change first, then vout ((value, script) pairs)"""
        n0 = self.nodes[0]
        coin = coin or self.coin()
        tx = CTransaction()
        for u in [coin] + list(assets):
            tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        spent = sum(v for v, _ in vout)
        tx.vout.append(CTxOut(int(coin["amount"] * COIN) - spent - COIN // 10, CScript(self.base())))
        for value, script in vout:
            tx.vout.append(CTxOut(value, CScript(script)))
        signed = n0.signrawtransaction(to_hex(tx))
        assert signed["complete"], signed
        return signed["hex"]

    def burn_out(self, kind, amount):
        return (amount, self.base(self.burn_addresses[kind]))

    def update_tx(self, data, owner, op, extra=(), base=None, burn=None, token=None, coin=None):
        """A transaction that moves the owner token, burns, and ends with the update"""
        return self.build([self.burn_out("reissue_or_remint_asset", BURN[op] if burn is None else burn),
                           (0, asset_script(self.base(), transfer_data(owner, COIN)))] + list(extra) +
                          [(0, asset_script(base or self.base(), data))], [token or self.token(owner)], coin)

    def issue_tx(self, name, amount, units, flags, meta=b"", perm=b""):
        base = self.base()
        return self.build([self.burn_out("issue_asset", 500 * COIN), (0, asset_script(base, b"o" + name_bytes(name + "!"))),
                           (0, asset_script(base, issue_data(name, amount, units, flags, meta, perm)))])

    def transfer_tx(self, name, amount, address, token=None):
        token = token or self.token(name)
        outs = [(0, asset_script(self.base(address), transfer_data(name, amount)))]
        if token["amount"] > amount:
            outs.append((0, asset_script(self.base(), transfer_data(name, token["amount"] - amount))))
        return self.build(outs, [token])

    def submit(self, txs, node=None):
        """A block with exactly these transactions. Returns the reject reason, None if it was accepted"""
        node = node or self.nodes[0]
        height = node.getblockcount() + 1
        template = node.getblocktemplate()
        block = create_block(int(node.getbestblockhash(), 16), create_coinbase(height), template["curtime"])
        block.nVersion = template["version"]
        block.nBits = int(template["bits"], 16)
        for hextx in txs:
            block.vtx.append(from_hex(CTransaction(), hextx))
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return node.submitblock(bytes_to_hex_str(block.serialize(True)))

    def refused(self, hextx, reason, block_only=False):
        """Refused by the mempool and in a block, with the reason"""
        n0 = self.nodes[0]
        if not block_only:
            assert_raises_rpc_error(-26, reason, n0.sendrawtransaction, hextx)
        tip = n0.getbestblockhash()
        assert_equal(self.submit([hextx]), reason)
        assert_equal(n0.getbestblockhash(), tip)

    def send(self, hextx):
        txid = self.nodes[0].sendrawtransaction(hextx)
        sync_mempools(self.nodes[0:2])  # node1 takes standard transactions only
        self.mine()
        return txid

    def data(self, name):
        return self.nodes[0].getassetdata(name)

    def check(self, name, **fields):
        d = self.data(name)
        for key, value in fields.items():
            if value is None:
                assert key not in d, (key, d)
            else:
                assert_equal((key, d[key]), (key, value))
                assert_equal((key, isinstance(d[key], bool)), (key, isinstance(value, bool)))
        return d

    def digest(self, node=None):
        return (node or self.nodes[0]).getassetstatedigest()["digest"]

    def counters(self, name, total, burned_total, currently_burned):
        self.check(name, amount=Decimal(total), burned_total=Decimal(burned_total), currently_burned=Decimal(currently_burned),
                   reminted_total=Decimal(burned_total - currently_burned), circulating=Decimal(total - currently_burned))

    # ---- tests

    def test_before_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Before activation: nothing of it exists")
        n0.generate(432)
        self.sync_all()
        self.burn_addresses = n0.getburnaddresses()
        assert_equal(sorted(self.burn_addresses), sorted(
            "issue_asset issue_sub_asset issue_unique_asset issue_msg_channel_asset issue_qualifier_asset issue_sub_qualifier_asset "
            "issue_restricted_asset issue_mineable_asset reissue_or_remint_asset add_null_qualifier_tag global_burn_address "
            "burn_mint_address issue_vote_token".split()))
        self.burn_mint = self.burn_addresses["burn_mint_address"]
        assert_equal(self.burn_mint, "n1BurnMintXXXXXXXXXXXXXXXXXXbVTQiY")

        n0.issue("LEGACY", 1000, "", "", 0, True, True, CID0)
        n0.issue("FIXED", 1000, "", "", 0, False, True, CID0)
        n0.issue("BARE", 1000, "", "", 0, False)
        n0.issue("ROOT", 1000)
        n0.issuequalifierasset("#KYC", 5)
        self.mine()
        n0.issueunique("ROOT", ["OLD"])
        self.mine()
        self.check("LEGACY", version=1, issue_version=1, metadata_mutable=True, remintable=True, ipfs_hash=CID0, permanent_ipfs_hash=None)
        self.check("FIXED", version=1, issue_version=1, metadata_mutable=False, remintable=False)
        self.check("ROOT#OLD", version=1, metadata_mutable=False, remintable=False)

        not_active = (-32600, "assets_v2 is not active")
        assert_raises_rpc_error(*not_active, n0.updatemetadata, "LEGACY", "", CID0B)
        assert_raises_rpc_error(*not_active, n0.remint, "LEGACY", 1, n0.getnewaddress())
        assert_raises_rpc_error(*not_active, n0.issue, "EARLY", 1, "", "", 0, True, False, "", CID0)
        assert_raises_rpc_error(*not_active, n0.issue, "EARLY", 1, "", "", 0, True, False, "", "", {"version": 2})
        assert_raises_rpc_error(*not_active, n0.issueunique, "ROOT", ["X"], [CID0], "", "", None, {"metadata_mutable": True})
        assert_raises_rpc_error(*not_active, n0.reissue, "LEGACY", 1, n0.getnewaddress(), "", True, -1, "", CID0)
        assert_raises_rpc_error(*not_active, n0.issuerestrictedasset, "$ROOT", 10, "true", n0.getnewaddress(), "", 0, True, False, "", "", {"remintable": True})

        issue = self.issue_tx("EARLY", COIN, 0, "rmb")
        update = self.update_tx(update_data(REISSUE, "LEGACY", COIN, "rmb"), "LEGACY!", REISSUE)
        # the owner output is the first one the older rules see in the issuance
        for hextx, reason in ((issue, "bad-txns-bad-asset-transaction"), (update, NOT_ACTIVE)):
            assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, hextx)
            assert_equal(self.submit([hextx], n2), reason)
            assert_equal(self.submit([hextx]), reason)

        self.log.info("An output with the letter in a legacy issuance is a coin without meaning, then and later")
        base = self.base()
        forged = asset_script(base, issue_data("ROOT", 5 * COIN, 0, "rmb"))
        zero = asset_script(base, update_data(METADATA, "ROOT", 0, "rmb", meta=txid_field()))
        owner = asset_script(base, b"o" + name_bytes("CARRIER!"))
        legacy = asset_script(base, b"q" + name_bytes("CARRIER") + i64(COIN) + bytes([0, 1, 0]))
        carrier = self.build([self.burn_out("issue_asset", 500 * COIN), (7 * COIN, forged), (3 * COIN, zero), (0, owner), (0, legacy)])
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, carrier)
        assert_equal(self.submit([carrier]), None)
        sync_blocks(self.live)
        self.carrier = from_hex(CTransaction(), carrier)
        self.carrier.calc_x16r()
        assert_equal(n0.getassetdata("CARRIER")["amount"], 1)
        assert_equal(n0.gettxout(self.carrier.hash, 2)["value"], 7)
        assert_equal(n0.gettxout(self.carrier.hash, 3)["value"], 3)
        assert_equal(n2.gettxout(self.carrier.hash, 3)["value"], 3)

        self.log.info("Units sent to the burn-mint address before activation are gone")
        n0.transfer("LEGACY", 100, self.burn_mint)
        self.mine()
        self.counters("LEGACY", 1000, 0, 0)

    def test_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Activation boundary")
        mocktime = self.v2_start + 60
        while True:
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if self.status(n0) == "locked_in":
                break
            self.mine(left)
            mocktime += left
        self.mocktime = mocktime
        # up to the parent of the last block without it
        self.mine(left - 1)
        update = self.update_tx(update_data(METADATA, "LEGACY", 0, "rmb", meta=txid_field()), "LEGACY!", METADATA)
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, update)
        assert_equal(self.submit([update]), NOT_ACTIVE)
        self.digest_before = self.digest()
        burn = self.transfer_tx("LEGACY", 50 * COIN, self.burn_mint)
        assert_equal(self.submit([burn]), None)  # the last block: doesn't count
        sync_blocks(self.live)
        assert_equal(self.status(n0), "active")  # for the next block
        self.activation_height = n0.getblockcount() + 1
        assert_equal(self.activation_height % WINDOW, 0)
        self.counters("LEGACY", 1000, 0, 0)
        assert_equal(n0.getbestblockhash(), n2.getbestblockhash())

        # the first block: both the update and a burn
        n0.sendrawtransaction(update)
        n0.transfer("LEGACY", 30, self.burn_mint)
        self.live = self.nodes[0:2]
        sync_mempools(self.live)
        block = n0.generate(1)[0]
        sync_blocks(self.live)
        assert_equal(n0.getblockcount(), self.activation_height)
        self.check("LEGACY", version=2, issue_version=1, txid=TXID, metadata_mutable=True, remintable=True)
        self.counters("LEGACY", 1000, 30, 30)

        self.log.info("A node without the deployment stops here")
        wait_until(lambda: n2.getblockcount() == self.activation_height - 1, err_msg="no such block", timeout=30)
        result = n2.submitblock(n0.getblock(block, False))
        assert result in (NOT_ACTIVE, "duplicate-invalid", "duplicate"), result  # v4.8.0 keeps the header
        assert_equal(n2.getblockcount(), self.activation_height - 1)
        disconnect_nodes(n1, 2)

        self.log.info("The coins of before activation are still coins")
        outs = [{"txid": self.carrier.hash, "vout": 2, "amount": Decimal(7)}, {"txid": self.carrier.hash, "vout": 3, "amount": Decimal(3)}]
        tx = CTransaction()
        for u in outs:
            tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        tx.vout.append(CTxOut(9 * COIN, CScript(self.base())))
        # the one that looks like an issuance brings no units along
        bad = copy.deepcopy(tx)
        bad.vout.append(CTxOut(0, CScript(asset_script(self.base(), transfer_data("ROOT", 5 * COIN)))))
        bad = n0.signrawtransaction(to_hex(bad))["hex"]
        assert_raises_rpc_error(-26, "bad-tx-inputs-outputs-mismatch", n0.sendrawtransaction, bad)
        assert self.submit([bad]).startswith("bad-tx-inputs-outputs-mismatch")
        hextx = n0.signrawtransaction(to_hex(tx))["hex"]
        assert_equal(self.submit([hextx]), None)
        sync_blocks(self.live)
        self.counters("ROOT", 1000, 0, 0)

    def test_issue(self):
        n0, n1, n2 = self.nodes
        self.log.info("Issue, version 2")
        for options in ({"nope": 1}, {"metadata_mutable": 1}, {"version": 3}, {"version": "2"}, {"toll_amount": 1}):
            assert_raises_rpc_error(-8, None, n0.issue, "VTWO", 1, "", "", 0, True, False, "", "", options)
        assert_raises_rpc_error(-8, "version 1", n0.issue, "VTWO", 1, "", "", 0, True, False, "", CID0, {"version": 1})
        assert_raises_rpc_error(-8, "permanent_ipfs_hash is not", n0.issue, "VTWO", 1, "", "", 0, True, False, "", "x")
        assert_raises_rpc_error(-8, "bad-asset-v2-unique", n0.issue, "ROOT#BAD", 1, "", "", 0, False, False, "", "", {"remintable": True})
        assert_raises_rpc_error(-8, "bad-asset-v2-name", n0.issue, "ROOT~CHAN", 1, "", "", 0, False, False, "", CID0)
        result = n0.issue("VTWO", 1000, "", "", 2, True, True, CID0, TXID, {"metadata_mutable": True, "remintable": True})
        assert isinstance(result, list)  # as before
        n0.issue(asset_name="VPLAIN", qty=5, options={"version": 2})
        n0.issue("VMUT", 5, "", "", 0, False, False, "", "", {"metadata_mutable": True})
        n0.issue("VCID", 5, "", "", 0, False, True, CID1)
        n0.issue("ROOT/SUB", 5, "", "", 0, True, False, "", CID1)
        n0.issue("VONE", 5, "", "", 0, True, False, "", "", {"version": 1})
        sync_mempools(self.live)
        decoded = n0.getrawtransaction(result[0], 1)["vout"][-1]["scriptPubKey"]
        assert_equal(decoded["type"], "new_asset")
        assert_equal(decoded["asset"], {"name": "VTWO", "amount": Decimal(1000), "version": 2, "units": 2, "reissuable": True,
                                        "metadata_mutable": True, "remintable": True, "ipfs_hash": CID0, "permanent_txid": TXID})
        assert decoded["asset"]["metadata_mutable"] is True
        assert_equal(n0.decodescript(decoded["hex"])["asset"], decoded["asset"])
        self.mine()
        self.check("VTWO", version=2, issue_version=2, amount=1000, units=2, reissuable=1, has_ipfs=1, ipfs_hash=CID0, permanent_txid=TXID,
                   permanent_ipfs_hash=None, metadata_mutable=True, remintable=True)
        self.check("VPLAIN", version=2, issue_version=2, reissuable=1, has_ipfs=0, metadata_mutable=False, remintable=False, permanent_txid=None)
        self.check("VMUT", reissuable=0, metadata_mutable=True, remintable=False)
        self.check("VCID", ipfs_hash=CID1, version=2, permanent_ipfs_hash=None)
        self.check("ROOT/SUB", permanent_ipfs_hash=CID1, has_ipfs=0)
        self.check("VONE", version=1, issue_version=1)

        n0.issueunique("ROOT", ["A", "B"], [CID0, CID0B], "", "", [TXID, ""], {"metadata_mutable": True})
        self.mine()
        self.check("ROOT#A", version=2, ipfs_hash=CID0, permanent_txid=TXID, metadata_mutable=True, remintable=False, reissuable=0, units=0, amount=1)
        self.check("ROOT#B", version=2, ipfs_hash=CID0B, permanent_txid=None, metadata_mutable=True)
        assert_raises_rpc_error(-8, "bad-asset-v2-unique", n0.issueunique, "ROOT", ["C"], None, "", "", None, {"remintable": True})
        assert_raises_rpc_error(-8, "same size", n0.issueunique, "ROOT", ["C"], None, "", "", [CID0, CID0])
        n0.issueunique("ROOT", ["PLAIN"])
        self.mine()
        self.check("ROOT#PLAIN", version=1)

        self.log.info("Issue data that breaks a rule")
        base = self.base()
        owner = (0, asset_script(base, b"o" + name_bytes("BADONE!")))
        burn = self.burn_out("issue_asset", 500 * COIN)
        for data, reason in ((issue_data("BADONE", COIN, 0, "rmb", version=1), "bad-asset-v2-payload"),
                             (issue_data("BADONE", COIN, 0, "rmb", version=3), "bad-asset-v2-payload"),
                             (issue_data("BADONE", COIN, 9, "rmb"), "bad-asset-v2-payload"),
                             (issue_data("BADONE", COIN, 0, "rmb") + b"\x00", "bad-asset-v2-payload"),
                             (issue_data("BADONE", COIN, 0, "rmb")[:-1], "bad-asset-v2-payload"),
                             (issue_data("BADONE", COIN, 0, "", meta=b"\x13\x20" + bytes(32)), "bad-asset-v2-payload"),
                             (issue_data("BADONE!", COIN, 0, "rmb"), "bad-asset-v2-name"),
                             (issue_data("RAVENCOIN", COIN, 0, "rmb"), "bad-asset-v2-name"),
                             (issue_data("BADONE", 0, 0, "rmb"), "bad-asset-v2-amount"),
                             (issue_data("BADONE", COIN + 1, 0, "rmb"), "bad-asset-v2-amount"),
                             (issue_data("BADONE", 21 * 10**9 * COIN + COIN, 0, "rmb"), "bad-asset-v2-amount"),
                             (issue_data("BADONE#X", 2 * COIN, 0, "m"), "bad-asset-v2-unique")):
            coin = self.coin()
            self.used.discard(coin["txid"])
            self.refused(self.build([burn, owner, (0, asset_script(base, data))], coin=coin), reason)
        good = issue_data("BADONE", COIN, 0, "rmb")
        for script in (base + b"\xc0" + push(b"rvn" + good), base + b"\xc0\x4c" + push(b"rvn" + good) + b"\x75",
                       base + b"\xc0" + push(b"rvn" + good) + b"\x75\x75", b"\xa9\x14" + bytes(20) + b"\x87\xc0" + push(b"rvn" + good) + b"\x75\x75"):
            coin = self.coin()
            self.used.discard(coin["txid"])
            self.refused(self.build([burn, owner, (0, script)], coin=coin), "bad-asset-v2-envelope")
        # well formed on P2SH, where the owner token isn't
        p2sh = b"\xa9\x14" + bytes(20) + b"\x87"
        self.refused(self.build([burn, owner, (0, asset_script(p2sh, good))], coin=coin), "bad-txns-owner-address-mismatch")
        # the name is taken; two issuances of a name in one block
        hextx = self.issue_tx("VTWO", COIN, 0, "rmb")
        assert_raises_rpc_error(-26, "has already been used", n0.sendrawtransaction, hextx)
        first, second = self.issue_tx("TWICE", COIN, 0, "rmb"), self.issue_tx("TWICE", COIN, 0, "r")
        assert "has already been used" in self.submit([first, second])
        n0.sendrawtransaction(first)
        assert_raises_rpc_error(-26, "already in the mempool", n0.sendrawtransaction, second)
        sync_mempools(self.live)
        self.mine()
        self.check("TWICE", metadata_mutable=True)

    def test_legacy_assets(self):
        n0, n1, n2 = self.nodes
        self.log.info("Assets of before activation keep their promises, and are not upgraded by use")
        before = self.data("FIXED")
        n0.transfer("FIXED", 10, n0.getnewaddress())
        n0.transfer("FIXED", 10, self.burn_mint)
        self.mine()
        self.check("FIXED", version=1, issue_version=1, ipfs_hash=before["ipfs_hash"], permanent_ipfs_hash=None, metadata_mutable=False, remintable=False)
        self.counters("FIXED", 1000, 10, 10)

        assert_raises_rpc_error(-26, "bad-asset-v2-metadata-immutable", n0.updatemetadata, "FIXED", "", CID0B)
        assert_raises_rpc_error(-26, "bad-asset-v2-not-remintable", n0.remint, "FIXED", 1, n0.getnewaddress())
        assert_raises_rpc_error(-26, "bad-asset-v2-permanent", n0.updatemetadata, "FIXED", "", "", CID0B)
        assert_raises_rpc_error(-26, "bad-asset-v2-permanent", n0.updatemetadata, "BARE", "", "", CID0)
        assert_raises_rpc_error(-26, "bad-asset-v2-no-change", n0.updatemetadata, "FIXED", "")
        assert_raises_rpc_error(-26, "bad-asset-v2-flag", n0.updatemetadata, "FIXED", "", "", "", {"metadata_mutable": True})
        assert_raises_rpc_error(-26, "bad-asset-v2-flag", n0.updatemetadata, "FIXED", "", "", "", {"remintable": True})
        assert_raises_rpc_error(-26, "bad-asset-v2-not-reissuable", n0.reissue, "FIXED", 1, n0.getnewaddress(), "", False, -1, "", "", {"version": 2})
        assert_raises_rpc_error(-25, "reissuable is set to false", n0.reissue, "FIXED", 1, n0.getnewaddress())
        self.refused(self.update_tx(update_data(METADATA, "FIXED", 0, "", meta=txid_field()), "FIXED!", METADATA), "bad-asset-v2-metadata-immutable")
        self.refused(self.update_tx(update_data(METADATA, "FIXED", 0, "m"), "FIXED!", METADATA), "bad-asset-v2-flag")
        self.refused(self.update_tx(update_data(METADATA, "FIXED", 0, "", perm=txid_field()), "FIXED!", METADATA), "bad-asset-v2-permanent")
        self.refused(self.update_tx(update_data(REMINT, "FIXED", COIN, ""), "FIXED!", REMINT), "bad-asset-v2-not-remintable")
        self.refused(self.update_tx(update_data(METADATA, "ROOT#OLD", 0, "", meta=txid_field()), "ROOT!", METADATA), "bad-asset-v2-metadata-immutable")
        # the one permitted step: the current hash becomes the permanent one
        n0.updatemetadata("FIXED", "", "", CID0)
        self.mine()
        self.check("FIXED", version=2, issue_version=1, ipfs_hash=CID0, permanent_ipfs_hash=CID0, reissuable=0, metadata_mutable=False, remintable=False)

        self.log.info("A reissuable one: legacy form until the first update, then version 2")
        n0.issue("OLDR", 100)
        self.mine()
        n0.reissue("OLDR", 5, n0.getnewaddress())
        self.mine()
        self.check("OLDR", version=1, amount=105)
        # M-3: no mutable metadata with a fixed supply
        self.refused(self.update_tx(update_data(REISSUE, "OLDR", 0, "m"), "OLDR!", REISSUE), "bad-asset-v2-flag")
        n0.reissue("OLDR", 5, n0.getnewaddress(), "", False, -1, "", "", {"version": 2})
        self.mine()
        self.check("OLDR", version=2, issue_version=1, amount=110, reissuable=0, metadata_mutable=False, remintable=True)

        self.log.info("The legacy reissue of a version 2 record")
        legacy = b"r" + name_bytes("LEGACY") + i64(COIN) + b"\xff\x01"
        self.refused(self.update_tx(legacy, "LEGACY!", REISSUE), "bad-reissue-v1-on-v2-asset")
        assert_raises_rpc_error(-25, "bad-reissue-v1-on-v2-asset", n0.reissue, "LEGACY", 1, n0.getnewaddress(), "", True, -1, "", "", {"version": 1})
        n0.reissue("LEGACY", 1, n0.getnewaddress())  # the wallet takes the right form
        self.mine()
        self.check("LEGACY", amount=1001)

    def test_updates(self):
        n0, n1, n2 = self.nodes
        self.log.info("Metadata")
        txid = n0.updatemetadata("VTWO", "", CID0B)
        assert isinstance(txid, str)
        decoded = n0.getrawtransaction(txid, 1)["vout"][-1]["scriptPubKey"]
        assert_equal(decoded["asset"], {"name": "VTWO", "amount": 0, "version": 2, "operation": "metadata", "reissuable": True,
                                        "metadata_mutable": True, "remintable": True, "ipfs_hash": CID0B})
        assert_equal(n0.decodescript(decoded["hex"])["asset"], decoded["asset"])
        last = len(n0.getrawtransaction(txid, 1)["vout"]) - 1
        sync_mempools(self.live)
        self.mine()
        self.check("VTWO", ipfs_hash=CID0B, permanent_txid=TXID, amount=1000)
        # F-6: no coin, nothing in the indexes, the wallet doesn't try to spend it
        assert_equal(n0.gettxout(txid, last), None)
        address = decoded["addresses"][0]
        assert_equal([u for u in n0.getaddressutxos({"addresses": [address], "assetName": "VTWO"}) if u["txid"] == txid and u["outputIndex"] == last], [])
        assert "VTWO" not in n0.listassetbalancesbyaddress(address)
        tx = CTransaction()
        coin = self.coin()
        for u in ({"txid": txid, "vout": last}, coin):
            tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        tx.vout.append(CTxOut(int(coin["amount"] * COIN) - COIN, CScript(self.base())))
        assert_equal(self.submit([to_hex(tx)]), "bad-txns-inputs-missingorspent")
        n0.transfer("VTWO", 1000, n0.getnewaddress())
        self.mine()

        assert_raises_rpc_error(-26, "bad-asset-v2-permanent", n0.updatemetadata, "VTWO", "", "", CID0)
        assert_raises_rpc_error(-26, "bad-asset-v2-no-change", n0.updatemetadata, "VTWO", "", CID0B)
        assert_raises_rpc_error(-26, "bad-asset-v2-metadata-immutable", n0.updatemetadata, "VPLAIN", "", CID0B)
        assert_raises_rpc_error(-8, "new_ipfs is not", n0.updatemetadata, "VTWO", "", "nonsense")
        assert_raises_rpc_error(-5, "Unknown asset", n0.updatemetadata, "NOSUCH", "", CID0)
        assert_raises_rpc_error(-5, "Invalid Raven address", n0.updatemetadata, "VTWO", "xyz", CID0)
        assert_raises_rpc_error(-26, "bad-asset-v2-name", n0.updatemetadata, "#KYC", "", CID0)
        assert_raises_rpc_error(-4, "Wallet doesn't have asset", n1.updatemetadata, "VTWO", "", CID0)
        n0.updatemetadata("VPLAIN", "", "", CID1)  # permanent hash: whatever the flags
        n0.updatemetadata("VMUT", "", TXID)
        self.mine()
        self.check("VPLAIN", permanent_ipfs_hash=CID1, has_ipfs=0)
        self.check("VMUT", txid=TXID, has_ipfs=1)

        self.log.info("Unique assets: by the root's owner, without moving them")
        holder = n1.getnewaddress()
        n0.transfer("ROOT#A", 1, holder)
        for _ in range(4):
            n0.sendtoaddress(n1.getnewaddress(), 10)
        self.mine()
        sync_blocks(self.live)
        n0.updatemetadata("ROOT#A", "", CID0C)
        self.mine()
        sync_blocks(self.live)
        self.check("ROOT#A", ipfs_hash=CID0C, permanent_txid=TXID, amount=1)
        assert_equal(n1.listmyassets("ROOT#A")["ROOT#A"], 1)
        assert_equal(n0.listaddressesbyasset("ROOT#A"), {holder: 1})
        assert_raises_rpc_error(-26, "bad-asset-v2-metadata-immutable", n0.updatemetadata, "ROOT#OLD", "", CID0C)
        assert_raises_rpc_error(-26, "bad-asset-v2-unique", n0.reissue, "ROOT#A", 0, n0.getnewaddress(), "", False, -1, "", "", {"version": 2})
        n0.updatemetadata("ROOT#A", "", "", "", {"metadata_mutable": False})
        self.mine()
        assert_raises_rpc_error(-26, "bad-asset-v2-metadata-immutable", n0.updatemetadata, "ROOT#A", "", CID0)
        n1.transfer("ROOT#A", 1, n0.getnewaddress())
        sync_mempools(self.live)
        self.mine()
        assert_equal(n0.listmyassets("ROOT#A")["ROOT#A"], 1)

        self.log.info("Each rule of the update, in the mempool and in blocks")
        name, owner = "VTWO", "VTWO!"
        cases = [
            (update_data(0, name, 0, "rmb"), REISSUE, "bad-asset-v2-payload"),
            (update_data(4, name, 0, "rmb"), REISSUE, "bad-asset-v2-payload"),
            (update_data(REISSUE, name, 0, "rmb", units=9), REISSUE, "bad-asset-v2-payload"),
            (update_data(REISSUE, name, 0, "rmb", version=3), REISSUE, "bad-asset-v2-payload"),
            (update_data(REISSUE, name, 0, "rmb") + b"\x00", REISSUE, "bad-asset-v2-payload"),
            (update_data(REISSUE, name, -1, "rmb"), REISSUE, "bad-asset-v2-amount"),
            (update_data(REISSUE, "#KYC", 0, "rmb"), REISSUE, "bad-asset-v2-name"),
            (update_data(METADATA, name, 1, "rmb", meta=txid_field()), METADATA, "bad-asset-v2-operation"),
            (update_data(METADATA, name, 0, "rmb", units=2, meta=txid_field()), METADATA, "bad-asset-v2-operation"),
            (update_data(REMINT, name, COIN, "rmb", meta=txid_field()), REMINT, "bad-asset-v2-operation"),
            (update_data(REMINT, name, 0, "rmb"), REMINT, "bad-asset-v2-operation"),
            (update_data(REISSUE, "ROOT#A", 0, ""), REISSUE, "bad-asset-v2-unique"),
            (update_data(METADATA, name, 0, "rmb"), METADATA, "bad-asset-v2-no-change"),
            (update_data(METADATA, name, 0, "rmb", perm=txid_field()), METADATA, "bad-asset-v2-permanent"),
            (update_data(REISSUE, name, COIN // 1000, "rmb"), REISSUE, "bad-asset-v2-amount"),
            (update_data(REISSUE, name, 21 * 10**9 * COIN - 999 * COIN, "rmb"), REISSUE, "bad-asset-v2-amount"),
            (update_data(REISSUE, name, 0, "rmb", units=1), REISSUE, "bad-asset-v2-operation"),
            (update_data(REMINT, name, COIN, "rmb"), REMINT, "bad-asset-v2-remint-amount"),
            (update_data(REMINT, name, COIN, "rb"), REMINT, "bad-asset-v2-operation"),
            (update_data(REISSUE, "NOSUCH", 0, "rmb"), REISSUE, None),
        ]
        coin = self.coin()
        for data, op, reason in cases:
            hextx = self.update_tx(data, owner, op, coin=coin)
            if reason is None:
                reason = "bad-txns-reissue-owner-outpoint-not-found"
            self.refused(hextx, reason)
        good = update_data(METADATA, name, 0, "rmb", meta=txid_field())
        for burn in (BURN[METADATA] - 1, BURN[METADATA] + 1, BURN[REISSUE], BURN[REMINT]):
            self.refused(self.update_tx(good, owner, METADATA, burn=burn, coin=coin), "bad-txns-reissue-burn-outpoint-not-found")
        for op in (REISSUE, REMINT):
            self.refused(self.update_tx(update_data(op, name, COIN, "rmb"), owner, op, burn=BURN[METADATA], coin=coin), "bad-txns-reissue-burn-outpoint-not-found")
        self.refused(self.update_tx(update_data(METADATA, "VPLAIN", 0, "r", meta=txid_field()), owner, METADATA, coin=coin), "bad-txns-reissue-owner-outpoint-not-found")
        # two updates; the update not last; one with a value
        self.refused(self.update_tx(good, owner, METADATA, extra=[(0, asset_script(self.base(), good))], coin=coin), "bad-txns-failed-reissue-asset-formatting-check")
        tx = from_hex(CTransaction(), self.update_tx(good, owner, METADATA, coin=coin))
        tx.vout.insert(0, tx.vout.pop())
        self.refused(self.nodes[0].signrawtransaction(to_hex(tx))["hex"], "bad-txns-bad-asset-transaction")
        tx = from_hex(CTransaction(), self.update_tx(good, owner, METADATA, coin=coin))
        tx.vout[-1].nValue = 1
        self.refused(self.nodes[0].signrawtransaction(to_hex(tx))["hex"], "bad-txns-asset-reissued-amount-isn't-zero")
        self.used.discard(coin["txid"])

        self.log.info("Flags go one way")
        for flag in ("metadata_mutable", "remintable"):
            n0.issue("F" + flag.upper(), 10, "", "", 0, True, False, "", "", {"metadata_mutable": True, "remintable": True})
            self.mine()
            n0.updatemetadata("F" + flag.upper(), "", "", "", {flag: False})
            self.mine()
            d = self.data("F" + flag.upper())
            assert_equal((d["metadata_mutable"], d["remintable"], d["reissuable"]), (flag != "metadata_mutable", flag != "remintable", 1))
            assert_raises_rpc_error(-26, "bad-asset-v2-flag", n0.updatemetadata, "F" + flag.upper(), "", "", "", {flag: True})
            self.refused(self.update_tx(update_data(METADATA, "F" + flag.upper(), 0, "rmb"), "F" + flag.upper() + "!", METADATA), "bad-asset-v2-flag")
        n0.reissue("FREMINTABLE", 0, n0.getnewaddress(), "", False)
        self.mine()
        self.check("FREMINTABLE", reissuable=0, metadata_mutable=True, remintable=False)  # issued so: may stay mutable
        self.refused(self.update_tx(update_data(METADATA, "FREMINTABLE", 0, "rm"), "FREMINTABLE!", METADATA), "bad-asset-v2-flag")
        self.refused(self.update_tx(update_data(REISSUE, "FREMINTABLE", COIN, "m"), "FREMINTABLE!", REISSUE), "bad-asset-v2-not-reissuable")

        self.log.info("Reissue")
        n0.reissue("VTWO", 5.125, n0.getnewaddress(), "", True, 3, CID0, "", {"remintable": True})
        self.mine()
        self.check("VTWO", amount=Decimal("1005.125"), units=3, ipfs_hash=CID0, permanent_txid=TXID, remintable=True)

    def test_burn_remint(self):
        n0, n1, n2 = self.nodes
        self.log.info("Burn and remint")
        n0.issue("CYCLE", 100, "", "", 0, False, False, "", "", {"remintable": True})
        self.mine()
        assert_raises_rpc_error(-26, "bad-asset-v2-remint-amount", n0.remint, "CYCLE", 1, n0.getnewaddress())
        n0.transfer("CYCLE", 30, self.burn_mint)
        assert_raises_rpc_error(-26, "bad-asset-v2-remint-amount", n0.remint, "CYCLE", 1, n0.getnewaddress())  # unconfirmed
        self.mine()
        n0.transfer("CYCLE", 20, self.burn_mint)
        self.mine()
        self.counters("CYCLE", 100, 50, 50)
        assert_raises_rpc_error(-26, "bad-asset-v2-remint-amount", n0.remint, "CYCLE", 51, n0.getnewaddress())
        assert_raises_rpc_error(-26, "bad-asset-v2-amount", n0.remint, "CYCLE", 0.5, n0.getnewaddress())
        self.refused(self.update_tx(update_data(REMINT, "CYCLE", COIN // 2, "b"), "CYCLE!", REMINT), "bad-asset-v2-amount")
        dest = n1.getnewaddress()
        txid = n0.remint("CYCLE", 40, dest)
        assert isinstance(txid, str)
        assert_equal(n0.getrawtransaction(txid, 1)["vout"][-1]["scriptPubKey"]["asset"]["operation"], "remint")
        sync_mempools(self.live)
        self.mine()
        self.counters("CYCLE", 100, 50, 10)
        assert_equal(n1.listmyassets("CYCLE")["CYCLE"], 40)
        assert_equal(n0.listassetbalancesbyaddress(self.burn_mint)["CYCLE"], 50)
        assert_raises_rpc_error(-26, "bad-asset-v2-remint-amount", n0.remint, "CYCLE", 11, dest)
        # the holder spends them, and burns some again
        n1.transfer("CYCLE", 5, self.burn_mint)
        sync_mempools(self.live)
        self.mine()
        self.counters("CYCLE", 100, 55, 15)

        self.log.info("Order inside a block")
        burn = self.transfer_tx("CYCLE", 10 * COIN, self.burn_mint)
        remint = self.update_tx(update_data(REMINT, "CYCLE", 25 * COIN, "b"), "CYCLE!", REMINT)
        assert_equal(self.submit([remint, burn]), "bad-asset-v2-remint-amount")
        assert_raises_rpc_error(-26, "bad-asset-v2-remint-amount", n0.sendrawtransaction, remint)
        assert_equal(self.submit([burn, remint]), None)
        sync_blocks(self.live)
        self.counters("CYCLE", 100, 65, 0)
        # burn, remint, burn, remint of the same asset; an update and another one of the same record
        burn1 = self.transfer_tx("CYCLE", 8 * COIN, self.burn_mint)
        remint1 = self.update_tx(update_data(REMINT, "CYCLE", 5 * COIN, "b"), "CYCLE!", REMINT)
        tx1 = from_hex(CTransaction(), remint1)
        tx1.calc_x16r()
        token = {"txid": tx1.hash, "vout": 2, "amount": COIN}
        n0.sendrawtransaction(burn1)
        assert_raises_rpc_error(-26, "bad-asset-v2-remint-amount", n0.sendrawtransaction, remint1)
        prev = [{"txid": tx1.hash, "vout": 2, "scriptPubKey": bytes_to_hex_str(tx1.vout[2].scriptPubKey), "amount": 0}]
        tx = CTransaction()
        coin = self.coin()
        for u in (coin, token):
            tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - COIN, CScript(self.base())), CTxOut(BURN[REMINT], CScript(self.base(self.burn_addresses["reissue_or_remint_asset"]))),
                   CTxOut(0, CScript(asset_script(self.base(), transfer_data("CYCLE!", COIN)))),
                   CTxOut(0, CScript(asset_script(self.base(), update_data(REMINT, "CYCLE", 3 * COIN, ""))))]  # the last one
        remint2 = n0.signrawtransaction(to_hex(tx), prev, None, "ALL", True)["hex"]
        tx.vout[3] = CTxOut(0, CScript(asset_script(self.base(), update_data(REMINT, "CYCLE", 4 * COIN, "b"))))
        too_much = n0.signrawtransaction(to_hex(tx), prev, None, "ALL", True)["hex"]
        assert_equal(self.submit([burn1, remint1, too_much]), "bad-asset-v2-remint-amount")
        assert_equal(self.submit([burn1, remint1, remint2]), None)
        sync_blocks(self.live)
        self.counters("CYCLE", 100, 73, 0)
        self.check("CYCLE", remintable=False)
        n0.transfer("CYCLE", 1, self.burn_mint)
        self.mine()
        self.counters("CYCLE", 100, 74, 1)  # still counted
        assert_raises_rpc_error(-26, "bad-asset-v2-not-remintable", n0.remint, "CYCLE", 1, dest)
        self.refused(self.update_tx(update_data(REMINT, "CYCLE", COIN, ""), "CYCLE!", REMINT), "bad-asset-v2-not-remintable")

        self.log.info("remintable=false with the last remint; legacy reissuable assets")
        self.counters("LEGACY", 1001, 30, 30)
        n0.remint("LEGACY", 30, dest, "", False)
        self.mine()
        self.counters("LEGACY", 1001, 30, 0)
        self.check("LEGACY", remintable=False, metadata_mutable=True, reissuable=1)
        n0.issue("OLDBURN", 100)
        self.mine()
        n0.transfer("OLDBURN", 60, self.burn_mint)
        self.mine()
        self.check("OLDBURN", version=1)
        n0.reissue("OLDBURN", 1, n0.getnewaddress())  # still the legacy form
        self.mine()
        self.check("OLDBURN", version=1)
        self.counters("OLDBURN", 101, 60, 60)
        n0.remint("OLDBURN", 10, dest)
        self.mine()
        self.check("OLDBURN", version=2, issue_version=1, reissuable=1, metadata_mutable=True, remintable=True)
        self.counters("OLDBURN", 101, 60, 50)

        self.log.info("What isn't counted: other assets, other addresses")
        for name in ("ROOT#B", "VMUT!"):
            n0.transfer(name, 1, self.burn_mint)
            self.mine()
        n0.transferqualifier("#KYC", 1, self.burn_mint)
        self.mine()
        assert_raises_rpc_error(-26, "bad-asset-v2-unique", n0.remint, "ROOT#B", 1, dest)
        n0.transfer("VONE", 1, self.burn_addresses["global_burn_address"])
        self.mine()
        self.counters("VONE", 5, 0, 0)
        self.counters("ROOT#B", 1, 0, 0)

    def test_mempool(self):
        n0, n1, n2 = self.nodes
        self.log.info("One unconfirmed update per asset, whatever its form")
        n0.issue("POOLV", 100, "", "", 0, True, False, "", "", {"metadata_mutable": True})
        n0.issue("POOLO", 100)
        self.mine()
        for name, flags in (("POOLV", "rm"), ("POOLO", "rmb")):
            first = self.update_tx(update_data(METADATA, name, 0, flags, meta=txid_field()), name + "!", METADATA)
            tx1 = from_hex(CTransaction(), first)
            tx1.calc_x16r()
            coin = self.coin()
            for data, op in ((update_data(METADATA, name, 0, flags, meta=txid_field(TXID[::-1])), METADATA),
                             (b"r" + name_bytes(name) + i64(COIN) + b"\xff\x01", REISSUE)):
                tx = CTransaction()
                tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff), CTxIn(COutPoint(tx1.x16r, 2), b"", 0xffffffff)]
                tx.vout = [CTxOut(int(coin["amount"] * COIN) - BURN[op] - COIN, CScript(self.base())),
                           CTxOut(BURN[op], CScript(self.base(self.burn_addresses["reissue_or_remint_asset"]))),
                           CTxOut(0, CScript(asset_script(self.base(), transfer_data(name + "!", COIN)))),
                           CTxOut(0, CScript(asset_script(self.base(), data)))]
                prev = [{"txid": tx1.hash, "vout": 2, "scriptPubKey": bytes_to_hex_str(tx1.vout[2].scriptPubKey), "amount": 0}]
                second = n0.signrawtransaction(to_hex(tx), prev, None, "ALL", True)["hex"]
                if op == METADATA:
                    n0.sendrawtransaction(first)
                assert_raises_rpc_error(-26, "asset-update-already-in-mempool", n0.sendrawtransaction, second)
                if op == METADATA:
                    chained = second
            # a block may have them
            assert_equal(self.submit([first, chained]), None)
            sync_blocks(self.live)
            assert_equal(n0.getrawmempool(), [])
            self.check(name, version=2, txid=TXID[::-1])
        # the legacy one first
        n0.issue("POOLR", 100)
        self.mine()
        legacy = self.update_tx(b"r" + name_bytes("POOLR") + i64(COIN) + b"\xff\x01", "POOLR!", REISSUE)
        tx1 = from_hex(CTransaction(), legacy)
        tx1.calc_x16r()
        n0.sendrawtransaction(legacy)
        assert_raises_rpc_error(-26, "asset-update-already-in-mempool", n0.updatemetadata, "POOLR", "", CID0)
        coin = self.coin()
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff), CTxIn(COutPoint(tx1.x16r, 2), b"", 0xffffffff)]
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - 2 * COIN, CScript(self.base())),
                   CTxOut(COIN, CScript(self.base(self.burn_addresses["reissue_or_remint_asset"]))),
                   CTxOut(0, CScript(asset_script(self.base(), transfer_data("POOLR!", COIN)))),
                   CTxOut(0, CScript(asset_script(self.base(), update_data(METADATA, "POOLR", 0, "rmb", meta=txid_field()))))]
        second = n0.signrawtransaction(to_hex(tx))["hex"]
        assert_raises_rpc_error(-26, "asset-update-already-in-mempool", n0.sendrawtransaction, second)
        self.mine()
        n0.sendrawtransaction(second)
        self.mine()
        self.check("POOLR", version=2, txid=TXID, amount=101)
        # spending a mempool update with amount 0
        n0.updatemetadata("POOLV", "", CID0)
        mem = n0.getrawmempool()[0]
        last = len(n0.getrawtransaction(mem, 1)["vout"]) - 1
        coin = self.coin()
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff), CTxIn(COutPoint(int(mem, 16), last), b"", 0xffffffff)]
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - COIN, CScript(self.base()))]
        hextx = n0.signrawtransaction(to_hex(tx))["hex"]
        assert_raises_rpc_error(-26, "bad-txns-inputs-missing-or-spent", n0.sendrawtransaction, hextx)
        self.mine()

    def test_checklevel(self):
        """All blocks disconnected and connected again in memory. Before any tag exists: the tag checks of v4.8.0
        don't pass checklevel 4 (with or without assets_v2)"""
        n0, n1, n2 = self.nodes
        self.log.info("checklevel 4, all blocks")
        tip, digest = n0.getbestblockhash(), self.digest()
        self.restart_node(0, self.extra_args[0] + ["-checklevel=4", "-checkblocks=0"])
        set_node_times([n0], self.mocktime)
        assert_equal(n0.getbestblockhash(), tip)
        assert_equal(self.digest(), digest)
        connect_nodes_bi(self.nodes, 0, 1)

    def test_restricted(self):
        n0, n1, n2 = self.nodes
        self.log.info("Restricted assets")
        a, b, untagged = n0.getnewaddress(), n0.getnewaddress(), n0.getnewaddress()
        n0.issuequalifierasset("#TAG", 5)
        n0.issue("RSTR", 10)
        self.mine()
        for address in (a, b):
            n0.addtagtoaddress("#TAG", address)
            self.mine()
        n0.issuerestrictedasset("$RSTR", 100, "#TAG", a, "", 0, True, True, CID0, TXID, {"metadata_mutable": True, "remintable": True})
        self.mine()
        self.check("$RSTR", version=2, ipfs_hash=CID0, permanent_txid=TXID, remintable=True, verifier_string="TAG")
        n0.updatemetadata("$RSTR", "", CID0B)
        self.mine()
        self.check("$RSTR", ipfs_hash=CID0B)

        # the verifier applies to the burn and to the remint
        assert_raises_rpc_error(-8, None, n0.transferfromaddress, "$RSTR", a, 10, self.burn_mint, "", 0, "", a)
        n0.addtagtoaddress("#TAG", self.burn_mint)
        self.mine()
        n0.transferfromaddress("$RSTR", a, 10, self.burn_mint, "", 0, "", a)
        self.mine()
        self.counters("$RSTR", 100, 10, 10)
        assert_raises_rpc_error(-8, "bad-txns-null-verifier-address-failed-verification", n0.remint, "$RSTR", 5, untagged)
        self.refused(self.update_tx(update_data(REMINT, "$RSTR", 5 * COIN, "rmb"), "RSTR!", REMINT, base=self.base(untagged)),
                     "bad-txns-null-verifier-address-failed-verification")
        # global freeze
        n0.freezerestrictedasset("$RSTR")
        self.mine()
        self.refused(self.update_tx(update_data(REMINT, "$RSTR", 5 * COIN, "rmb"), "RSTR!", REMINT, base=self.base(b)),
                     "bad-txns-transfer-restricted-asset-that-is-globally-restricted")
        n0.unfreezerestrictedasset("$RSTR")
        self.mine()
        # a verifier with another operation than reissue
        verifier = (0, b"\xc0\x50" + push(name_bytes("true")))
        self.refused(self.update_tx(update_data(REMINT, "$RSTR", 5 * COIN, "rmb"), "RSTR!", REMINT, base=self.base(b), extra=[verifier]), "bad-asset-v2-operation")
        self.refused(self.update_tx(update_data(METADATA, "$RSTR", 0, "rmb", meta=txid_field()), "RSTR!", METADATA, extra=[verifier]), "bad-asset-v2-operation")
        n0.remint("$RSTR", 5, b)
        self.mine()
        self.counters("$RSTR", 100, 10, 5)
        assert_equal(n0.listassetbalancesbyaddress(b)["$RSTR"], 5)

        self.log.info("Reissue with a new verifier, twice in one block")
        n0.reissuerestrictedasset("$RSTR", 1, b, True, "#TAG | #KYC", n0.getnewaddress(), -1, True)
        self.mine()
        self.check("$RSTR", verifier_string="TAG|KYC", amount=101, version=2)
        first = self.update_tx(update_data(REISSUE, "$RSTR", 0, "rmb"), "RSTR!", REISSUE, extra=[(0, b"\xc0\x50" + push(name_bytes("TAG&KYC")))])
        tx1 = from_hex(CTransaction(), first)
        tx1.calc_x16r()
        coin = self.coin()
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff), CTxIn(COutPoint(tx1.x16r, 2), b"", 0xffffffff)]
        tx.vout = [CTxOut(int(coin["amount"] * COIN) - 101 * COIN, CScript(self.base())),
                   CTxOut(100 * COIN, CScript(self.base(self.burn_addresses["reissue_or_remint_asset"]))),
                   CTxOut(0, CScript(asset_script(self.base(), transfer_data("RSTR!", COIN)))),
                   CTxOut(0, CScript(b"\xc0\x50" + push(name_bytes("KYC")))),
                   CTxOut(0, CScript(asset_script(self.base(), update_data(REISSUE, "$RSTR", 0, "rmb"))))]
        prev = [{"txid": tx1.hash, "vout": 2, "scriptPubKey": bytes_to_hex_str(tx1.vout[2].scriptPubKey), "amount": 0}]
        second = n0.signrawtransaction(to_hex(tx), prev, None, "ALL", True)["hex"]
        assert_equal(self.submit([first, second]), None)
        sync_blocks(self.live)
        self.check("$RSTR", verifier_string="KYC")

    def test_reorg(self):
        n0, n1, n2 = self.nodes
        self.log.info("Reorganisations: every state on the way back is the state of a node that only goes forward")
        assert_equal(n0.getrawmempool(), [])
        final = self.digest()
        assert_equal(self.digest(n1), final)
        tip = n0.getbestblockhash()
        height = n0.getblockcount()
        lines = n0.getassetstatedigest(True)["lines"]
        assert_equal(sorted(lines), lines)

        # node1 starts with an empty chain
        blocks = [n0.getblock(n0.getblockhash(h), False) for h in range(1, height + 1)]
        self.stop_node(1)
        datadir = os.path.join(self.options.tmpdir, "node1", "regtest")
        for entry in os.listdir(datadir):
            path = os.path.join(datadir, entry)
            if os.path.isdir(path) and entry != "wallets":
                shutil.rmtree(path)
        self.start_node(1, self.extra_args[1])
        set_node_times([n1], self.mocktime)
        forward = {}
        for h in range(1, height + 1):
            assert_equal(n1.submitblock(blocks[h - 1]), None)
            if h >= self.activation_height - 2:
                forward[h] = self.digest(n1)
        assert_equal(n1.getbestblockhash(), tip)
        assert_equal(forward[height], final)
        assert_equal(forward[self.activation_height - 2], self.digest_before)

        self.log.info("Block by block, %d blocks" % (height - self.activation_height + 2))
        for h in range(height, self.activation_height - 2, -1):
            n0.invalidateblock(n0.getblockhash(h))
            assert_equal((h - 1, self.digest()), (h - 1, forward[h - 1]))
        # nothing of it is in the mempool where it isn't active (L-2)
        for txid in n0.getrawmempool():
            for out in n0.getrawtransaction(txid, 1)["vout"]:
                assert out["scriptPubKey"].get("asset", {}).get("version") != 2, txid
        n0.clearmempool()
        n0.reconsiderblock(n1.getblockhash(self.activation_height - 1))
        wait_until(lambda: n0.getbestblockhash() == tip, err_msg="no such block", timeout=120)
        assert_equal(self.digest(), final)
        n0.clearmempool()
        connect_nodes_bi(self.nodes, 0, 1)

        self.log.info("60 blocks at once, to another branch and back")
        fork = n0.getblockhash(height - 59)
        n0.invalidateblock(fork)
        assert_equal(self.digest(), forward[height - 60])
        n0.clearmempool()
        n0.generate(3)
        n0.reconsiderblock(fork)
        wait_until(lambda: n0.getbestblockhash() == tip, err_msg="no such block", timeout=120)
        n0.clearmempool()
        assert_equal(self.digest(), final)

    def test_mempool_reorg(self):
        n0, n1, n2 = self.nodes
        self.log.info("A reorganisation takes the burn away: the remint leaves the mempool")
        n0.issue("REORG", 100, "", "", 0, True, False, "", "", {"remintable": True})
        self.mine()
        n0.transfer("REORG", 10, self.burn_mint)
        block = self.mine()[0]
        txid = n0.remint("REORG", 10, n0.getnewaddress())
        assert txid in n0.getrawmempool()
        n0.invalidateblock(block)
        assert txid not in n0.getrawmempool()
        n0.reconsiderblock(block)
        assert_equal(n0.getbestblockhash(), block)
        n0.clearmempool()
        n0.abandontransaction(txid)
        self.counters("REORG", 100, 10, 10)
        n0.remint("REORG", 10, n0.getnewaddress())
        self.mine()
        self.counters("REORG", 100, 10, 0)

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
        self.log.info("Records after a restart")
        self.restart_node(0, self.extra_args[0])
        set_node_times([n0], self.mocktime)
        self.check("VTWO", version=2, ipfs_hash=CID0, permanent_txid=TXID, units=3)
        self.counters("CYCLE", 100, 74, 1)
        assert n0.listassets("VTWO", True)["VTWO"]["block_height"] > self.activation_height
        connect_nodes_bi(self.nodes, 0, 1)
        self.mine()

    def run_test(self):
        self.used = set()
        self.live = self.nodes
        self.test_before_activation()
        self.test_activation()
        self.test_issue()
        self.test_legacy_assets()
        self.test_updates()
        self.test_burn_remint()
        self.test_mempool()
        self.test_checklevel()
        self.test_restricted()
        self.test_reorg()
        self.test_mempool_reorg()
        self.test_restart()


if __name__ == '__main__':
    AssetsV2MetadataTest().main()
