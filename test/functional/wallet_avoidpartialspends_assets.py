#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""-avoidpartialspends (on by default) with an asset and a coin on one address, in a transaction fundrawtransaction funds.

The funding wallet's only funds are a coin and an asset on the same address. Spending the coin reveals the address's
public key, so -avoidpartialspends sweeps the asset along and sends it to the asset change. fundrawtransaction funds
through CWallet::FundTransaction, which once copied the new inputs but only the coin change: the asset input stayed
without its output and the node refused the transaction (bad-tx-asset-inputs-size-does-not-match-outputs-size).
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, connect_nodes_bi


class AvoidPartialSpendsAssetsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        # -txindex for the inputs' transactions, -assetindex for listassetbalancesbyaddress
        self.extra_args = [['-avoidpartialspends=1', '-txindex', '-assetindex'], ['-avoidpartialspends=1', '-txindex', '-assetindex']]

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)

    def mine(self, n=1):
        self.sync_all()
        self.nodes[0].generate(n)
        self.sync_all()

    def asset_and_coin_on_one_address(self, amount):
        """Node 1's address with ASWEEP and a coin on it (node 1 holds nothing else of its own)"""
        n0, n1 = self.nodes
        address = n1.getnewaddress()
        n0.transfer("ASWEEP", 10, address)
        n0.sendtoaddress(address, amount)
        self.mine()
        return address

    def check_asset_kept(self, txid):
        n1 = self.nodes[1]
        assert_equal(n1.listmyassets("ASWEEP"), {"ASWEEP": 10})
        tx = n1.getrawtransaction(txid, True)
        assets_in = [vin for vin in tx["vin"] if "ASWEEP" in str(n1.getrawtransaction(vin["txid"], True)["vout"][vin["vout"]])]
        assets_out = [out for out in tx["vout"] if out["scriptPubKey"].get("asset", {}).get("name") == "ASWEEP"]
        assert_equal(len(assets_in), 1)
        assert_equal(len(assets_out), 1)
        assert_equal(assets_out[0]["scriptPubKey"]["asset"]["amount"], 10)

    def run_test(self):
        n0, n1 = self.nodes
        for _ in range(18):  # assets activate on regtest after these; in pieces for slow machines
            n0.generate(25)
        self.mine(101)
        n0.issue("ASWEEP", 1000)
        self.mine()

        self.log.info("an asset issued in the mempool isn't swept: it doesn't exist before its block")
        address = n0.getnewaddress()
        n0.issue("ACHAIN", 1000, address)
        # the sub-asset spends ACHAIN! on that address; ACHAIN, there too and still unconfirmed, must stay
        n0.issue("ACHAIN/SUB", 10, address)
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(address)["ACHAIN"], 1000)
        assert_equal(n0.listassetbalancesbyaddress(address)["ACHAIN/SUB"], 10)

        self.log.info("fundrawtransaction: the swept asset gets its output")
        self.asset_and_coin_on_one_address(5)
        raw = n1.createrawtransaction([], {n0.getnewaddress(): 1})
        funded = n1.fundrawtransaction(raw)
        signed = n1.signrawtransaction(funded["hex"])
        assert signed["complete"]
        txid = n1.sendrawtransaction(signed["hex"])
        self.mine()
        assert_equal(n1.gettransaction(txid)["confirmations"], 1)
        self.check_asset_kept(txid)


if __name__ == '__main__':
    AvoidPartialSpendsAssetsTest().main()
