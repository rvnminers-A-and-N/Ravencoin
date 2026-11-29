#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""PROTOTYPE: mineable assets (RavenProject/Ravencoin issue #1120), DEPLOYMENT_MINEABLE_ASSETS.

node0  upgraded miner, asset index
node1  deployment never starts (follows the 4.8.0 coinbase rules)

Covers: registration refused before activation; activation; registration refusals (no owner token,
burn too small, bad parameters, plain issue of an "&" name); a registration; issuance blocks paying the
miner and the fund address; nothing outside the schedule; the schedule ending at the total; spending
mined units after coinbase maturity; node1 refusing the first block with a mineable output; a reorg
over the registration; the schedule surviving a restart.
"""

import time

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, disconnect_nodes, set_node_times, Decimal

NEVER = 4102444800
NAME = "&MYCOIN"


class MineableAssetsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.start = int(time.time()) + 3600
        self.extra_args = [["-assetindex", "-vbparams=mineable_assets:%d:999999999999" % self.start],
                           ["-assetindex", "-vbparams=mineable_assets:%d:%d" % (NEVER, NEVER + 1)]]

    def status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["mineable_assets"]["status"]

    def registration(self, total, per_block, interval, units=0, fund=0, burn=None, with_owner=True, name=NAME):
        """Build and sign a registration with node0's wallet. Returns (hex, fund_address)."""
        n0 = self.nodes[0]
        info = n0.mineableregistrationscript(name, total, per_block, interval, units, fund)
        burn = info["cost"] if burn is None else burn
        fund_address = n0.getnewaddress()
        inputs, outputs = [], {}
        if with_owner:
            owner = n0.listmyassets("MYCOIN!", True)["MYCOIN!"]["outpoints"][0]
            inputs.append({"txid": owner["txid"], "vout": owner["vout"]})
            outputs[fund_address] = {"transfer": {"MYCOIN!": 1}}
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

    def run_test(self):
        n0, n1 = self.nodes

        self.log.info("Assets and the coinbase asset rule active, mineable assets not yet")
        n0.generate(432)
        while n0.getblockchaininfo()["bip9_softforks"]["coinbase"]["status"] != "active":
            n0.generate(100)
        self.sync_all()
        assert_equal(self.status(n0), "defined")
        n0.issue("MYCOIN", 1000)
        n0.generate(1)
        self.sync_all()

        self.log.info("Before activation a registration is not accepted")
        raw, _ = self.registration(1000, 100, 5, 0, 10)
        assert_raises_rpc_error(-26, "mineable-assets-not-active", n0.sendrawtransaction, raw)

        self.log.info("Activate")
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

        self.log.info("Refusals")
        assert_raises_rpc_error(-8, "bad-mineable-total-not-multiple-of-per-block", n0.mineableregistrationscript, NAME, 1000, 300, 5)
        assert_raises_rpc_error(-8, "bad-mineable-interval", n0.mineableregistrationscript, NAME, 1000, 100, 10081)
        assert_raises_rpc_error(-8, "bad-mineable-fund-amount", n0.mineableregistrationscript, NAME, 1000, 100, 5, 0, 100)
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.mineableregistrationscript, "MYCOIN", 1000, 100, 5)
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
        sched = n0.getmineableasset(NAME)
        assert_equal(sched["start_height"], start)
        assert_equal(sched["last_height"], start + 50)
        assert_equal(sched["fund_address"], fund_address)
        assert_equal(n0.getassetdata(NAME)["name"], NAME)
        raw2, _ = self.registration(1000, 100, 5, 0, 10)
        assert_raises_rpc_error(-26, "bad-mineable-already-exists", n0.sendrawtransaction, raw2)

        self.log.info("node1 (rules without the deployment) refuses the first block with a mineable output")
        n0.generate(5)
        time.sleep(2)
        assert n1.getblockcount() < n0.getblockcount()
        disconnect_nodes(n0, 1)

        self.log.info("Issuance blocks pay the miner and the fund address; other blocks pay nothing")
        n0.generate(50)
        mined_total = 0
        for h in range(start, start + 56):
            outs = self.coinbase_assets(n0, h)
            if h > start and (h - start) % 5 == 0 and h <= start + 50:
                assert_equal(sorted(o[2] for o in outs), [10, 90])
                assert (fund_address, NAME, 10) in outs
                mined_total += sum(o[2] for o in outs)
            else:
                assert_equal(outs, [])
        assert_equal(mined_total, 1000)
        assert_equal(n0.listassetbalancesbyaddress(fund_address)[NAME], 100)

        self.log.info("Mined units are spendable after coinbase maturity")
        n0.generate(100)
        dest = n0.getnewaddress()
        n0.transfer(NAME, 50, dest)
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(dest)[NAME], 50)

        self.log.info("Reorg over the registration removes the schedule and the asset")
        n0.invalidateblock(reg_block)
        assert_raises_rpc_error(-8, "No mineable asset", n0.getmineableasset, NAME)
        n0.reconsiderblock(reg_block)
        assert_equal(n0.getmineableasset(NAME)["start_height"], start)

        self.log.info("The schedule survives a restart")
        self.restart_node(0)
        assert_equal(self.nodes[0].getmineableasset(NAME)["start_height"], start)
        assert_equal(len(self.nodes[0].listmineableassets()), 1)


if __name__ == '__main__':
    MineableAssetsTest().main()
