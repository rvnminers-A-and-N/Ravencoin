#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Opt-in replace-by-fee (BIP 125) with assets_v2: version 2 updates and token-controlled addresses. docs/proposals/rbf.md

The version 1 cases (restricted assets, tags, freezes, messages) are in feature_rbf_assets.py.

- the wallet signals only when asked (-walletrbf=0 by default, replaceable on sendtoaddress, sendfromaddress, sendmany,
  transfer, transferfromaddress(es), fundrawtransaction, createrawtransaction and spendassetauth);
- bumpfee for coin and asset transactions: only the coin change pays, the asset operation stays the same;
- a replacement can't issue a name another transaction holds in the mempool, but takes the place of the one it evicts
  (also for an update and a reissue, one per asset in the mempool);
- the BIP 125 rules of the mempool: a higher fee and fee rate, its own relay paid, opt-out respected.

Nodes:
  node0  wallet, -walletrbf=0 (the default)
  node1  relays
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_greater_than, assert_raises_rpc_error, connect_nodes_bi, sync_blocks, sync_mempools

CID0 = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"
CID1 = "QmPZ9gcCEpqKTo6aq61g2nXGUhM4iCL3ewB6LDXZCtioEB"
RBF = 0xfffffffd


class RbfAssetsV2Test(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        common = ["-assetindex", "-txindex", "-fallbackfee=0.0001", "-mempoolreplacement=1", "-vbparams=assets_v2:0:999999999999"]
        self.extra_args = [common, common]

    # ---- helpers

    def mine(self, n=1):
        self.nodes[0].generate(n)
        sync_blocks(self.nodes)

    def sequences(self, txid, node=None):
        tx = (node or self.nodes[0]).getrawtransaction(txid, True)
        return [i["sequence"] for i in tx["vin"]]

    def signals(self, txid):
        return any(s <= RBF for s in self.sequences(txid))

    def replaceable(self, txid):
        return self.nodes[0].gettransaction(txid)["bip125-replaceable"]

    def bump(self, txid, options=None):
        """bumpfee, and check that the replacement took the original's place on both nodes"""
        n0, n1 = self.nodes
        before = n0.getrawtransaction(txid, True)
        result = n0.bumpfee(txid, options or {})
        assert_equal(result["errors"], [])
        new = result["txid"]
        assert_greater_than(result["fee"], result["origfee"])
        sync_mempools(self.nodes)
        for node in self.nodes:
            pool = node.getrawmempool()
            assert txid not in pool
            assert new in pool
        after = n0.getrawtransaction(new, True)
        # the same inputs, the same outputs but the coin change
        assert_equal(sorted((i["txid"], i["vout"]) for i in before["vin"]), sorted((i["txid"], i["vout"]) for i in after["vin"]))
        kept = [o for o in before["vout"] if o["scriptPubKey"]["type"] not in ("pubkeyhash",) or o.get("value") == 0]
        for out in kept:
            assert out["scriptPubKey"]["hex"] in [o["scriptPubKey"]["hex"] for o in after["vout"]], out
        assert_equal(n0.gettransaction(txid)["walletconflicts"], [new])
        return new, before, after

    def coin_outputs(self, decoded):
        return sorted((o["scriptPubKey"]["hex"], o["value"]) for o in decoded["vout"])

    def utxo(self, minimum):
        for u in self.nodes[0].listunspent():
            if u["amount"] >= minimum and u["spendable"]:
                return u
        raise AssertionError("no coin of %s" % minimum)

    # ---- tests

    def test_wallet_default_off(self):
        n0, n1 = self.nodes
        self.log.info("The wallet signals only when asked")
        txid = n0.sendtoaddress(n1.getnewaddress(), 1)
        assert not self.signals(txid)
        assert_equal(self.replaceable(txid), "no")
        assert_raises_rpc_error(-4, "Transaction is not BIP 125 replaceable", n0.bumpfee, txid)

        txid = n0.sendtoaddress(n1.getnewaddress(), 1, "", "", False, None, "UNSET", None, None, True)
        assert self.signals(txid)
        assert_equal(self.replaceable(txid), "yes")
        self.bump(txid)

        txid = n0.sendtoaddress(address=n1.getnewaddress(), amount=1, replaceable=True)
        assert self.signals(txid)
        # conf_target and estimate_mode are read from their own places again
        txid2 = n0.sendtoaddress(address=n1.getnewaddress(), amount=1, conf_target=3, estimate_mode="ECONOMICAL")
        assert not self.signals(txid2)
        assert_raises_rpc_error(-8, "Invalid estimate_mode parameter", n0.sendtoaddress, n1.getnewaddress(), 1, "", "", False, 3, "BAD")

        txid = n0.sendmany("", {n1.getnewaddress(): 1, n1.getnewaddress(): 2}, 1, "", [], None, "UNSET", True)
        assert self.signals(txid)
        # totalFee is in satoshis: the old fee plus 0.001 (the wallet's coins are small, so the old fee varies)
        self.bump(txid, {"totalFee": int(-n0.gettransaction(txid)["fee"] * 100000000) + 100000})

        txid = n0.sendmany(fromaccount="", amounts={n1.getnewaddress(): 1}, replaceable=False)
        assert not self.signals(txid)

        src = n0.getnewaddress()
        n0.sendtoaddress(src, 20)
        self.mine()
        txid = n0.sendfromaddress(src, n1.getnewaddress(), 1, "", "", False, None, "UNSET", None, True)
        assert self.signals(txid)
        self.bump(txid)

        raw = n0.createrawtransaction([], {n1.getnewaddress(): 3})
        funded = n0.fundrawtransaction(raw, {"replaceable": True})
        txid = n0.sendrawtransaction(n0.signrawtransaction(funded["hex"])["hex"])
        assert self.signals(txid)
        self.bump(txid)

        coin = self.utxo(5)
        raw = n0.createrawtransaction([{"txid": coin["txid"], "vout": coin["vout"]}], {n1.getnewaddress(): coin["amount"] - Decimal("0.01")}, 0, True)
        assert_equal(n0.decoderawtransaction(raw)["vin"][0]["sequence"], RBF)
        assert_raises_rpc_error(-8, "Sequence number(s) contradict replaceable option", n0.createrawtransaction,
                                [{"txid": coin["txid"], "vout": coin["vout"], "sequence": 0xffffffff}], {n1.getnewaddress(): 1}, 0, True)
        self.mine()

    def test_bip125_rules(self):
        n0, n1 = self.nodes
        self.log.info("BIP 125 in the mempool: opt-out kept, a higher fee, its own relay paid")
        coin = self.utxo(10)

        def spend(value, sequence):
            # a new address each time: the same transaction twice would just be "already in the mempool"
            raw = n0.createrawtransaction([{"txid": coin["txid"], "vout": coin["vout"], "sequence": sequence}], {n1.getnewaddress(): value})
            return n0.signrawtransaction(raw)["hex"]

        # fees well above the minimum relay fee (0.01 per kB); the incremental relay fee is 0.00001 per kB
        final = spend(coin["amount"] - Decimal("0.01"), 0xfffffffe)
        txid = n0.sendrawtransaction(final)
        assert_raises_rpc_error(-26, "txn-mempool-conflict", n0.sendrawtransaction, spend(coin["amount"] - Decimal("0.02"), RBF))
        self.mine()
        assert txid in n0.getblock(n0.getbestblockhash())["tx"]

        coin = self.utxo(10)
        first = n0.sendrawtransaction(spend(coin["amount"] - Decimal("0.01"), RBF))
        assert_raises_rpc_error(-26, "insufficient fee", n0.sendrawtransaction, spend(coin["amount"] - Decimal("0.01"), RBF))
        # one satoshi more doesn't pay for its own relay
        assert_raises_rpc_error(-26, "insufficient fee", n0.sendrawtransaction, spend(coin["amount"] - Decimal("0.01000001"), RBF))
        second = n0.sendrawtransaction(spend(coin["amount"] - Decimal("0.02"), RBF))
        sync_mempools(self.nodes)
        assert first not in n1.getrawmempool()
        assert second in n1.getrawmempool()
        self.mine()

    def test_asset_bumps(self):
        n0, n1 = self.nodes
        self.log.info("bumpfee of asset transactions: the operation stays, only the coin change pays")
        self.restart_node(0, self.extra_args[0] + ["-walletrbf=1"])
        connect_nodes_bi(self.nodes, 0, 1)

        # issue: the burn stays, the name is issued once
        txid = n0.issue("ROYAL", 1000, "", "", 0, True, True, CID0)[0]
        assert self.signals(txid)
        new, before, after = self.bump(txid)
        burns = [o for o in after["vout"] if o["value"] == 500]
        assert_equal(len(burns), 1)
        self.mine()
        assert_equal(n0.getassetdata("ROYAL")["amount"], 1000)
        assert_equal(n0.listmyassets("ROYAL")["ROYAL"], 1000)
        assert new in n0.getblock(n0.getbestblockhash())["tx"]

        # a reissue (one per asset in the mempool: the replacement takes the original's place)
        txid = n0.reissue("ROYAL", 500, n0.getnewaddress())[0]
        self.bump(txid)
        self.mine()
        assert_equal(n0.getassetdata("ROYAL")["amount"], 1500)

        # a transfer, asset change kept
        holder = n1.getnewaddress()
        txid = n0.transfer("ROYAL", 100, holder, "", 0, "", "", True)[0]
        new, before, after = self.bump(txid)
        self.mine()
        assert_equal(n1.listassetbalancesbyaddress(holder)["ROYAL"], 100)
        assert_equal(n0.listmyassets("ROYAL")["ROYAL"], 1400)

        # a transfer that doesn't signal can't be bumped, even with -walletrbf=1
        txid = n0.transfer("ROYAL", 1, holder, "", 0, "", "", False)[0]
        assert not self.signals(txid)
        assert_raises_rpc_error(-4, "Transaction is not BIP 125 replaceable", n0.bumpfee, txid)
        self.mine()

        # assets_v2: a metadata update (one per asset in the mempool)
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"], "active")
        result = n0.updatemetadata("ROYAL", "", CID1)
        txid = result[0] if isinstance(result, list) else result
        assert self.signals(txid)
        self.bump(txid)
        self.mine()
        assert_equal(n0.getassetdata("ROYAL")["ipfs_hash"], CID1)

        self.log.info("A replacement takes an asset's update slot only with the same operation")
        result = n0.updatemetadata("ROYAL", "", CID0)
        txid = result[0] if isinstance(result, list) else result
        decoded = n0.getrawtransaction(txid, True)
        coin = self.utxo(300)
        inputs = [{"txid": i["txid"], "vout": i["vout"]} for i in decoded["vin"]] + [{"txid": coin["txid"], "vout": coin["vout"]}]
        total = sum(n0.getrawtransaction(i["txid"], True)["vout"][i["vout"]]["value"] for i in inputs)
        outputs = {n0.getburnaddresses()["reissue_or_remint_asset"]: 100, n0.getnewaddress(): total - 100 - Decimal("0.1"),
                   n0.getnewaddress(): {"update": {"asset_name": "ROYAL", "operation": "reissue", "asset_quantity": 1,
                                                   "owner_change_address": n0.getnewaddress()}}}
        reissue = n0.signrawtransaction(n0.createrawtransaction(inputs, outputs, 0, True))["hex"]
        assert_raises_rpc_error(-26, "replacement-changes-asset-operation", n0.sendrawtransaction, reissue)
        assert txid in n0.getrawmempool()
        # the same operation again (a fee bump) is fine
        self.bump(txid)
        self.mine()
        assert_equal(n0.getassetdata("ROYAL")["ipfs_hash"], CID0)

    def test_names(self):
        n0, n1 = self.nodes
        self.log.info("A replacement can't double-issue a name, but takes the place of the issue it evicts")
        first = n0.issue("NAMEX", 1)[0]
        decoded = n0.getrawtransaction(first, True)
        burn = [o for o in decoded["vout"] if o["value"] == 500][0]["scriptPubKey"]["addresses"][0]
        issue = {"issue": {"asset_name": "NAMEX", "asset_quantity": 1, "units": 0, "reissuable": 0, "has_ipfs": 0}}

        def issue_raw(inputs, total, fee):
            outputs = {burn: 500, n0.getnewaddress(): total - 500 - fee, n0.getnewaddress(): issue}
            raw = n0.createrawtransaction(inputs, outputs, 0, True)
            return n0.signrawtransaction(raw)["hex"]

        # from other coins: the name is held by the first
        coin = self.utxo(600)
        other = issue_raw([{"txid": coin["txid"], "vout": coin["vout"]}], coin["amount"], Decimal("0.01"))
        assert_raises_rpc_error(-26, "Asset with this name is already in the mempool", n0.sendrawtransaction, other)

        # from the first one's coins, with a higher fee: it takes the first one's place
        inputs = [{"txid": i["txid"], "vout": i["vout"]} for i in decoded["vin"]]
        total = sum(n0.getrawtransaction(i["txid"], True)["vout"][i["vout"]]["value"] for i in decoded["vin"])
        fee = n0.getmempoolentry(first)["fee"]
        replacement = n0.sendrawtransaction(issue_raw(inputs, total, fee + Decimal("0.01")))
        assert first not in n0.getrawmempool()
        # the other one is still refused: now the replacement holds the name
        assert_raises_rpc_error(-26, "Asset with this name is already in the mempool", n0.sendrawtransaction, other)
        sync_mempools(self.nodes)
        self.mine()
        assert replacement in n0.getblock(n0.getbestblockhash())["tx"]
        assert_equal(n0.getassetdata("NAMEX")["amount"], 1)
        # and once mined, the name is used
        assert_raises_rpc_error(-26, "has already been used", n0.sendrawtransaction, other)

        self.log.info("A replacement may issue another name in the place of the one it evicts")
        first = n0.issue("NAMEY", 1)[0]
        decoded = n0.getrawtransaction(first, True)
        inputs = [{"txid": i["txid"], "vout": i["vout"]} for i in decoded["vin"]]
        total = sum(n0.getrawtransaction(i["txid"], True)["vout"][i["vout"]]["value"] for i in decoded["vin"])
        issue["issue"]["asset_name"] = "NAMEZ"
        fee = n0.getmempoolentry(first)["fee"]
        n0.sendrawtransaction(issue_raw(inputs, total, fee + Decimal("0.01")))
        self.mine()
        assert_equal(n0.getassetdata("NAMEZ")["amount"], 1)
        # NAMEY is free again
        n0.issue("NAMEY", 1)
        self.mine()
        assert_equal(n0.getassetdata("NAMEY")["amount"], 1)

    def test_tca_bump(self):
        n0, n1 = self.nodes
        self.log.info("bumpfee of a spend from a token-controlled address")
        tca = n0.addassetauthaddress(1, ["ROYAL!"])["address"]
        n0.sendtoaddress(tca, 50)
        self.mine()
        spend = n0.spendassetauth(tca, {n1.getnewaddress(): 5})
        txid = spend["txid"] if isinstance(spend, dict) else spend
        assert self.signals(txid)
        self.bump(txid)
        self.mine()

    def test_typed_tag(self):
        n0, n1 = self.nodes
        self.log.info("A tag change of a token-controlled address (the typed form of assets_v2) holds the same slot")
        n0.issuequalifierasset("#RBFTAG")
        self.mine()
        tca = n0.addassetauthaddress(1, ["ROYAL!"])["address"]
        result = n0.addtagtoaddress("#RBFTAG", tca)
        txid = result[0] if isinstance(result, list) else result
        assert self.signals(txid)
        decoded = n0.getrawtransaction(txid, True)
        tag_burn = [o["scriptPubKey"]["addresses"][0] for o in decoded["vout"] if o["value"] == Decimal("0.1")][0]
        qty = sum(o["scriptPubKey"]["asset"]["amount"] for o in decoded["vout"]
                  if o["scriptPubKey"].get("asset", {}).get("name") == "#RBFTAG")
        coin = self.utxo(5)
        inputs = [{"txid": i["txid"], "vout": i["vout"]} for i in decoded["vin"]] + [{"txid": coin["txid"], "vout": coin["vout"]}]
        total = sum(n0.getrawtransaction(i["txid"], True)["vout"][i["vout"]]["value"] for i in inputs)

        def replacement(key):
            outputs = {n0.getnewaddress(): {key: {"qualifier": "#RBFTAG", "addresses": [tca], "change_quantity": int(qty)}},
                       tag_burn: Decimal("0.1"), n0.getnewaddress(): total - Decimal("0.1") - Decimal("0.2")}
            return n0.signrawtransaction(n0.createrawtransaction(inputs, outputs, 0, True))["hex"]

        # removing the tag instead of adding it: refused, the original stays
        assert_raises_rpc_error(-26, "replacement-changes-asset-operation", n0.sendrawtransaction, replacement("untag_addresses"))
        assert txid in n0.getrawmempool()
        # the same addition with a higher fee replaces it
        new = n0.sendrawtransaction(replacement("tag_addresses"))
        assert txid not in n0.getrawmempool() and new in n0.getrawmempool()
        self.mine()
        assert n0.checkaddresstag(tca, "#RBFTAG")

    def run_test(self):
        n0, n1 = self.nodes
        n0.generate(432)
        self.sync_all()
        self.test_wallet_default_off()
        self.test_bip125_rules()
        self.test_asset_bumps()
        self.test_names()
        self.test_tca_bump()
        self.test_typed_tag()


if __name__ == '__main__':
    RbfAssetsV2Test().main()
