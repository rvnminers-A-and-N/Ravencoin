#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Mineable assets (RavenProject/Ravencoin issue #1120), part of the assets_v2 deployment.

node0  upgraded miner, asset index
node1  assets_v2 never starts (follows the 4.8.0 coinbase rules)

Covers: registration refused before activation; activation; registration refusals (no owner token,
burn too small, bad parameters, plain issue of an "&" name); a registration; payout
blocks paying the miner and the owner token's address; node1 refusing the first block with a mineable
output; the fund share following the owner token when it is transferred (and back after a reorg of the
transfer); the supply RPC (getmineableinfo, getassetdata); a pool claiming through getblocktemplate with
its own coinbase; unclaimed payouts rolling over; claims of exactly min(backlog, 10) payouts, in any block; a backlog
drained over several blocks, reorged half way and drained again; completion at the full quantity; the fund share of a
backlog; the per-block claim cap (miner, getblocktemplate and consensus); spending mined units after
coinbase maturity; a reorg over the registration; the registry surviving a restart.
"""

from io import BytesIO
import time

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, disconnect_nodes, set_node_times, wait_until, Decimal
from test_framework.messages import COIN, CBlock, CTransaction
from test_framework.mineable import burn_address, payload, pool_block, transfer_suffix

NEVER = 4102444800
NAME = "&MYCOIN"
ROOT = "MYCOIN"


class MineableAssetsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.start = int(time.time()) + 3600
        self.extra_args = [["-assetindex", "-bypassdownload", "-vbparams=assets_v2:%d:999999999999" % self.start],
                           ["-assetindex", "-vbparams=assets_v2:%d:%d" % (NEVER, NEVER + 1)]]

    def status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"]

    def registration(self, total, per_block, interval, units=0, fund=0, burn=None, with_owner=True, root=ROOT):
        """Build and sign a registration with node0's wallet. Returns (hex, fund_address)."""
        n0 = self.nodes[0]
        info = n0.mineableregistrationscript("&" + root, total, per_block, interval, units, fund)
        assert_equal(info["burn_address"], burn_address("n1issueMineabLeAsset"))
        assert_equal(info["owner_tokens"], [root + "!"])
        assert_equal(info["data"], payload("&" + root, total * COIN, per_block * COIN, interval, units, fund * COIN).hex())
        burn = info["cost"] if burn is None else burn
        fund_address = n0.getnewaddress()
        inputs, outputs = [], {}
        if with_owner:
            owner = n0.listmyassets(root + "!", True)[root + "!"]["outpoints"][0]
            inputs.append({"txid": owner["txid"], "vout": owner["vout"]})
            outputs[fund_address] = {"transfer": {root + "!": 1}}
        rvn = [u for u in n0.listunspent() if u["amount"] > burn + 1][0]
        inputs.append({"txid": rvn["txid"], "vout": rvn["vout"]})
        outputs[info["burn_address"]] = burn
        outputs[n0.getnewaddress()] = rvn["amount"] - burn - Decimal("0.01")
        outputs["data"] = info["data"]
        signed = n0.signrawtransaction(n0.createrawtransaction(inputs, outputs))
        assert_equal(signed["complete"], True)
        return signed["hex"], fund_address

    def coinbase_assets(self, node, height):
        block = node.getblock(node.getblockhash(height), 2)
        out = []
        for vout in block["tx"][0]["vout"]:
            if "asset" in vout["scriptPubKey"]:
                out.append((vout["scriptPubKey"]["addresses"][0], vout["scriptPubKey"]["asset"]["name"], vout["scriptPubKey"]["asset"]["amount"]))
        return out

    def mine_until_due(self, node, name):
        """Mine until the next block is one at which a payout of name matures"""
        while node.getmineableinfo(name)["next_payout_height"] != node.getblockcount() + 1:
            node.generate(1)

    def pool_claims(self, node):
        return node.getblocktemplate()["mineable"]["claims"]

    def scaled(self, claim, payouts):
        """The claim as if it were for a different number of payouts"""
        out = dict(claim)
        miner, fund = claim["miner_amount"] // claim["payouts"] * payouts, claim["fund_amount"] // claim["payouts"] * payouts
        out["miner_script_suffix"] = transfer_suffix(claim["asset"], miner).hex()
        if fund:
            out["fund_script"] = claim["fund_script"][:50] + transfer_suffix(claim["asset"], fund).hex()
        return out

    def owner_without_destination(self, pool_address):
        n0 = self.nodes[0]
        self.log.info("The owner token on a script that is no destination: the fund share stays, and follows it when it moves on")
        n0.issue("ODD", 1)
        n0.generate(1)
        raw, first = self.registration(10000, 100, 1, 0, 10, root="ODD")
        n0.sendrawtransaction(raw)
        n0.generate(1)

        def token():
            txid, n = n0.getmineableinfo("&ODD")["owner_outpoint"].split(":")
            return txid, int(n)

        def send_token(script=None, address=None):
            """A transaction that moves the token; signed unless the token is on the script anyone can spend"""
            txid, n = token()
            rvn = [u for u in n0.listunspent() if u["amount"] > 1][0]
            placeholder = address or n0.getnewaddress()
            raw = n0.createrawtransaction([{"txid": txid, "vout": n}, {"txid": rvn["txid"], "vout": rvn["vout"]}],
                                          {placeholder: {"transfer": {"ODD!": 1}}, n0.getnewaddress(): rvn["amount"] - Decimal("0.1")})
            if script:
                # Same length, so only these bytes change
                old = n0.validateaddress(placeholder)["scriptPubKey"]
                assert_equal((len(old), raw.count(old)), (len(script), 1))
                raw = raw.replace(old, script)
            return n0.signrawtransaction(raw)

        def mine(signed):
            """In a block without claims, not through the mempool: a move to such a script is not standard"""
            block = CBlock()
            block.deserialize(BytesIO(bytes.fromhex(pool_block(n0, [], pool_address))))
            tx = CTransaction()
            tx.deserialize(BytesIO(bytes.fromhex(signed["hex"])))
            tx.rehash()
            block.vtx.append(tx)
            block.hashMerkleRoot = block.calc_merkle_root()
            block.solve()
            assert_equal(n0.submitblock(block.serialize().hex()), None)
            return n0.getbestblockhash(), tx.hash

        odd = "51" + "61" * 24  # OP_TRUE and no-ops: anyone can spend it
        signed = send_token(script=odd)
        away_block, away_tx = mine(signed)
        info = n0.getmineableinfo("&ODD")
        assert_equal((info["fund_address"], info["owner_outpoint"]), (first, away_tx + ":0"))
        n0.generate(1)
        assert any(o[0] == first and o[1] == "&ODD" for o in self.coinbase_assets(n0, n0.getblockcount()))

        second = n0.getnewaddress()
        back_block, back_tx = mine(send_token(address=second))
        info = n0.getmineableinfo("&ODD")
        assert_equal((info["fund_address"], info["owner_outpoint"]), (second, back_tx + ":0"))
        n0.generate(1)
        assert any(o[0] == second and o[1] == "&ODD" for o in self.coinbase_assets(n0, n0.getblockcount()))
        tip = n0.getbestblockhash()
        after = n0.getmineableinfo("&ODD")

        self.log.info("... over a reorg of each move, a restart, -checklevel=4 and -reindex")
        n0.invalidateblock(back_block)
        info = n0.getmineableinfo("&ODD")
        assert_equal((info["fund_address"], info["owner_outpoint"]), (first, away_tx + ":0"))
        n0.invalidateblock(away_block)
        info = n0.getmineableinfo("&ODD")
        assert_equal(info["fund_address"], first)
        assert info["owner_outpoint"] != away_tx + ":0"
        n0.reconsiderblock(away_block)
        n0.reconsiderblock(back_block)
        assert_equal(n0.getbestblockhash(), tip)
        assert_equal(n0.getmineableinfo("&ODD"), after)
        args = self.extra_args[0] + ["-mocktime=%d" % (self.mocktime_now + 3600)]
        for extra in ([], ["-checklevel=4", "-checkblocks=20"], ["-reindex"]):
            self.restart_node(0, args + extra)
            wait_until(lambda: self.nodes[0].getbestblockhash() == tip, err_msg="tip after %s" % extra, timeout=300)
            assert_equal(self.nodes[0].getmineableinfo("&ODD"), after)
        # Complete it, so that it is out of the way of what follows
        while not n0.getmineableinfo("&ODD")["complete"]:
            n0.generate(1)

    def run_test(self):
        n0, n1 = self.nodes

        self.log.info("Assets and the coinbase asset rule active, assets_v2 not yet")
        n0.generate(432)
        while n0.getblockchaininfo()["bip9_softforks"]["coinbase"]["status"] != "active":
            n0.generate(100)
        self.sync_all()
        assert_equal(self.status(n0), "defined")
        n0.issue(ROOT, 1000)
        n0.generate(1)
        self.sync_all()
        assert "mineable" not in n0.getblocktemplate()

        self.log.info("Before activation a registration is not accepted")
        raw, _ = self.registration(1000, 100, 5, 0, 10)
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, raw)

        self.log.info("Activate assets_v2")
        mocktime = self.start + 60
        for _ in range(8):
            set_node_times(self.nodes, mocktime)
            n0.generate(144)
            mocktime += 144
            if self.status(n0) == "active":
                break
        self.sync_all()
        assert_equal(self.status(n0), "active")
        assert_equal(self.status(n1), "defined")
        assert_equal(n0.getblocktemplate()["mineable"], {"claim_limit": 16, "bases": ["pubkeyhash", "scripthash", "assetauth"], "claims": []})

        self.mocktime_now = mocktime

        self.log.info("Refusals")
        assert_raises_rpc_error(-8, "bad-mineable-total-not-multiple-of-per-block", n0.mineableregistrationscript, NAME, 1000, 300, 5)
        assert_raises_rpc_error(-8, "bad-mineable-interval", n0.mineableregistrationscript, NAME, 1000, 100, 10081)
        assert_raises_rpc_error(-8, "bad-mineable-fund-amount", n0.mineableregistrationscript, NAME, 1000, 100, 5, 0, 100)
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.mineableregistrationscript, "MYCOIN", 1000, 100, 5)
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.mineableregistrationscript, "&MYCOIN#TAG", 1000, 100, 5)
        assert_raises_rpc_error(-8, "bad-mineable-units", n0.mineableregistrationscript, NAME, 1000, 100, 5, 256)
        raw, _ = self.registration(1000, 100, 5, 0, 10, with_owner=False)
        assert_raises_rpc_error(-26, "bad-mineable-missing-owner-token", n0.sendrawtransaction, raw)
        raw, _ = self.registration(1000, 100, 5, 0, 10, burn=499)
        assert_raises_rpc_error(-26, "bad-mineable-burn-amount", n0.sendrawtransaction, raw)
        assert_raises_rpc_error(None, "mineable", n0.issue, NAME, 1000)

        self.log.info("Register %s: 1000 total, 100 per payout, every 5 blocks, 10 to the fund" % NAME)
        raw, fund_address = self.registration(1000, 100, 5, 0, 10)
        n0.sendrawtransaction(raw)
        start = n0.getblockcount() + 1
        reg_block = n0.generate(1)[0]
        info = n0.getmineableinfo(NAME)
        assert_equal(info["start_height"], start)
        assert_equal(info["last_height"], start + 50)
        assert_equal(info["fund_address"], fund_address)
        assert_equal(info["minted"], 0)
        assert_equal(info["remaining"], 1000)
        assert_equal(n0.getassetdata(NAME)["name"], NAME)
        raw2, _ = self.registration(1000, 100, 5, 0, 10)
        assert_raises_rpc_error(-26, "bad-mineable-already-exists", n0.sendrawtransaction, raw2)

        self.log.info("node1 (rules without assets_v2) refuses the first block with a mineable output")
        n0.generate(5)
        time.sleep(2)
        assert n1.getblockcount() < n0.getblockcount()
        disconnect_nodes(n0, 1)

        self.log.info("Blocks with a payout due pay the miner and the owner token's address; other blocks pay nothing")
        n0.generate(5)  # second payout at start + 10
        for h in range(start, start + 11):
            outs = self.coinbase_assets(n0, h)
            if h in (start + 5, start + 10):
                assert_equal(sorted(o[2] for o in outs), [10, 90])
                assert (fund_address, NAME, 10) in outs
            else:
                assert_equal(outs, [])
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 200)
        assert_equal(info["payouts_claimed"], 2)
        assert_equal(info["payouts_matured"], 2)
        assert_equal(info["backlog"], 0)
        assert_equal(info["remaining"], 800)
        assert_equal(n0.getassetdata(NAME)["amount"], 200)

        self.log.info("The fund share follows the owner token")
        self.mine_until_due(n0, NAME)
        buyer = n0.getnewaddress()
        n0.transfer(ROOT + "!", 1, buyer)
        sale_height = n0.getblockcount() + 1
        sale_block = n0.generate(1)[0]
        # The payout in the same block still pays where the token was before the block
        assert (fund_address, NAME, 10) in self.coinbase_assets(n0, sale_height)
        assert_equal(n0.getmineableinfo(NAME)["fund_address"], buyer)
        n0.generate(5)
        assert (buyer, NAME, 10) in self.coinbase_assets(n0, sale_height + 5)
        assert_equal(n0.listassetbalancesbyaddress(buyer)[NAME], 10)
        self.log.info("... and moves back if the transfer is reorged out")
        tip = n0.getbestblockhash()
        n0.invalidateblock(sale_block)
        assert_equal(n0.getmineableinfo(NAME)["fund_address"], fund_address)
        assert_equal(n0.getmineableinfo(NAME)["minted"], 200)
        n0.reconsiderblock(sale_block)
        assert_equal(n0.getbestblockhash(), tip)
        assert_equal(n0.getmineableinfo(NAME)["fund_address"], buyer)
        assert_equal(n0.getmineableinfo(NAME)["minted"], 400)

        self.log.info("A pool does not claim (its own coinbase): the payout rolls over")
        pool_address = n0.getnewaddress()
        self.mine_until_due(n0, NAME)
        claims = self.pool_claims(n0)
        assert_equal(len(claims), 1)
        claim = claims[0]
        assert_equal(claim["asset"], NAME)
        assert_equal(claim["payouts"], 1)
        assert_equal(claim["backlog"], 1)
        assert_equal(claim["miner_amount"], 90 * COIN)
        assert_equal(claim["fund_amount"], 10 * COIN)
        assert_equal(claim["fund_address"], buyer)
        assert_equal(claim["units"], 0)
        assert_equal(claim["selected"], True)
        assert_equal(claim["miner_script_suffix"], transfer_suffix(NAME, 90 * COIN).hex())
        assert_equal(claim["fund_script"], n0.validateaddress(buyer)["scriptPubKey"] + transfer_suffix(NAME, 10 * COIN).hex())
        assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 400)
        assert_equal(info["payouts_matured"], 5)
        assert_equal(info["backlog"], 1)
        assert_equal(info["claimable_amount"], 100)
        assert_equal(info["remaining"], 600)

        self.log.info("A pool claims it through getblocktemplate, in the next block, off the schedule")
        claims = self.pool_claims(n0)
        # An incomplete claim (fund output left out) is refused
        incomplete = [dict(claims[0], fund_amount=0)]
        assert_equal(n0.submitblock(pool_block(n0, incomplete, pool_address)), "bad-cb-mineable-incomplete")
        assert_equal(n0.submitblock(pool_block(n0, claims, pool_address)), None)
        outs = self.coinbase_assets(n0, n0.getblockcount())
        assert (pool_address, NAME, 90) in outs
        assert (buyer, NAME, 10) in outs
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 500)
        assert_equal(info["backlog"], 0)
        # Claimed once: the same claim again is refused
        assert_equal(n0.submitblock(pool_block(n0, claims, pool_address)), "bad-cb-mineable-no-backlog")

        self.log.info("Nobody claims to the end; the backlog does not expire, and the owner token is sold meanwhile")
        while n0.getblockcount() < start + 60:
            assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        info = n0.getmineableinfo(NAME)
        assert_equal(info["next_payout_height"], -1)
        assert_equal(info["backlog"], 5)
        assert_equal(info["complete"], False)
        seller, buyer = buyer, n0.getnewaddress()
        n0.transfer(ROOT + "!", 1, buyer)
        tmpl = n0.getblocktemplate()
        assert_equal(tmpl["mineable"]["claims"][0]["fund_address"], seller)  # as of the parent block
        n0.generate(1)  # claims all 5
        outs = self.coinbase_assets(n0, n0.getblockcount())
        assert_equal(sorted(o[2] for o in outs), [50, 450])
        assert (seller, NAME, 50) in outs
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 1000)
        assert_equal(info["remaining"], 0)
        assert_equal(info["backlog"], 0)
        assert_equal(info["complete"], True)
        assert_equal(n0.getassetdata(NAME)["amount"], 1000)
        for h in range(n0.getblockcount() + 1, n0.getblockcount() + 4):
            n0.generate(1)
            assert_equal(self.coinbase_assets(n0, h), [])

        self.log.info("Drain a backlog of 25 over several blocks: 10 per claim, exactly")
        n0.issue("DRAIN", 1)
        n0.generate(1)
        raw, drain_owner = self.registration(2500, 100, 1, 0, 10, root="DRAIN")
        n0.sendrawtransaction(raw)
        n0.generate(1)
        assert_equal(n0.getmineableinfo("&DRAIN")["backlog"], 1)
        for backlog in range(1, 12):
            claims = self.pool_claims(n0)
            assert_equal((claims[0]["backlog"], claims[0]["payouts"]), (backlog, min(backlog, 10)))
            # One payout more or less than the rule is refused, also at the boundary (9, 10, 11)
            assert_equal(n0.submitblock(pool_block(n0, [self.scaled(claims[0], claims[0]["payouts"] + 1)], pool_address)), "bad-cb-mineable-amounts")
            if backlog > 1:
                assert_equal(n0.submitblock(pool_block(n0, [self.scaled(claims[0], claims[0]["payouts"] - 1)], pool_address)), "bad-cb-mineable-amounts")
            # Two claims of one asset in a block are refused
            assert_equal(n0.submitblock(pool_block(n0, [claims[0], claims[0]], pool_address)), "bad-cb-mineable-amounts")
            assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        while n0.getmineableinfo("&DRAIN")["backlog"] < 25:
            assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        for _ in range(3):  # past the end
            assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        assert_equal(n0.getmineableinfo("&DRAIN")["backlog"], 25)
        drain_blocks = []
        for minted, backlog, claimable in ((1000, 15, 10), (2000, 5, 5), (2500, 0, 0)):
            drain_blocks += n0.generate(1)
            assert_equal(n0.listassetbalancesbyaddress(drain_owner)["&DRAIN"], minted // 10)
            info = n0.getmineableinfo("&DRAIN")
            assert_equal((info["minted"], info["backlog"], info["claimable"]), (minted, backlog, claimable))
            if minted == 1000:
                self.log.info("Restart, -checklevel=4 and -reindex in the middle of a drain")
                before = n0.listmineableassets()
                tip_hash = n0.getbestblockhash()
                for extra in ([], ["-checklevel=4", "-checkblocks=20"], ["-reindex"]):
                    self.restart_node(0, self.extra_args[0] + ["-mocktime=%d" % (mocktime + 3600)] + extra)
                    n0 = self.nodes[0]
                    wait_until(lambda: self.nodes[0].getbestblockhash() == tip_hash, err_msg="tip after %s" % extra, timeout=300)
                    assert_equal(n0.listmineableassets(), before)
        assert_equal(n0.getmineableinfo("&DRAIN")["complete"], True)

        self.log.info("Reorg across partial drains")
        n0.invalidateblock(drain_blocks[2])
        assert_equal(n0.getmineableinfo("&DRAIN")["minted"], 2000)
        n0.invalidateblock(drain_blocks[1])
        assert_equal(n0.getmineableinfo("&DRAIN")["minted"], 1000)
        assert_equal(n0.getmineableinfo("&DRAIN")["backlog"], 15)
        # The new branch claims later, and ends with the same quantity
        assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        assert_equal(n0.submitblock(pool_block(n0, [], pool_address)), None)
        n0.generate(1)
        assert_equal(n0.getmineableinfo("&DRAIN")["minted"], 2000)
        n0.generate(1)
        info = n0.getmineableinfo("&DRAIN")
        assert_equal((info["minted"], info["complete"], info["backlog"]), (2500, True, 0))
        assert_equal(n0.getassetdata("&DRAIN")["amount"], 2500)
        assert_equal(n0.listassetbalancesbyaddress(drain_owner)["&DRAIN"], 250)
        for block in drain_blocks[1:]:
            n0.reconsiderblock(block)
        assert_equal(n0.getmineableinfo("&DRAIN")["minted"], 2500)

        self.owner_without_destination(pool_address)

        self.log.info("Mined units are spendable after coinbase maturity")
        n0.generate(100)
        dest = n0.getnewaddress()
        n0.transfer(NAME, 50, dest)
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(dest)[NAME], 50)

        self.log.info("Per-block cap: 17 assets due every block")
        roots = ["CAP%s" % chr(ord("A") + i) for i in range(17)]
        for root in roots:
            n0.issue(root, 1)
        n0.generate(1)
        for root in roots:
            raw, _ = self.registration(500, 1, 1, 0, 0, root=root)
            n0.sendrawtransaction(raw)
            n0.generate(1)
        due = n0.getblocktemplate()["mineable"]
        assert_equal(due["claim_limit"], 16)
        assert_equal(len(due["claims"]), 17)
        n0.generate(1)
        claimed = set(o[1] for o in self.coinbase_assets(n0, n0.getblockcount()))
        assert_equal(len(claimed), 16)
        assert_equal(claimed, set(c["asset"] for c in due["claims"] if c["selected"]))
        claims = n0.getblocktemplate()["mineable"]["claims"]
        left_out = [c for c in claims if c["backlog"] == 2]  # what the node could not fit in the last block
        assert_equal(len(left_out), 1)
        assert_equal(n0.submitblock(pool_block(n0, claims, pool_address)), "bad-cb-mineable-too-many-claims")
        chosen = [c for c in claims if c["asset"] != left_out[0]["asset"]]
        assert_equal(n0.submitblock(pool_block(n0, chosen, pool_address)), None)
        claimed = set(o[1] for o in self.coinbase_assets(n0, n0.getblockcount()))
        assert_equal(claimed, set(c["asset"] for c in chosen))
        # Over the cap costs time, not units: the one left out twice now has a claim of 3 payouts, and the node's
        # rotation lets nobody fall behind
        claim = [c for c in self.pool_claims(n0) if c["asset"] == left_out[0]["asset"]][0]
        assert_equal((claim["backlog"], claim["payouts"]), (3, 3))
        n0.generate(34)
        for c in self.pool_claims(n0):
            assert c["backlog"] <= 3, c

        self.log.info("Reorg over the registration removes the schedule and the asset")
        n0.invalidateblock(reg_block)
        assert_raises_rpc_error(-8, "No mineable asset", n0.getmineableinfo, NAME)
        n0.reconsiderblock(reg_block)
        assert_equal(n0.getmineableinfo(NAME)["start_height"], start)
        assert_equal(n0.getmineableinfo(NAME)["minted"], 1000)

        self.log.info("The registry survives a restart")
        before = n0.listmineableassets()
        tip_hash = n0.getbestblockhash()
        clock = "-mocktime=%d" % (mocktime + 3600)
        self.restart_node(0, self.extra_args[0] + [clock])
        assert_equal(self.nodes[0].listmineableassets(), before)
        assert_equal(len(before), 20)
        assert_equal(self.nodes[0].getmineableinfo(NAME)["fund_address"], buyer)

        self.log.info("Startup block checks reconnect recent blocks against the registry rebuilt from undo data")
        self.restart_node(0, self.extra_args[0] + [clock, "-checklevel=4", "-checkblocks=20"])
        assert_equal(self.nodes[0].listmineableassets(), before)

        self.log.info("-reindex rebuilds the registry")
        self.restart_node(0, self.extra_args[0] + ["-reindex", clock])
        wait_until(lambda: self.nodes[0].getbestblockhash() == tip_hash, err_msg="reindex did not reach the tip", timeout=120)
        assert_equal(self.nodes[0].listmineableassets(), before)


if __name__ == '__main__':
    MineableAssetsTest().main()
