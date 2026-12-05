#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Vault assets ^NAME (deployment vault_assets). docs/proposals/vault-assets.md

Nodes:
  node0  wallet, all indexes
  node1  second node with its own wallet, standard transactions only (holder that votes no)
  node2  vault_assets never starts: the rules without it
  node3  a real v4.8.0 ravend if RVN_OLD_RAVEND is set, otherwise another node like node2

Covers: before activation (RPCs refused, payloads are plain data and their coins are lost, ^ names invalid), the
activation boundary, issue, melt, unmelt, remint, top-up, reserve, withdraw, interest over many periods, the reserve
running dry and refilled, demurrage, binding votes (snapshot, replaced ballot, execution of each action, refusals),
coin supply (UTXO set + escrow), reorganisations across each kind of block, restart, -reindex, -checklevel=4, and that
nodes without the deployment follow until the first vault block and then stop.
"""

import hashlib
import os
import socket
import struct
import time
from decimal import Decimal

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTransaction, CTxOut, MsgVersion, from_hex, to_hex
from test_framework.mininode import COutPoint, CTxIn
from test_framework.script import CScript
from test_framework.test_framework import RavenTestFramework
from test_framework.util import (assert_equal, assert_raises_rpc_error, bytes_to_hex_str, connect_nodes_bi, hex_str_to_bytes,
                                 p2p_port, set_node_times, sync_blocks, sync_mempools, wait_until)

NEVER = 4102444800  # Jan 1 2100
WINDOW = 144
COIN = 100000000
NOT_ACTIVE = (-32600, "vault_assets is not active")


def sat(x):
    return int(Decimal(str(x)) * COIN)


def push(data):
    return bytes([len(data)]) + data if len(data) < 76 else b"\x4c" + bytes([len(data)]) + data


def name_bytes(s):
    return bytes([len(s)]) + s.encode()


def i64(n):
    return n.to_bytes(8, "little", signed=True)


def asset_script(base, data):
    return base + b"\xc0" + push(b"rvn" + data) + b"\x75"


def transfer_data(name, amount):
    return b"t" + name_bytes(name) + i64(amount)


def topup_payload(name, amount):
    return b"\x6a" + push(b"VLT\x01\x02" + name_bytes(name) + i64(amount))


# Reference arithmetic (vault-assets-spec.md sections 6 and 7), the same as tools/gen_vault_assets_vectors.py
def muldiv(a, b, c, up=False):
    return (a * b + (c - 1 if up else 0)) // c


def settle(st, h):
    st = dict(st)
    due = 0 if h <= st["start"] else (h - st["start"]) // st["period"]
    while st["settled"] < due:
        circ = st["total"] - st["melted"]
        c = 0
        if circ > 0:
            if st["rate"] > 0 or st["fixed"] > 0:
                c = min(muldiv(st["fund"], st["rate"], 10**9) + st["fixed"], st["reserve"])
            elif st["rate"] < 0 or st["fixed"] < 0:
                c = -min(muldiv(st["fund"], -st["rate"], 10**9) - st["fixed"], st["fund"])
        if c == 0:
            st["settled"] = due
            break
        st["fund"] += c
        st["reserve"] -= c
        st["settled"] += 1
    return st


class VaultAssetsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 4
        self.vault_start = int(time.time()) + 3600
        vb = "-vbparams=vault_assets:%d:999999999999" % self.vault_start
        never = "-vbparams=vault_assets:%d:%d" % (NEVER, NEVER + 1)
        self.old_binary = os.getenv("RVN_OLD_RAVEND")
        indexes = ["-assetindex", "-addressindex", "-spentindex", "-timestampindex", "-txindex", "-fallbackfee=0.0001", "-acceptnonstdtxn=0"]
        self.extra_args = [
            indexes + [vb, "-checkmempool=1"],
            ["-fallbackfee=0.0001", "-acceptnonstdtxn=0", vb, "-checkmempool=1"],
            [never],
            [] if self.old_binary else [never],
        ]

    def setup_nodes(self):
        # timewait: reorganisations over ~2000 blocks take longer than the default 60 s on a busy machine
        self.add_nodes(self.num_nodes, self.extra_args, False, timewait=600, binary=[None, None, None, self.old_binary])
        self.start_nodes()

    # ---- helpers

    def mine(self, n=1, node=None, relay=False):
        node = node or self.nodes[0]
        if relay:  # transactions sent by another node must reach the miner first
            sync_mempools(self.live)
        hashes = []
        while len(hashes) < n:  # in pieces, so that no call runs into the RPC timeout on a busy machine
            hashes += node.generate(min(100, n - len(hashes)))
        sync_blocks(self.live)
        return hashes

    def status(self, node, name="vault_assets"):
        return node.getblockchaininfo()["bip9_softforks"][name]["status"]

    def base(self, address=None, node=None):
        node = node or self.nodes[0]
        address = address or node.getnewaddress()
        return hex_str_to_bytes(node.validateaddress(address)["scriptPubKey"])

    def coin(self, amount=1000):
        for u in self.nodes[0].listunspent():
            if u["spendable"] and u["amount"] > amount and u["txid"] not in self.used:
                self.used.add(u["txid"])
                return u
        raise AssertionError("no coin")

    def build(self, vout, coin=None):
        n0 = self.nodes[0]
        coin = coin or self.coin()
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(int(coin["txid"], 16), coin["vout"]), b"", 0xffffffff))
        spent = sum(v for v, _ in vout)
        tx.vout.append(CTxOut(sat(coin["amount"]) - spent - COIN // 10, CScript(self.base())))
        for value, script in vout:
            tx.vout.append(CTxOut(value, CScript(script)))
        signed = n0.signrawtransaction(to_hex(tx))
        assert signed["complete"], signed
        return signed["hex"]

    def submit(self, txs, node=None):
        """A block with exactly these transactions; the reject reason, or None if accepted. Each node gets a block of its own
        (another time), since a refused block relayed early is then only a duplicate for the others"""
        node = node or self.nodes[0]
        self.nudge = getattr(self, "nudge", 0) + 1
        height = node.getblockcount() + 1
        template = node.getblocktemplate()
        block = create_block(int(node.getbestblockhash(), 16), create_coinbase(height), template["curtime"] + self.nudge % 7)
        block.nVersion = template["version"]
        block.nBits = int(template["bits"], 16)
        for hextx in txs:
            block.vtx.append(from_hex(CTransaction(), hextx))
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return node.submitblock(bytes_to_hex_str(block.serialize(True)))

    def info(self, name, node=None):
        return (node or self.nodes[0]).getvaultinfo(name)

    def digest(self, node=None):
        return (node or self.nodes[0]).getassetstatedigest()["digest"]

    def same_state(self):
        sync_blocks(self.live)
        digests = [self.digest(n) for n in self.live]
        assert_equal(len(set(digests)), 1)
        return digests[0]

    def supply(self, node=None):
        """UTXO set plus escrow: changes by the block subsidy only (VE-3)"""
        node = node or self.nodes[0]
        return sat(node.gettxoutsetinfo()["total_amount"]) + sat(node.getvaultsupply()["escrow"])

    def subsidy(self, height):
        halvings = height // 150
        return 0 if halvings >= 64 else (5000 * COIN) >> halvings

    def check_supply(self):
        n0 = self.nodes[0]
        h = n0.getblockcount()
        expect = self.supply_at[0] + sum(self.subsidy(x) for x in range(self.supply_at[1] + 1, h + 1)) - self.lost
        assert_equal(self.supply(), expect)

    def model(self, name):
        """The stored record as the settlement model takes it"""
        line = [l for l in self.nodes[0].getassetstatedigest(True)["lines"] if l.startswith("W|" + name + "|")][0].split("|")
        return {"total": int(line[4]), "melted": int(line[5]), "fund": int(line[6]), "reserve": int(line[7]), "period": int(line[8]),
                "rate": int(line[9]), "fixed": int(line[10]), "start": int(line[12]), "settled": int(line[13])}

    def check_old_node(self):
        """v4.8.0 is disconnected once assets_v2 is active (A-8): it stays on this chain at 431 or 432"""
        if not self.old_binary:
            return
        n3 = self.nodes[3]
        h = n3.getblockcount()
        assert h in (431, 432), h
        assert_equal(n3.getbestblockhash(), self.nodes[0].getblockhash(h))

    # ---- tests

    def test_before_activation(self):
        n0, n1, n2, n3 = self.nodes
        self.log.info("Before activation: the RPCs are refused, payloads are plain data, ^ names are invalid")
        # Below height 432 assets_v2 is not active yet, so a real v4.8.0 node (node3) takes part too; from the first
        # assets_v2 block on it is disconnected (A-8 of assets_v2)
        n0.generate(300)
        self.sync_all()
        assert_equal(self.status(n0), "defined")
        self.burn = n0.getburnaddresses()

        # A payload with value: refused by the mempool, valid in a block (the coin is lost, as any OP_RETURN value)
        early = self.build([(3 * COIN, topup_payload("^ACME", 3 * COIN))])
        assert_raises_rpc_error(-26, "vault-assets-not-active", n0.sendrawtransaction, early)
        self.supply_at = (self.supply(), n0.getblockcount())
        self.lost = 0
        assert_equal(self.submit([early]), None)
        self.lost += 3 * COIN + COIN // 10  # the payload's value, and the fee: submit's coinbase claims the subsidy only
        sync_blocks(self.nodes)
        self.check_supply()
        for n in self.nodes[1:]:
            assert_equal(n.getbestblockhash(), n0.getbestblockhash())
        # ^ names stay invalid, for every node
        ghost = self.build([(0, asset_script(self.base(), transfer_data("^ACME", COIN)))])
        assert_raises_rpc_error(-26, "vault-assets-not-active", n0.sendrawtransaction, ghost)  # VA-4
        # assets are not active yet below 432: this release says so; v4.8.0 refuses the name itself
        for n in (n0, n2):
            assert_equal(self.submit([ghost], n), "bad-txns-assets-not-active")
        assert_equal(self.submit([ghost], n3), "bad-txns-transfer-asset-name-invalid" if self.old_binary else "bad-txns-assets-not-active")
        assert_equal(n0.getvaultsupply()["escrow"], 0)

        # Up to assets_v2; vault_assets is still waiting for its start time
        n0.generate(432 - n0.getblockcount() - 1)
        sync_blocks(self.nodes)
        self.last_common = n0.getbestblockhash()
        n0.generate(1)
        if self.old_binary:
            self.live = self.nodes[0:3]
        sync_blocks(self.live)
        assert_equal(self.status(n0, "assets_v2"), "active")
        assert_equal(self.status(n0), "defined")
        self.check_old_node()
        n0.issue("ACME", 1000)
        n0.issue("DAO", 1000)
        n0.issue("BOND", 1000)
        n0.issue("RUST", 1000)
        self.mine()
        assert_raises_rpc_error(*NOT_ACTIVE, n0.issuevault, "^ACME", 1000, 500)
        assert_raises_rpc_error(-5, "Unknown vault", n0.getvaultinfo, "^ACME")
        assert_equal(n0.listvaults(), [])
        assert_equal(n0.getvaultsupply()["active"], False)
        self.check_supply()
        # With assets active, a ^ name is refused as an invalid name, as by every release without vault_assets
        ghost = self.build([(0, asset_script(self.base(), transfer_data("^ACME", COIN)))])
        assert_raises_rpc_error(-26, "vault-assets-not-active", n0.sendrawtransaction, ghost)
        for n in (n0, n2):
            assert_equal(self.submit([ghost], n), "bad-txns-transfer-asset-name-invalid")

    def old_peer(self, version):
        """A raw connection that says it speaks protocol version (no vault_assets below 70032); returns the socket"""
        msg = MsgVersion()
        msg.nVersion = version
        payload = msg.serialize()
        sock = socket.create_connection(("127.0.0.1", p2p_port(0)), timeout=20)
        sock.sendall(b"CROW" + b"version".ljust(12, b"\x00") + struct.pack("<i", len(payload)) +
                     hashlib.sha256(hashlib.sha256(payload).digest()).digest()[:4] + payload)
        received = b""
        while b"verack" not in received:
            data = sock.recv(4096)
            assert data, "the node closed the connection of a version %d peer" % version
            received += data
        verack = b"verack".ljust(12, b"\x00")
        sock.sendall(b"CROW" + verack + struct.pack("<i", 0) + hashlib.sha256(hashlib.sha256(b"").digest()).digest()[:4])
        return sock

    def test_activation(self):
        n0 = self.nodes[0]
        self.log.info("Activation boundary; a peer of protocol 70031 (no vault_assets) stays connected (owner, item 51)")
        old = self.old_peer(70031)
        wait_until(lambda: any(p["version"] == 70031 for p in n0.getpeerinfo()), err_msg="old peer connected", timeout=30)
        mocktime = self.vault_start + 60
        while True:
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if self.status(n0) == "locked_in":
                break
            self.mine(left, n0)
            mocktime += left
        self.mocktime = mocktime
        self.mine(left - 1)
        assert_raises_rpc_error(*NOT_ACTIVE, n0.issuevault, "^ACME", 1000, 500)
        self.mine(1)
        assert_equal(self.status(n0), "active")
        assert_equal(n0.getvaultsupply()["active"], True)
        self.activation_height = n0.getblockcount() + 1
        # Past the first vault_assets block the old peer is still there and not banned; a new one is accepted too
        self.mine(2)
        assert any(p["version"] == 70031 for p in n0.getpeerinfo()), "the old peer was disconnected at the activation"
        assert_equal(n0.listbanned(), [])
        late = self.old_peer(70031)
        late.close()
        old.close()
        # node2 (and node3 if it isn't v4.8.0) follow every block so far
        for n in self.live[2:]:
            assert_equal(n.getbestblockhash(), n0.getbestblockhash())
        self.check_supply()

    def test_issue(self):
        n0, n1, n2, n3 = self.nodes
        self.log.info("issuevault, and nodes without the deployment stop at the first vault block")
        before = n0.getbestblockhash()
        addr = n0.getnewaddress()
        txid = n0.issuevault("^ACME", 1000, 500, {"to_address": addr, "units": 2, "ipfs_hash": "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"})
        decoded = n0.decoderawtransaction(n0.getrawtransaction(txid))
        payload = [o for o in decoded["vout"] if "vault" in o["scriptPubKey"]][0]
        assert_equal(payload["scriptPubKey"]["vault"]["operation"], "mint")
        assert_equal(payload["value"], 500)
        stopped = self.live[2:]
        self.live = self.nodes[0:2]
        self.mine()
        self.lost_mint_height = n0.getblockcount()
        i = self.info("^ACME")
        assert_equal((i["total"], i["circulating"], i["fund"], i["reserve"], i["units"]), (1000, 1000, 500, 0, 2))
        assert_equal(i["face_value"], Decimal("0.5"))
        assert_equal(i["owner_token"], "ACME!")
        assert_equal(i["flags"]["remintable"], True)
        d = n0.getassetdata("^ACME")
        assert_equal((d["amount"], d["units"], d["reissuable"]), (1000, 2, 1))
        assert_equal(n0.listmyassets("^ACME")["^ACME"], 1000)
        assert_equal(n0.listaddressesbyasset("^ACME"), {addr: 1000})
        self.check_supply()
        # node2 (vault_assets never; node3 too unless it is v4.8.0, which stopped at assets_v2) refuse the block
        time.sleep(3)
        for n in stopped:
            assert_equal(n.getbestblockhash(), before)
        self.check_old_node()
        # Owner token missing, issue of a ^ name by "issue", duplicate
        assert_raises_rpc_error(-8, "already exists", n0.issuevault, "^ACME", 1, 0)
        assert_raises_rpc_error(None, "issuevault", n0.issue, "^ZZZ", 10)
        assert_raises_rpc_error(-8, "Invalid vault name", n0.getvaultinfo, "^A")
        assert_raises_rpc_error(-32600, "owner token", n1.issuevault, "^DAO", 1, 0)

    def test_decisions(self):
        n0 = self.nodes[0]
        self.log.info("The owner-approved defaults VD-1..VD-14 as the RPCs show them")
        assert n0.getnetworkinfo()["protocolversion"] >= 70032                      # VD-1
        n0.issue("DECIDE")
        self.mine()
        iaddr = n0.getnewaddress()
        for period in (59, 525601):                                                  # VD-5
            assert_raises_rpc_error(-8, "period 60-525600", n0.issuevault, "^DECIDE", 10, 1,
                                    {"period": period, "rate_percent": 1, "interest_address": iaddr})
        assert_raises_rpc_error(-8, "at most 10", n0.issuevault, "^DECIDE", 10, 1,  # VD-6
                                {"period": 60, "rate_percent": 11, "interest_address": iaddr})
        assert_raises_rpc_error(-8, "at most 100000000", n0.issuevault, "^DECIDE", 10, 1,
                                {"period": 60, "rate": -100000001, "interest_address": iaddr})
        assert_raises_rpc_error(-8, "threshold_min 5001-10000", n0.issuevault, "^DECIDE", 10, 1, {"threshold_min": 5000})
        n0.issuevault("^DECIDE", 10, 1, {"period": 525600, "rate_percent": 10, "interest_address": iaddr, "reserve": 1})
        self.mine()
        i = self.info("^DECIDE")
        assert_equal((i["quorum_min"], i["threshold_min"]), (5000, 5001))              # VD-7
        assert_equal((i["terms"]["period"], i["terms"]["rate"]), (525600, 100000000))
        assert_raises_rpc_error(-26, "bad-vault-reserve-locked", n0.withdrawvaultreserve, "^DECIDE", 1)  # VD-4
        for old, new in (("mintasset", "issuevault"), ("monetizeasset", "topupvault"), ("meltasset", "meltvault"),
                         ("unmeltasset", "unmeltvault"), ("remintasset", "remintvault")):    # VD-12
            assert "called this %s; that name is not an alias" % old in n0.help(new)
            assert_raises_rpc_error(-32601, "Method not found", getattr(n0, old), "^DECIDE", 1)
        assert_raises_rpc_error(-8, "Invalid vault name", n0.getvaultinfo, "DECIDE^VOTE")    # VD-14
        assert_raises_rpc_error(-8, "Invalid vault name", n0.getvaultinfo, "^DECIDE^VOTE")

    def test_melt_unmelt_remint(self):
        n0, n1 = self.nodes[0:2]
        self.log.info("melt, unmelt, remint, top-up: face value and escrow")
        a1 = n1.getnewaddress()
        n0.sendtoaddress(n1.getnewaddress(), 1000)
        n0.transfer("^ACME", 100, a1)
        self.mine()
        assert_equal(n1.listmyassets("^ACME")["^ACME"], 100)
        # n1 melts 30: payout 15 (fee from the payout), n1 needs no coin of its own
        r = n1.meltvault("^ACME", 30)
        assert_equal(r["payout"], 15)
        self.mine(relay=True)
        i = self.info("^ACME")
        assert_equal((i["circulating"], i["melted"], i["fund"]), (970, 30, Decimal("485")))
        assert_equal(n1.listmyassets("^ACME")["^ACME"], 70)
        assert_equal(i["face_value"], Decimal("0.5"))
        self.check_supply()
        # Melting more than one has, or too much payout
        assert_raises_rpc_error(-6, "Wallet holds only", n1.meltvault, "^ACME", 71)
        assert_raises_rpc_error(-8, "payout is at most", n1.meltvault, "^ACME", 1, "", {"payout": 0.51})
        # Top-up by anybody raises the face value
        n1.topupvault("^ACME", 97)
        self.mine(relay=True)
        i = self.info("^ACME")
        assert_equal((i["fund"], i["face_value"]), (582, Decimal("0.6")))
        self.check_supply()
        # Unmelt (owner): deposit at face value rounded up
        r = n0.unmeltvault("^ACME", 10, a1)
        assert_equal(r["deposit"], 6)
        self.mine()
        i = self.info("^ACME")
        assert_equal((i["circulating"], i["melted"], i["fund"]), (980, 20, 588))
        assert_raises_rpc_error(-8, "at most the melted", n0.unmeltvault, "^ACME", 21)
        assert_raises_rpc_error(-32600, "owner token", n1.unmeltvault, "^ACME", 1)
        # Remint 20 at face value (0.6), then remint 0 changes a flag only
        r = n0.remintvault("^ACME", 20)
        assert_equal(r["deposit"], 12)
        self.mine()
        i = self.info("^ACME")
        assert_equal((i["total"], i["circulating"], i["fund"]), (1020, 1000, 600))
        assert_equal(n0.getassetdata("^ACME")["amount"], 1020)
        n0.remintvault("^ACME", 0, "", {"unmelt_by_vote": True})
        self.mine()
        assert_equal(self.info("^ACME")["flags"]["unmelt_by_vote"], True)
        assert_raises_rpc_error(-26, "bad-vault-vote-required", n0.unmeltvault, "^ACME", 1)
        assert_raises_rpc_error(-26, "bad-vault-flag", n0.remintvault, "^ACME", 0, "", {"unmelt_by_vote": False})
        # One unconfirmed operation per vault
        n1.topupvault("^ACME", 1)
        sync_mempools(self.live)
        assert_raises_rpc_error(-26, "vault-op-already-in-mempool", n0.topupvault, "^ACME", 1)
        self.mine(relay=True)
        self.check_supply()
        self.digest_after_ops = self.same_state()

    def test_interest(self):
        n0, n1 = self.nodes[0:2]
        self.log.info("Interest over many periods, the reserve running dry and refilled")
        iaddr = n0.getnewaddress()
        # 1% of the fund per 60 blocks from a 6 coin reserve: about 5.4 periods
        n0.issuevault("^BOND", 100, 100, {"reserve": 6, "period": 60, "rate_percent": 1, "interest_address": iaddr})
        self.mine()
        start = n0.getblockcount()
        assert_equal(self.info("^BOND")["terms"]["start"], start)
        sched = n0.getvaultschedule("^BOND", 8)
        assert_equal(sched["kind"], "interest")
        assert_equal(sched["periods"][0]["change"], 1)
        assert sched["reserve_empty_at"] is not None
        # Withdrawal is locked while interest is promised
        assert_raises_rpc_error(-26, "bad-vault-reserve-locked", n0.withdrawvaultreserve, "^BOND", 1)
        stored = self.model("^BOND")
        for blocks in (59, 1, 60, 125, 300):
            self.mine(blocks)
            h = n0.getblockcount()
            expect = settle(stored, h)
            i = self.info("^BOND")
            assert_equal((sat(i["fund"]), sat(i["reserve"]), i["terms"]["settled"]), (expect["fund"], expect["reserve"], expect["settled"]))
            assert_equal(sat(i["fund"]) + sat(i["reserve"]), 106 * COIN)
        assert_equal(self.info("^BOND")["reserve"], 0)  # dry
        self.check_supply()
        # Periods that pass while it is dry pay nothing, later or ever
        self.mine(120)
        assert_equal(self.info("^BOND")["fund"], 106)
        n1.fundvaultreserve("^BOND", 2)
        self.mine(relay=True)
        stored = self.model("^BOND")
        self.mine(130)
        expect = settle(stored, n0.getblockcount())
        i = self.info("^BOND")
        assert_equal((sat(i["fund"]), sat(i["reserve"])), (expect["fund"], expect["reserve"]))
        assert sat(i["fund"]) > 106 * COIN
        self.check_supply()

        self.log.info("Demurrage: the fund pays into the reserve; withdrawal to the interest address")
        raddr = n0.getnewaddress()
        n0.issuevault("^RUST", 50, 50, {"period": 60, "rate": -50000000, "fixed": -1, "interest_address": raddr})
        self.mine()
        stored = self.model("^RUST")
        self.mine(181)
        expect = settle(stored, n0.getblockcount())
        i = self.info("^RUST")
        assert_equal((sat(i["fund"]), sat(i["reserve"])), (expect["fund"], expect["reserve"]))
        assert sat(i["reserve"]) > 0
        w = sat(i["reserve"]) // 2
        n0.withdrawvaultreserve("^RUST", Decimal(w) / COIN)
        self.mine()
        assert_equal(sat(n0.getreceivedbyaddress(raddr)), w)
        self.check_supply()
        # A long run with no transaction: the stored record doesn't change, the settled view does
        before = self.model("^RUST")
        self.mine(600)
        assert_equal(self.model("^RUST"), before)
        i = self.info("^RUST")
        assert_equal(sat(i["fund"]), settle(before, n0.getblockcount())["fund"])
        self.check_supply()

    def test_votes(self):
        n0, n1 = self.nodes[0:2]
        self.log.info("Binding votes: snapshot, ballots, execution")
        n0.issuevault("^DAO", 100, 100, {"zero_remint_by_vote": True, "terms_by_vote": True, "unmelt_by_vote": True,
                                         "quorum_min": 5000, "threshold_min": 6000})
        self.mine()
        b1 = n1.getnewaddress()
        n0.transfer("^DAO", 40, b1)  # n1 holds 40, n0 60
        self.mine()
        action = {"type": "zero_remint", "amount": 10}
        assert_raises_rpc_error(-8, "quorum", n0.proposevaultaction, "^DAO", action, {"threshold": 5001})
        p = n0.proposevaultaction("^DAO", action, {"snapshot_delay": 5, "duration": 20})
        assert_equal(p["action_hash"], n0.vaultactionhash("^DAO", action))
        self.mine()
        v = n0.getvaultvote("^DAO")["proposal"]
        assert_equal((v["txid"], v["state"], v["snapshot_height"]), (p["txid"], "waiting", p["snapshot_height"]))
        assert_raises_rpc_error(-32600, "Voting is open", n0.votevault, p["txid"], "yes")
        assert_raises_rpc_error(-32600, "open until", n0.proposevaultaction, "^DAO", action)
        # Up to the snapshot, then a transfer after it: weights stay those after block S
        self.mine(p["snapshot_height"] - n0.getblockcount())
        n1.transfer("^DAO", 10, n0.getnewaddress())  # n1 still weighs 40, at b1 (its 30 left went to a new address)
        n0.sendtoaddress(b1, 1)  # a coin for b1 to sign the ballot with
        self.mine(p["voting_starts"] - n0.getblockcount() - 1, relay=True)
        n1.votevault(p["txid"], "yes")
        self.mine(relay=True)
        v = n0.getvaultvote(p["txid"])["proposal"]
        assert_equal((v["yes"], v["no"], v["eligible"]), (40, 0, 100))
        n1.votevault(p["txid"], "no")  # replaces the first ballot
        n0.votevault(p["txid"], "yes")
        self.mine(relay=True)
        v = n0.getvaultvote("^DAO")["proposal"]
        assert_equal((v["yes"], v["no"], v["state"]), (60, 40, "voting"))
        assert_equal(v["passed"], True)
        assert_raises_rpc_error(-26, "bad-vault-execute", n0.executevaultaction, "^DAO", action)
        self.mine(p["end_height"] - n0.getblockcount())
        assert_equal(n0.getvaultvote("^DAO")["proposal"]["executable"], True)
        assert_raises_rpc_error(-8, "not the action", n0.executevaultaction, "^DAO", {"type": "zero_remint", "amount": 11})
        n0.executevaultaction("^DAO", action)
        self.mine()
        i = self.info("^DAO")
        assert_equal((i["total"], i["circulating"], i["fund"], i["proposal"]["executed"]), (110, 110, 100, True))
        assert_raises_rpc_error(-26, "bad-vault-execute", n0.executevaultaction, "^DAO", action)
        self.check_supply()

        self.log.info("A vote that fails (threshold 60%) can't be executed; unmelt and terms by vote")
        n0.meltvault("^DAO", 20)
        self.mine()
        action = {"type": "unmelt", "amount": 5}
        p = n0.proposevaultaction("^DAO", action, {"snapshot_delay": 0, "duration": 10})
        self.mine(p["voting_starts"] - n0.getblockcount() - 1)
        n0.votevault(p["txid"], "yes")  # n0 holds 60 + 10 + 10 - 20 = 60 of 90
        n1.votevault(p["txid"], "no")   # 30
        self.mine(p["end_height"] - n0.getblockcount() + 1, relay=True)
        v = n0.getvaultvote("^DAO")["proposal"]
        assert_equal((v["yes"], v["no"], v["passed"]), (60, 30, True))
        n0.executevaultaction("^DAO", action)
        self.mine()
        assert_equal(self.info("^DAO")["melted"], 15)
        action = {"type": "terms", "period": 120, "rate_percent": "-0.5", "interest_address": n0.getnewaddress()}
        p = n0.proposevaultaction("^DAO", action, {"snapshot_delay": 0, "duration": 10})
        self.mine(p["voting_starts"] - n0.getblockcount() - 1)
        n1.votevault(p["txid"], "yes")       # 30
        n0.votevault(p["txid"], "abstain")   # 65: counts for the quorum, not for the threshold
        self.mine(p["end_height"] - n0.getblockcount() + 1, relay=True)
        v = n0.getvaultvote("^DAO")["proposal"]
        assert_equal((v["yes"], v["no"], v["abstain"], v["eligible"], v["passed"]), (30, 0, 65, 95, True))
        n0.executevaultaction("^DAO", action)
        self.mine()
        t = self.info("^DAO")["terms"]
        assert_equal((t["period"], t["rate"], t["kind"], t["start"], t["settled"]), (120, -5000000, "demurrage", n0.getblockcount(), 0))

        action = {"type": "zero_remint", "amount": 1}
        p = n0.proposevaultaction("^DAO", action, {"snapshot_delay": 0, "duration": 10})
        self.mine(p["voting_starts"] - n0.getblockcount() - 1)
        n1.votevault(p["txid"], "yes")  # 30
        n0.votevault(p["txid"], "no")   # 65
        self.mine(p["end_height"] - n0.getblockcount() + 1, relay=True)
        v = n0.getvaultvote("^DAO")["proposal"]
        assert_equal((v["yes"], v["no"], v["passed"], v["executable"]), (30, 65, False, False))
        assert_raises_rpc_error(-26, "bad-vault-execute", n0.executevaultaction, "^DAO", action)
        self.check_supply()

    def test_reorg(self):
        n0, n1 = self.nodes[0:2]
        self.log.info("Reorganisations: back over every kind of vault block, and forward again")
        tip = n0.getblockcount()
        digest = self.same_state()
        target = n0.getblockhash(self.info("^ACME")["mint_height"])  # the first vault block
        n0.invalidateblock(target)
        assert n0.getblockcount() < tip
        assert_equal(n0.listvaults(), [])
        assert_equal(n0.getvaultsupply()["escrow"], 0)
        n0.reconsiderblock(target)
        wait_until(lambda: n0.getblockcount() == tip, err_msg="back at the tip", timeout=120)
        assert_equal(self.digest(), digest)
        # A competing branch: n1 alone mines a longer chain without the last 5 blocks of n0
        self.log.info("A competing branch replaces the last vault blocks")
        n0.topupvault("^ACME", 3)
        self.mine()
        disconnect = n0.getblockhash(n0.getblockcount() - 4)
        for n in self.nodes[0:2]:
            n.invalidateblock(disconnect)
        n1.generate(8)
        for n in self.nodes[0:2]:
            n.reconsiderblock(disconnect)
        sync_blocks(self.live)
        assert_equal(self.digest(n0), self.digest(n1))
        self.check_supply_loose()

        # -checkmempool=1 rechecks the whole mempool under the vault rules after every change, the reorg included
        self.log.info("Vault operations wait in the mempool through a reorg (-checkmempool=1)")
        top = n0.topupvault("^DAO", 1)
        self.mine()
        melt = n0.meltvault("^ACME", 1)["txid"]
        sync_mempools(self.live)
        tip = n0.getbestblockhash()
        for n in self.nodes[0:2]:
            n.invalidateblock(tip)
        for n in self.nodes[0:2]:
            assert_equal(sorted(n.getrawmempool()), sorted([top, melt]))
            assert_equal(n.getvaultinfo("^DAO")["pending_txid"], top)
            assert_equal(n.getvaultinfo("^ACME")["pending_txid"], melt)
        for n in self.nodes[0:2]:
            n.reconsiderblock(tip)
        sync_blocks(self.live)
        for n in self.nodes[0:2]:
            assert_equal(n.getrawmempool(), [melt])
        self.mine()
        assert_equal(n0.getrawmempool(), [])
        assert_equal(self.digest(n0), self.digest(n1))
        self.check_supply_loose()

    def check_supply_loose(self):
        # After the reorganisation the lost coins are the same; the subsidy sum restarts from the tip
        self.supply_at = (self.supply(), self.nodes[0].getblockcount())

    def test_restart(self):
        n0, n1 = self.nodes[0:2]
        self.log.info("Restart, -reindex, -checklevel=4")
        digest = self.same_state()
        # The blocks carry the mocked time of the test: a restarted node needs it too, or it refuses them as too new
        mock = ["-mocktime=%d" % (n0.getblockheader(n0.getbestblockhash())["time"] + 60)]
        self.restart_node(0, self.extra_args[0] + mock)
        assert_equal(self.digest(n0), digest)
        self.restart_node(1, self.extra_args[1] + mock + ["-reindex"])
        wait_until(lambda: self.nodes[1].getblockcount() == self.nodes[0].getblockcount(), err_msg="reindex caught up", timeout=300)
        assert_equal(self.digest(self.nodes[1]), digest)
        self.restart_node(0, self.extra_args[0] + mock + ["-checklevel=4", "-checkblocks=400"])
        assert_equal(self.digest(self.nodes[0]), digest)
        connect_nodes_bi(self.nodes, 0, 1)
        self.live = self.nodes[0:2]
        self.same_state()

    def run_test(self):
        self.used = set()
        self.live = self.nodes
        self.test_before_activation()
        self.test_activation()
        self.test_issue()
        self.test_decisions()
        self.test_melt_unmelt_remint()
        self.test_interest()
        self.test_votes()
        self.test_reorg()
        self.test_restart()


if __name__ == '__main__':
    VaultAssetsTest().main()
