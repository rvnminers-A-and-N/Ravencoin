#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""fee_split: asset fees split between burn, a future-miner pool and a community fund. docs/proposals/fee-split.md

Nodes:
  node0  wallet, miner, proposer
  node1  second wallet (votes no; holds old coins)
  node2  fee_split never starts: the rules without it

Covers: before activation (nothing split, payloads refused by the mempool and lost as plain OP_RETURN data, RPCs refused,
coinbase limit unchanged), the activation boundary, an issue fee split 50/30/20, the pool paid out over N blocks through
the coinbase (getblocktemplate's coinbasevalue), an unclaimed payout going back to the pool, a fund proposal passing with
coin-age ballots and paying after the objection delay, the per-period cap, a miner veto, a rejected proposal (quorum),
reorganisations undoing each kind of block (state hash compared with the recorded one), restart and -reindex, and that a
node without the deployment follows until the first block whose coinbase claims a payout.
"""

import time
from decimal import Decimal

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTransaction, CTxOut, from_hex, to_hex
from test_framework.mininode import COutPoint, CTxIn
from test_framework.script import CScript
from test_framework.test_framework import RavenTestFramework
from test_framework.util import (assert_equal, assert_raises_rpc_error, bytes_to_hex_str, connect_nodes_bi, hex_str_to_bytes,
                                 set_node_times, sync_blocks, sync_mempools, wait_until)

NEVER = 4102444800
COIN = 100000000
WINDOW = 144
NOT_ACTIVE = (-32600, "fee_split is not active")
N = 10            # regtest nFeePoolReleaseBlocks
VOTE, OBJECTION, EXECUTE, CAP_PERIOD = 20, 10, 30, 50


def sat(x):
    return int(Decimal(str(x)) * COIN)


def push(data):
    return bytes([len(data)]) + data if len(data) < 76 else b"\x4c" + bytes([len(data)]) + data


def subsidy(height):
    return (5000 * COIN) >> (height // 150)


def payout(pool):
    return 0 if pool <= 0 else -(-pool // N)


class FeeSplitTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        # fee_split starts an hour from now, so that the assets (active at 432) come first and an issue fee before it can be checked
        self.start = int(time.time()) + 3600
        vb = "-vbparams=fee_split:%d:999999999999" % self.start
        common = ["-fallbackfee=0.0001", "-acceptnonstdtxn=0", "-checkmempool=1", vb]
        self.extra_args = [common + ["-txindex"], common, ["-vbparams=fee_split:%d:%d" % (NEVER, NEVER + 1)]]
        self.active_at = 10**9

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 0, 2)
        self.sync_all()

    # ---- helpers

    def mine(self, n=1, nodes=None):
        nodes = nodes or self.live
        hashes = []
        while len(hashes) < n:
            # one at a time once fee_split is near, so that the state hash of every height is recorded
            step = 1 if self.nodes[0].getblockcount() >= self.active_at - 3 else min(100, n - len(hashes))
            hashes += self.nodes[0].generate(step)
            self.record()
        sync_blocks(nodes)
        return hashes

    def record(self):
        n0 = self.nodes[0]
        self.hashes[n0.getblockcount()] = (n0.getbestblockhash(), n0.getfeesplitinfo()["state_hash"])

    def info(self, node=None):
        return (node or self.nodes[0]).getfeesplitinfo()

    def coinbase_value(self, height, node=None):
        node = node or self.nodes[0]
        block = node.getblock(node.getblockhash(height), 2)
        return sum(sat(o["value"]) for o in block["tx"][0]["vout"])

    def fees_of_block(self, height):
        n0 = self.nodes[0]
        block = n0.getblock(n0.getblockhash(height), 2)
        total = 0
        for tx in block["tx"][1:]:
            vin = sum(sat(n0.getrawtransaction(i["txid"], True)["vout"][i["vout"]]["value"]) for i in tx["vin"])
            release = 0
            for o in tx["vout"]:
                f = o["scriptPubKey"].get("fund")
                if f and f["op"] == "execute":
                    release = sat(f["amount"])
            total += vin + release - sum(sat(o["value"]) for o in tx["vout"])
        return total

    def submit(self, txs=(), coinbase_value=None):
        n0 = self.nodes[0]
        height = n0.getblockcount() + 1
        template = n0.getblocktemplate()
        cb = create_coinbase(height)
        if coinbase_value is not None:
            cb.vout[0].nValue = coinbase_value
            cb.rehash()
        block = create_block(int(n0.getbestblockhash(), 16), cb, template["curtime"] + 1)
        block.nVersion = template["version"]
        block.nBits = int(template["bits"], 16)
        for hextx in txs:
            block.vtx.append(from_hex(CTransaction(), hextx))
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return n0.submitblock(bytes_to_hex_str(block.serialize(True)))

    def raw_payload_tx(self, payload, value=0):
        n0 = self.nodes[0]
        u = [x for x in n0.listunspent() if x["amount"] > 20][0]
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(int(u["txid"], 16), u["vout"]), b"", 0xffffffff))
        change = hex_str_to_bytes(n0.validateaddress(n0.getnewaddress())["scriptPubKey"])
        tx.vout.append(CTxOut(sat(u["amount"]) - value - COIN // 10, CScript(change)))
        tx.vout.append(CTxOut(value, CScript(b"\x6a" + push(payload))))
        signed = n0.signrawtransaction(to_hex(tx))
        assert signed["complete"]
        return signed["hex"]

    def status(self, txid):
        return self.nodes[0].getfundproposal(txid)["status"]

    def mine_until(self, height):
        left = height - self.nodes[0].getblockcount()
        if left > 0:
            self.mine(left)

    # ---- tests

    def test_before_activation(self):
        n0, n1 = self.nodes[0], self.nodes[1]
        self.log.info("Before activation: nothing is split, payloads are plain data, RPCs refused")
        self.mine(440)  # assets active from 432
        # node1 gets coins long before any proposal (it votes later with them)
        n0.sendtoaddress(n1.getnewaddress(), 2000)
        n0.issue("PRESPLIT")
        self.mine(1)
        info = self.info()
        assert_equal(info["active"], False)
        assert_equal(info["totals"]["fees"], 0)
        assert_equal(info["pool"]["balance"], 0)
        assert_equal(info["shares"], {"burn": 50.0, "pool": 30.0, "fund": 20.0})
        assert_equal(n0.getfeesplitamounts(500), {"amount": 500, "burn": 250, "pool": 150, "fund": 100})
        assert_raises_rpc_error(*NOT_ACTIVE, n0.createfundproposal, 10, n0.getnewaddress(), "t", "ab" * 32)
        assert_raises_rpc_error(*NOT_ACTIVE, n0.donatefeesplit, "fund", 1)
        # A donation payload by hand: the mempool refuses it; in a block it is an OP_RETURN that loses its coins
        donate = self.raw_payload_tx(b"FND\x01\x05\x01", 5 * COIN)
        assert_raises_rpc_error(-26, "fee-split-not-active", n0.sendrawtransaction, donate)
        assert_equal(self.submit([donate]), None)
        self.record()
        sync_blocks(self.live)
        assert_equal(self.info()["totals"]["donations_fund"], 0)
        # The coinbase may not claim more than subsidy + fees
        h = n0.getblockcount() + 1
        assert_equal(self.submit(coinbase_value=subsidy(h) + 1), "bad-cb-amount")

    def test_activation(self):
        n0 = self.nodes[0]
        mocktime = self.start + 60
        while True:
            set_node_times(self.nodes, mocktime)
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if n0.getblockchaininfo()["bip9_softforks"]["fee_split"]["status"] == "locked_in":
                break
            self.mine(left)
            mocktime += left
        self.mocktime = mocktime
        self.active_at = n0.getblockcount() + left + 1
        self.log.info("Activation at %d" % self.active_at)
        self.mine_until(self.active_at - 2)
        assert_equal(self.info()["active"], False)
        self.mine(1)
        assert_equal(self.info()["active"], True)  # for the next block, active_at
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["fee_split"]["status"], "active")
        assert_equal(self.nodes[2].getblockchaininfo()["bip9_softforks"]["fee_split"]["status"], "defined")
        self.mine(1)
        info = self.info()
        assert_equal(info["totals"]["fees"], 0)  # FA-3: nothing from before activation
        assert_equal(info["fund"]["balance"], 0)

    def test_issue_and_pool(self):
        n0 = self.nodes[0]
        self.log.info("An issue fee: 250 burned, 150 to the pool, 100 to the fund; the pool pays ceil(P/%d) per block" % N)
        txid = n0.issue("SPLITME")[0]
        dec = n0.decoderawtransaction(n0.getrawtransaction(txid))
        assert any(sat(o["value"]) == 500 * COIN for o in dec["vout"])
        self.mine(1, nodes=self.nodes[0:2])
        self.split_height = n0.getblockcount()
        info = self.info()
        assert_equal(info["totals"]["fees"], 500)
        assert_equal(info["totals"]["burned"], 250)
        assert_equal(info["totals"]["to_pool"], 150)
        assert_equal(info["totals"]["to_fund"], 100)
        assert_equal(info["pool"]["balance"], 150)
        assert_equal(info["fund"]["balance"], 100)
        # node2 (no fee_split) is still with us: the fee block's own coinbase claims nothing extra
        assert_equal(self.nodes[2].getblockcount(), self.split_height)

        pool = 150 * COIN
        assert_equal(sat(info["pool"]["next_payout"]), payout(pool))
        tmpl = n0.getblocktemplate()
        assert_equal(tmpl["feesplit"]["pool_payout"], payout(pool))
        assert_equal(tmpl["coinbasevalue"], subsidy(n0.getblockcount() + 1) + tmpl["feesplit"]["pool_payout"] + sum(t["fee"] for t in tmpl["transactions"]))
        for _ in range(N + 5):
            p = payout(pool)
            self.mine(1, nodes=self.nodes[0:2])
            h = n0.getblockcount()
            assert_equal(self.coinbase_value(h), subsidy(h) + self.fees_of_block(h) + p)
            pool -= p
            assert_equal(sat(self.info()["pool"]["balance"]), pool)
        assert_equal(sat(self.info()["pool"]["paid"]), 150 * COIN - pool)
        # node2 refused the first block that claimed a payout and stays behind
        assert_equal(self.nodes[2].getblockcount(), self.split_height)
        self.live = self.nodes[0:2]

        self.log.info("A coinbase that leaves the payout unclaimed: it goes back to the pool")
        before = self.info()
        p = payout(sat(before["pool"]["balance"]))
        h = n0.getblockcount() + 1
        assert_equal(self.submit(coinbase_value=subsidy(h)), None)
        self.record()
        sync_blocks(self.live)
        after = self.info()
        assert_equal(sat(after["pool"]["balance"]), sat(before["pool"]["balance"]))
        assert_equal(sat(after["pool"]["returned"]), sat(before["pool"]["returned"]) + p)
        # Claiming more than subsidy + payout is refused
        h = n0.getblockcount() + 1
        p = payout(sat(after["pool"]["balance"]))
        assert_equal(self.submit(coinbase_value=subsidy(h) + p + 1), "bad-cb-amount")

    def test_fund_proposal(self):
        n0, n1 = self.nodes[0], self.nodes[1]
        self.log.info("A proposal passes with coin-age ballots, waits out the objection window, then pays within the cap")
        # Line up: the proposal's block starts a cap period, so that the next period starts inside its payable window
        while (n0.getblockcount() + 1) % CAP_PERIOD != 0:
            self.mine(1)
        fund_before = sat(self.info()["fund"]["balance"])
        payee = n0.getnewaddress()
        amount = 70  # more than this period's cap (50% of the fund at its start)
        r = n0.createfundproposal(amount, payee, "Electrum asset support", "ab" * 32)
        assert_raises_rpc_error(-26, "fund-proposal-in-mempool", n0.createfundproposal, 1, payee, "second", "cd" * 32)
        self.mine(1)
        txid = r["txid"]
        self.prop = txid
        p = n0.getfundproposal(txid)
        hp = p["height"]
        assert_equal(hp % CAP_PERIOD, 0)
        assert_equal(p["status"], "voting")
        assert_equal(p["vote_end"], hp + VOTE)
        assert_equal(p["objection_end"], hp + VOTE + OBJECTION)
        assert_equal(p["execute_end"], hp + VOTE + OBJECTION + EXECUTE)
        assert_equal(sat(self.info()["fund"]["balance"]), fund_before + 10 * COIN)  # the deposit
        dec = n0.decoderawtransaction(n0.getrawtransaction(txid))
        fund_out = [o for o in dec["vout"] if "fund" in o["scriptPubKey"]][0]
        assert_equal(fund_out["scriptPubKey"]["fund"]["op"], "propose")
        assert_equal(fund_out["scriptPubKey"]["fund"]["title"], "Electrum asset support")
        assert_equal(len(n0.listfundproposals("open")), 1)

        # Ballots: node0 yes with its old coins, node1 no with its 2000 (older than the proposal)
        v0 = n0.votefundproposal(txid, "yes")
        v1 = n1.votefundproposal(txid, "no")
        assert sat(v1["weight"]) >= 2000 * COIN
        assert_raises_rpc_error(-6, "no coin created before", n1.votefundproposal, txid, "yes")
        sync_mempools(self.live)
        self.mine(1)
        p = n0.getfundproposal(txid)
        assert_equal(sat(p["yes"]), sat(v0["weight"]))
        assert_equal(sat(p["no"]), sat(v1["weight"]))
        assert p["quorum_met"], p
        self.mine_until(hp + VOTE)
        assert_equal(self.status(txid), "objection")
        assert_equal(n0.getfundproposal(txid)["passed"], True)
        assert_raises_rpc_error(-26, "bad-fund-execute", n0.executefundproposal, txid)
        self.mine_until(hp + VOTE + OBJECTION)
        assert_equal(self.status(txid), "payable")

        self.log.info("The cap: refused in this period, paid in the next")
        fi = n0.getfundinfo()
        assert sat(fi["available"]) < amount * COIN, fi
        assert_raises_rpc_error(-26, "bad-fund-cap", n0.executefundproposal, txid)
        n0.donatefeesplit("fund", 200)
        self.mine(1)
        assert_raises_rpc_error(-26, "bad-fund-cap", n0.executefundproposal, txid)  # the period's base is fixed
        self.mine_until(hp + CAP_PERIOD - 1)
        exec_txid = n0.executefundproposal(txid)
        sync_mempools(self.live)  # -checkmempool: every node's mempool check counts the release as the transaction's input
        self.mine(1)
        self.exec_height = n0.getblockcount()
        assert_equal(self.status(txid), "executed")
        assert_equal(n0.getfundproposal(txid)["executed_height"], self.exec_height)
        assert_equal(n0.getreceivedbyaddress(payee), amount)
        assert_equal(self.info()["fund"]["spent"], amount)
        dec = n0.decoderawtransaction(n0.getrawtransaction(exec_txid))
        assert any(o["scriptPubKey"].get("fund", {}).get("op") == "execute" for o in dec["vout"])
        assert_raises_rpc_error(-26, "bad-fund-execute", n0.executefundproposal, txid)

    def test_veto_and_rejection(self):
        n0, n1 = self.nodes[0], self.nodes[1]
        self.log.info("A miner veto stops a passed proposal; a proposal without quorum is rejected")
        a = n0.createfundproposal(5, n0.getnewaddress(), "Vetoed one", "01" * 32)["txid"]
        self.mine(1)
        b = n1.createfundproposal(5, n1.getnewaddress(), "Too few votes", "02" * 32)["txid"]
        sync_mempools(self.live)
        self.mine(1)
        n0.votefundproposal(a, "yes")
        sync_mempools(self.live)
        self.mine(1)
        # b: no ballot at all
        self.mine(VOTE + 2)
        assert_equal(self.status(b), "rejected")
        assert_equal(n0.getfundproposal(b)["quorum_met"], False)
        pa = n0.getfundproposal(a)
        assert_equal(pa["status"], "objection")
        n0.setfundveto(a, True)
        assert_equal(n0.listfundvetoes(), [a])
        tmpl = n0.getblocktemplate()
        assert_equal(len(tmpl["feesplit"]["veto_scripts"]), 1)
        self.mine_until(pa["objection_end"])
        pa = n0.getfundproposal(a)
        assert pa["vetoes"] >= pa["veto_needed"], pa
        self.mine(1)
        assert_equal(self.status(a), "vetoed")
        n0.setfundveto(a, False)
        assert_equal(n0.listfundvetoes(), [])

    def test_reorg(self):
        n0 = self.nodes[0]
        self.log.info("Reorganisations undo every kind of block: the state hash matches the one recorded at each height")
        tip = n0.getblockcount()
        final = self.hashes[tip][1]
        # Back to just before the execution, then before the first fee
        for target in (self.exec_height - 1, self.split_height - 1):
            gone = n0.getblockhash(target + 1)
            n0.invalidateblock(gone)
            assert_equal(n0.getblockcount(), target)
            assert_equal(self.info()["state_hash"], self.hashes[target][1])
            n0.reconsiderblock(gone)
            assert_equal(n0.getblockcount(), tip)
            assert_equal(self.info()["state_hash"], final)
        # Across the activation
        gone = n0.getblockhash(self.active_at - 1)  # the tip is then active_at - 2: not active for the next block
        n0.invalidateblock(gone)
        assert_equal(self.info()["active"], False)
        assert_equal(self.info()["totals"]["fees"], 0)
        assert_equal(self.info()["state_hash"], self.hashes[self.active_at - 2][1])
        n0.reconsiderblock(gone)
        assert_equal(self.info()["state_hash"], final)
        assert_equal(self.nodes[1].getfeesplitinfo()["state_hash"], final)

    def test_restart(self):
        n0 = self.nodes[0]
        self.log.info("Restart and -reindex give the same state")
        final = self.info()["state_hash"]
        mock = ["-mocktime=%d" % self.mocktime]
        self.restart_node(0, self.extra_args[0] + mock)
        assert_equal(self.info()["state_hash"], final)
        self.restart_node(1, self.extra_args[1] + mock + ["-reindex"])
        wait_until(lambda: self.nodes[1].getblockcount() == n0.getblockcount(), err_msg="reindex caught up", timeout=300)
        assert_equal(self.nodes[1].getfeesplitinfo()["state_hash"], final)
        connect_nodes_bi(self.nodes, 0, 1)

    def run_test(self):
        self.hashes = {}
        self.live = self.nodes
        self.test_before_activation()
        self.test_activation()
        self.test_issue_and_pool()
        self.test_fund_proposal()
        self.test_veto_and_rejection()
        self.test_reorg()
        self.test_restart()


if __name__ == '__main__':
    FeeSplitTest().main()
