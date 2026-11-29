#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Mineable assets (RavenProject/Ravencoin issue #1120), part of the assets_v2 deployment.

node0  upgraded miner, asset index
node1  assets_v2 never starts (follows the 4.8.0 coinbase rules)

Covers: registration refused before activation; activation; registration refusals (no owner token,
burn too small, bad parameters, plain issue of an "&" name, sub-asset names); a registration; issuance
blocks paying the miner and the owner token's address; node1 refusing the first block with a mineable
output; the fund share following the owner token when it is transferred (and back after a reorg of the
transfer); the supply RPC (getmineableinfo, getassetdata); a pool claiming through getblocktemplate with
its own coinbase; a skipped issuance being lost; an incomplete claim refused; the schedule ending at the
total; the per-block claim cap (miner, getblocktemplate and consensus); spending mined units after
coinbase maturity; a reorg over the registration; the registry surviving a restart.
"""

import time

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, disconnect_nodes, set_node_times, wait_until, Decimal, hex_str_to_bytes, bytes_to_hex_str
from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTxOut, COIN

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
        """Mine until the next block is an issuance block of name"""
        while node.getmineableinfo(name)["next_issuance_height"] != node.getblockcount() + 1:
            node.generate(1)

    def pool_block(self, node, claims, pool_address):
        """Build a block the way a pool does: from getblocktemplate, with its own coinbase and no transactions"""
        tmpl = node.getblocktemplate()
        pool_script = node.validateaddress(pool_address)["scriptPubKey"]
        coinbase = create_coinbase(tmpl["height"])
        subsidy = tmpl["coinbasevalue"] - sum(t["fee"] for t in tmpl["transactions"])
        coinbase.vout = [CTxOut(subsidy, hex_str_to_bytes(pool_script))]
        for claim in claims:
            coinbase.vout.append(CTxOut(0, hex_str_to_bytes(pool_script + claim["miner_script_suffix"])))
            if claim["fund_amount"] > 0:
                coinbase.vout.append(CTxOut(0, hex_str_to_bytes(claim["fund_script"])))
        coinbase.rehash()
        block = create_block(int(tmpl["previousblockhash"], 16), coinbase, tmpl["curtime"])
        block.nVersion = tmpl["version"]
        block.nBits = int(tmpl["bits"], 16)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return bytes_to_hex_str(block.serialize())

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
        assert_raises_rpc_error(-26, "mineable-assets-not-active", n0.sendrawtransaction, raw)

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
        assert_equal(n0.getblocktemplate()["mineable"], {"claim_limit": 16, "claims": []})

        self.log.info("Refusals")
        assert_raises_rpc_error(-8, "bad-mineable-total-not-multiple-of-per-block", n0.mineableregistrationscript, NAME, 1000, 300, 5)
        assert_raises_rpc_error(-8, "bad-mineable-interval", n0.mineableregistrationscript, NAME, 1000, 100, 10081)
        assert_raises_rpc_error(-8, "bad-mineable-fund-amount", n0.mineableregistrationscript, NAME, 1000, 100, 5, 0, 100)
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.mineableregistrationscript, "MYCOIN", 1000, 100, 5)
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.mineableregistrationscript, "&MYCOIN/SUB", 1000, 100, 5)
        raw, _ = self.registration(1000, 100, 5, 0, 10, with_owner=False)
        assert_raises_rpc_error(-26, "bad-mineable-missing-owner-token", n0.sendrawtransaction, raw)
        raw, _ = self.registration(1000, 100, 5, 0, 10, burn=499)
        assert_raises_rpc_error(-26, "bad-mineable-burn-amount", n0.sendrawtransaction, raw)
        assert_raises_rpc_error(None, "mineable", n0.issue, NAME, 1000)

        self.log.info("Register %s: 1000 total, 100 per issuance block, every 5 blocks, 10 to the fund" % NAME)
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

        self.log.info("Issuance blocks pay the miner and the owner token's address; other blocks pay nothing")
        n0.generate(5)  # second issuance at start + 10
        for h in range(start, start + 11):
            outs = self.coinbase_assets(n0, h)
            if h in (start + 5, start + 10):
                assert_equal(sorted(o[2] for o in outs), [10, 90])
                assert (fund_address, NAME, 10) in outs
            else:
                assert_equal(outs, [])
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 200)
        assert_equal(info["claimed_blocks"], 2)
        assert_equal(info["skipped"], 0)
        assert_equal(info["remaining"], 800)
        assert_equal(n0.getassetdata(NAME)["amount"], 200)

        self.log.info("The fund share follows the owner token")
        self.mine_until_due(n0, NAME)
        buyer = n0.getnewaddress()
        n0.transfer(ROOT + "!", 1, buyer)
        sale_height = n0.getblockcount() + 1
        sale_block = n0.generate(1)[0]
        # The issuance in the same block still pays where the token was before the block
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

        self.log.info("A pool skips an issuance (its own coinbase, no claim): the units are lost")
        pool_address = n0.getnewaddress()
        self.mine_until_due(n0, NAME)
        tmpl = n0.getblocktemplate()
        assert_equal(len(tmpl["mineable"]["claims"]), 1)
        claim = tmpl["mineable"]["claims"][0]
        assert_equal(claim["asset"], NAME)
        assert_equal(claim["miner_amount"], 90 * COIN)
        assert_equal(claim["fund_amount"], 10 * COIN)
        assert_equal(claim["fund_address"], buyer)
        assert_equal(n0.submitblock(self.pool_block(n0, [], pool_address)), None)
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 400)
        assert_equal(info["skipped"], 100)

        self.log.info("A pool claims through getblocktemplate")
        self.mine_until_due(n0, NAME)
        claims = n0.getblocktemplate()["mineable"]["claims"]
        # An incomplete claim (fund output left out) is refused
        incomplete = [dict(claims[0], fund_amount=0)]
        assert_equal(n0.submitblock(self.pool_block(n0, incomplete, pool_address)), "bad-cb-mineable-incomplete")
        assert_equal(n0.submitblock(self.pool_block(n0, claims, pool_address)), None)
        outs = self.coinbase_assets(n0, n0.getblockcount())
        assert (pool_address, NAME, 90) in outs
        assert (buyer, NAME, 10) in outs
        info = n0.getmineableinfo(NAME)
        assert_equal(info["minted"], 500)
        assert_equal(info["skipped"], 100)

        self.log.info("The schedule ends; minted plus skipped is the total")
        while n0.getblockcount() < start + 55:
            n0.generate(1)
        info = n0.getmineableinfo(NAME)
        assert_equal(info["remaining"], 0)
        assert_equal(info["next_issuance_height"], -1)
        assert_equal(info["minted"] + info["skipped"], 1000)
        assert_equal(info["minted"], 900)
        assert_equal(n0.getassetdata(NAME)["amount"], 900)
        for h in range(start + 51, start + 56):
            assert_equal(self.coinbase_assets(n0, h), [])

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
        claims = n0.getblocktemplate()["mineable"]["claims"]
        skipped_before = n0.getmineableinfo(claims[0]["asset"])["skipped"]
        assert_equal(n0.submitblock(self.pool_block(n0, claims, pool_address)), "bad-cb-mineable-too-many-claims")
        assert_equal(n0.submitblock(self.pool_block(n0, claims[1:], pool_address)), None)
        claimed = set(o[1] for o in self.coinbase_assets(n0, n0.getblockcount()))
        assert_equal(claimed, set(c["asset"] for c in claims[1:]))
        assert_equal(n0.getmineableinfo(claims[0]["asset"])["skipped"], skipped_before + 1)

        self.log.info("Reorg over the registration removes the schedule and the asset")
        n0.invalidateblock(reg_block)
        assert_raises_rpc_error(-8, "No mineable asset", n0.getmineableinfo, NAME)
        n0.reconsiderblock(reg_block)
        assert_equal(n0.getmineableinfo(NAME)["start_height"], start)
        assert_equal(n0.getmineableinfo(NAME)["minted"], 900)

        self.log.info("The registry survives a restart")
        before = n0.listmineableassets()
        tip_hash = n0.getbestblockhash()
        self.restart_node(0)
        assert_equal(self.nodes[0].listmineableassets(), before)
        assert_equal(len(before), 18)
        assert_equal(self.nodes[0].getmineableinfo(NAME)["fund_address"], buyer)

        self.log.info("Startup block checks reconnect recent blocks against the registry rebuilt from undo data")
        self.restart_node(0, self.extra_args[0] + ["-checklevel=4", "-checkblocks=20"])
        assert_equal(self.nodes[0].listmineableassets(), before)

        self.log.info("-reindex rebuilds the registry")
        self.restart_node(0, self.extra_args[0] + ["-reindex", "-mocktime=%d" % (mocktime + 3600)])
        wait_until(lambda: self.nodes[0].getbestblockhash() == tip_hash, err_msg="reindex did not reach the tip", timeout=120)
        assert_equal(self.nodes[0].listmineableassets(), before)


if __name__ == '__main__':
    MineableAssetsTest().main()
