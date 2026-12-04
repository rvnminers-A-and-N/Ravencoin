#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Mineable assets (RavenProject/Ravencoin issue #1120): issuing them from the wallet, sub-assets and metadata.

node0  upgraded, relays only standard transactions
node1  assets_v2 never starts (follows the 4.8.0 rules)
node2  upgraded, a second miner without node0's keys

Covers: nodes before activation and without the deployment; issuemineabletestrun; issuemineable (arguments, defaults,
limits, refusals, change address); sub-assets and their owner tokens; IPFS and txid hashes, including the payload above
80 bytes; the burn address; mempool conflicts between registrations; the mempool across a restart; reorgs over a
registration, between competing registrations and below activation; restart, -reindex and -reindex-chainstate.
"""

import json
import os
import time

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, set_node_times, sync_blocks, wait_until, Decimal
from test_framework.messages import COIN
from test_framework.mineable import burn_address, pool_block, registration_script, transfer_suffix

NEVER = 4102444800
IPFS = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"
TXID = "00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f"
BURN = burn_address("n1issueMineabLeAsset")


class MineableIssueTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.start = int(time.time()) + 3600
        active = "-vbparams=assets_v2:%d:999999999999" % self.start
        self.extra_args = [["-assetindex", "-bypassdownload", "-acceptnonstdtxn=0", active],
                           ["-assetindex", "-bypassdownload", "-vbparams=assets_v2:%d:%d" % (NEVER, NEVER + 1)],
                           ["-assetindex", "-bypassdownload", active]]

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 0, 2)
        self.sync_all()

    def status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"]

    def tx(self, txid):
        return self.nodes[0].getrawtransaction(txid, True)

    def token_address(self, token):
        return list(self.nodes[0].listaddressesbyasset(token))[0]

    def raw_registration(self, node, script_hex, burn, tokens):
        """A registration built by hand with node's wallet, spending the listed owner tokens"""
        inputs, outputs = [], {}
        for token in tokens:
            owner = node.listmyassets(token, True)[token]["outpoints"][0]
            inputs.append({"txid": owner["txid"], "vout": owner["vout"]})
            outputs[node.getnewaddress()] = {"transfer": {token: 1}}
        rvn = [u for u in node.listunspent() if u["amount"] > burn + 1][0]
        inputs.append({"txid": rvn["txid"], "vout": rvn["vout"]})
        outputs[BURN] = burn
        outputs[node.getnewaddress()] = rvn["amount"] - burn - Decimal("0.01")
        raw = bytes.fromhex(script_hex)
        outputs["data"] = raw[3:].hex() if raw[1] == 0x4c else raw[2:].hex()
        signed = node.signrawtransaction(node.createrawtransaction(inputs, outputs))
        assert_equal(signed["complete"], True)
        return signed["hex"]

    def mine_until_due(self, node, name):
        while node.getmineableinfo(name)["next_payout_height"] != node.getblockcount() + 1:
            node.generate(1)

    def coinbase_assets(self, node, height):
        out = []
        for vout in node.getblock(node.getblockhash(height), 2)["tx"][0]["vout"]:
            if "asset" in vout["scriptPubKey"]:
                out.append((vout["scriptPubKey"]["addresses"][0], vout["scriptPubKey"]["asset"]["name"], vout["scriptPubKey"]["asset"]["amount"]))
        return out

    def run_test(self):
        self.before_activation()
        self.activate()
        self.testrun()
        self.refusals()
        self.issue_root()
        self.issue_sub()
        self.hashes()
        self.script_destinations()
        self.mempool()
        self.reorg_registration()
        self.reorg_competing()
        self.below_activation()
        self.restarts()

    def before_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Before activation, and on a node without the deployment, nothing has changed")
        n0.generate(432)
        while n0.getblockchaininfo()["bip9_softforks"]["coinbase"]["status"] != "active":
            n0.generate(100)
        for asset in ("MYCOIN", "MYCOIN/SUB", "MYCOIN/SUB/DEEP", "IPFSCOIN", "TXIDCOIN", "POOLCOIN", "RIVAL", "REORG", "LOWCOIN", "SCRIPTCOIN"):
            n0.issue(asset, 1000)
            n0.generate(1)
        self.sync_all()
        assert_equal(self.status(n0), "defined")
        for node in (n0, n1):
            assert "mineable" not in node.getblocktemplate()
            assert_equal(node.listmineableassets(), [])
            assert_raises_rpc_error(None, "", node.issue, "&MYCOIN", 1000)
        assert_raises_rpc_error(-32600, "not active", n0.issuemineable, "MYCOIN", 1000, 100)
        # The calculator works at any time
        assert_equal(n0.issuemineabletestrun("MYCOIN", 1000, 100)["cost"], 500)
        # A registration is not accepted, whatever its size
        small = registration_script("&MYCOIN", 1000 * COIN, 100 * COIN, 10).hex()
        large = registration_script("&MYCOIN/SUB/DEEP", 1000 * COIN, 100 * COIN, 10, 0, 0, IPFS).hex()
        raw = self.raw_registration(n0, small, 500, ["MYCOIN!"])
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, raw)
        assert_raises_rpc_error(-26, "assets-v2-not-active", n1.sendrawtransaction, raw)
        raw = self.raw_registration(n0, large, 500, ["MYCOIN/SUB/DEEP!", "MYCOIN!"])
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, raw)
        # An "&" transfer out of nothing is refused as before
        address = n0.getnewaddress()
        rvn = n0.listunspent()[0]
        raw = n0.createrawtransaction([{"txid": rvn["txid"], "vout": rvn["vout"]}], {address: rvn["amount"] - Decimal("0.01")})
        script = n0.validateaddress(address)["scriptPubKey"]
        forged = script + transfer_suffix("&MYCOIN", COIN).hex()
        # Append an output: count 1 -> 2
        at = raw.rindex("19" + script) - 16 - 2
        assert_equal(raw[at:at + 2], "01")
        forged_raw = raw[:at] + "02" + raw[at + 2:-8] + "00" * 8 + "%02x" % (len(forged) // 2) + forged + raw[-8:]
        signed = n0.signrawtransaction(forged_raw)
        for node in (n0, n1):
            assert_raises_rpc_error(-26, "", node.sendrawtransaction, signed["hex"])

    def activate(self):
        n0, n1, n2 = self.nodes
        self.log.info("Activate assets_v2")
        self.mocktime = self.start + 60
        for _ in range(8):
            set_node_times(self.nodes, self.mocktime)
            n0.generate(144)
            self.mocktime += 144
            if self.status(n0) == "active":
                break
        self.sync_all()
        assert_equal(self.status(n0), "active")
        assert_equal(self.status(n1), "defined")
        assert_equal(self.status(n2), "active")
        self.since = n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["since"]
        assert "mineable" not in n1.getblocktemplate()

        self.log.info("A node without the deployment refuses registrations")
        raw = self.raw_registration(n0, registration_script("&MYCOIN", 1000 * COIN, 100 * COIN, 10).hex(), 500, ["MYCOIN!"])
        assert_raises_rpc_error(-26, "assets-v2-not-active", n1.sendrawtransaction, raw)
        disconnect_nodes(n0, 1)

    def testrun(self):
        n0 = self.nodes[0]
        self.log.info("issuemineabletestrun: issue #1120's worked examples")
        for per_block, nth, cost, days in ((100, 1, 210000, 145.8), (6000, 60, 3500, 145.8), (1000, 60, 21000, 875)):
            run = n0.issuemineabletestrun("MYCORPCOIN", 21000000, per_block, nth)
            assert_equal(run["asset_name"], "&MYCORPCOIN")
            assert_equal(run["cost"], cost)
            assert_equal(run["payouts"], 21000000 // per_block)
            assert abs(float(run["days"]) - days) < 0.1
            assert abs(float(run["months"]) - days / 30.4167) < 0.01
            assert_equal(run["total_mined"], 21000000)
            assert_equal(run["total_funded"], 0)
        run = n0.issuemineabletestrun("MYCORPCOIN", 21000000, 1000, 60, 0, 50)
        assert_equal(run["total_funded"], 1050000)
        assert_equal(run["total_to_miners"], 19950000)
        assert_equal(run["summary"], "Cost: 21000.00000000 RVN\nIssued over 875.00 days, 28.77 months, or 2.40 years\nTotal Mined: 21000000\nTotal Funded: 1050000")
        # The example coinbases in the pool guide are the checked vectors
        srcdir = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "..")
        with open(os.path.join(srcdir, "src/test/data/mineable_coinbase.json")) as f:
            vectors = json.load(f)
        with open(os.path.join(srcdir, "docs/proposals/mineable-assets-pools.md")) as f:
            guide = f.read()
        for vector in vectors[:2]:
            assert vector["coinbase"] in guide
        with open(os.path.join(srcdir, "src/test/data/mineable_valid.json")) as f:
            vectors = json.load(f)
        with open(os.path.join(srcdir, "docs/proposals/mineable-assets-format.md")) as f:
            spec = f.read()
        for vector in vectors:
            assert vector["script"] in spec
        # Defaults: every 10 blocks, 0 units, no fund share; minimum cost 500
        run = n0.issuemineabletestrun("MYCORPCOIN", 1, 1)
        assert_equal(run["cost"], 500)
        assert_equal(run["duration_blocks"], 10)
        # Limits
        assert_equal(n0.issuemineabletestrun("MYCORPCOIN", 21000000000, 21000000000)["total_mined"], 21000000000)
        assert_raises_rpc_error(-3, "Amount out of range", n0.issuemineabletestrun, "MYCORPCOIN", 21000000001, 1)
        assert_raises_rpc_error(-8, "bad-mineable-amounts", n0.issuemineabletestrun, "MYCORPCOIN", 0, 1)
        assert_raises_rpc_error(-8, "bad-mineable-total-not-multiple", n0.issuemineabletestrun, "MYCORPCOIN", 10, 3)
        assert_raises_rpc_error(-8, "bad-mineable-interval", n0.issuemineabletestrun, "MYCORPCOIN", 10, 1, 0)
        assert_raises_rpc_error(-8, "bad-mineable-interval", n0.issuemineabletestrun, "MYCORPCOIN", 10, 1, 10081)
        assert_equal(n0.issuemineabletestrun("MYCORPCOIN", 10, 1, 10080)["duration_blocks"], 100800)
        assert_raises_rpc_error(-8, "bad-mineable-units", n0.issuemineabletestrun, "MYCORPCOIN", 10, 1, 1, 9)
        assert_raises_rpc_error(-8, "bad-mineable-fund-amount", n0.issuemineabletestrun, "MYCORPCOIN", 10, 1, 1, 0, 1)
        assert_raises_rpc_error(-8, "bad-mineable-amount-units", n0.issuemineabletestrun, "MYCORPCOIN", 10, Decimal("0.5"), 1, 0)
        assert_equal(n0.issuemineabletestrun("MYCORPCOIN", 10, Decimal("0.5"), 1, 1)["payouts"], 20)

    def refusals(self):
        n0, n1, n2 = self.nodes
        self.log.info("issuemineable refusals")
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.issuemineable, "MYCOIN!", 1000, 100)
        assert_raises_rpc_error(-8, "bad-mineable-name", n0.issuemineable, "mycoin", 1000, 100)
        assert_raises_rpc_error(-32600, "Wallet doesn't have asset: NOTMINE!", n0.issuemineable, "NOTMINE", 1000, 100)
        assert_raises_rpc_error(-5, "Invalid Change Address", n0.issuemineable, "MYCOIN", 1000, 100, 10, 0, 0, "nonsense")
        assert_raises_rpc_error(-8, "ipfs_hash is required", n0.issuemineable, "MYCOIN", 1000, 100, 10, 0, 0, "", True)
        assert_raises_rpc_error(-8, "has_ipfs is false", n0.issuemineable, "MYCOIN", 1000, 100, 10, 0, 0, "", False, IPFS)
        assert_raises_rpc_error(None, "IPFS", n0.issuemineable, "MYCOIN", 1000, 100, 10, 0, 0, "", True, IPFS[:-1])
        assert_raises_rpc_error(-6, "Insufficient funds", n0.issuemineable, "MYCOIN", 21000000000, 1)
        assert_raises_rpc_error(None, "issuemineable", n0.issue, "&MYCOIN", 1000)
        assert_equal(n2.getbalance(), 0)
        n0.sendtoaddress(n2.getnewaddress(), 100)
        n0.generate(1)
        sync_blocks([n0, n2])
        assert_raises_rpc_error(-6, "Insufficient funds", n2.issuemineable, "MYCOIN", 1000, 100)
        n0.sendtoaddress(n2.getnewaddress(), 1000)
        n0.generate(1)
        sync_blocks([n0, n2])
        # The funds but not the token
        assert_raises_rpc_error(-32600, "Wallet doesn't have asset: MYCOIN!", n2.issuemineable, "MYCOIN", 1000, 100)

    def issue_root(self):
        n0, n1, n2 = self.nodes
        self.log.info("issuemineable with #1120's defaults: every 10 blocks, 0 units, no fund share")
        owner_address = self.token_address("MYCOIN!")
        change = n0.getnewaddress()
        txid = n0.issuemineable("MYCOIN", 100000, 100, 10, 0, 0, change)
        tx = self.tx(txid)
        burned = [o["value"] for o in tx["vout"] if o["scriptPubKey"].get("addresses") == [BURN]]
        assert_equal(burned, [1000])  # 1000 payouts
        assert change in [a for o in tx["vout"] for a in o["scriptPubKey"].get("addresses", [])]
        reg = [o["scriptPubKey"] for o in tx["vout"] if "mineable_registration" in o["scriptPubKey"]]
        assert_equal(len(reg), 1)
        assert_equal(reg[0]["hex"], registration_script("&MYCOIN", 100000 * COIN, 100 * COIN, 10).hex())
        assert_equal(reg[0]["mineable_registration"]["interval"], 10)
        assert_equal(reg[0]["mineable_registration"]["has_ipfs"], False)
        n0.generate(1)
        sync_blocks([n0, n2])
        info = n2.getmineableinfo("&MYCOIN")
        assert_equal(info["fund_token"], "MYCOIN!")
        assert_equal(info["fund_address"], owner_address)  # registering does not move the fund address
        assert_equal(info["next_payout_height"], info["start_height"] + 10)
        assert_equal(info["registration_cost"], 1000)
        data = n0.getassetdata("&MYCOIN")
        assert_equal(data["has_ipfs"], 0)
        assert_equal(data["reissuable"], 0)
        assert_raises_rpc_error(-8, "already registered", n0.issuemineable, "&MYCOIN", 100000, 100)
        n0.generate(10)
        assert_equal([o[1:] for o in self.coinbase_assets(n0, info["start_height"] + 10)], [("&MYCOIN", 100)])
        assert_equal(n0.getmineableinfo("&MYCOIN")["backlog"], 0)
        assert_raises_rpc_error(None, "", n0.reissue, "&MYCOIN", 1000, n0.getnewaddress())
        n0.generate(1)

    def issue_sub(self):
        n0, n1, n2 = self.nodes
        self.log.info("Mineable sub-assets need the sub-asset's owner token and the root's")
        script = registration_script("&MYCOIN/SUB", 1000 * COIN, 100 * COIN, 5, 0, 10 * COIN).hex()
        for tokens in (["MYCOIN!"], ["MYCOIN/SUB!"], ["MYCOIN!", "MYCOIN/SUB/DEEP!"]):
            assert_raises_rpc_error(-26, "bad-mineable-missing-owner-token", n0.sendrawtransaction, self.raw_registration(n0, script, 500, tokens))
        assert_equal(n0.mineableregistrationscript("&MYCOIN/SUB", 1000, 100, 5, 0, 10)["owner_tokens"], ["MYCOIN/SUB!", "MYCOIN!"])
        sub_address = self.token_address("MYCOIN/SUB!")
        n0.issuemineable("MYCOIN/SUB", 1000, 100, 5, 0, 10)
        n0.issuemineable("&MYCOIN/SUB/DEEP", 1000, 100, 5, 0, 10)  # the wallet chains on the unconfirmed root token
        n0.generate(1)
        info = n0.getmineableinfo("&MYCOIN/SUB")
        assert_equal(info["fund_token"], "MYCOIN/SUB!")
        assert_equal(info["fund_address"], sub_address)
        assert_equal(n0.getmineableinfo("&MYCOIN/SUB/DEEP")["fund_token"], "MYCOIN/SUB/DEEP!")
        # The asset, the sub-asset and their mineable namesakes are four assets
        for name in ("MYCOIN", "MYCOIN/SUB"):
            assert_equal(n0.getassetdata(name)["amount"], 1000)
        assert_equal(n0.getassetdata("&MYCOIN/SUB")["amount"], 0)

        self.log.info("The fund share of a sub-asset follows the sub-asset's token, not the root's")
        n0.transfer("MYCOIN!", 1, n0.getnewaddress())
        n0.generate(1)
        assert_equal(n0.getmineableinfo("&MYCOIN/SUB")["fund_address"], sub_address)
        buyer = n2.getnewaddress()
        n0.transfer("MYCOIN/SUB!", 1, buyer)
        n0.generate(1)
        assert_equal(n0.getmineableinfo("&MYCOIN/SUB")["fund_address"], buyer)
        assert_equal(n0.getmineableinfo("&MYCOIN")["fund_address"], self.token_address("MYCOIN!"))
        self.mine_until_due(n0, "&MYCOIN/SUB")
        n0.generate(1)
        outs = self.coinbase_assets(n0, n0.getblockcount())
        assert (buyer, "&MYCOIN/SUB", 10) in outs
        assert_equal(sorted(o[2] for o in outs if o[1] == "&MYCOIN/SUB"), [10, 90])
        assert_equal(len([o for o in outs if o[1] == "&MYCOIN/SUB/DEEP"]), 2)
        sync_blocks([n0, n2])
        assert_equal(n2.listassetbalancesbyaddress(buyer)["&MYCOIN/SUB"], 10)

    def hashes(self):
        n0, n1, n2 = self.nodes
        self.log.info("IPFS and txid hashes")
        txid = n0.issuemineable("IPFSCOIN", 1000, 100, 10, 0, 0, "", True, IPFS)
        reg = [o["scriptPubKey"] for o in self.tx(txid)["vout"] if "mineable_registration" in o["scriptPubKey"]][0]
        assert_equal(reg["hex"], registration_script("&IPFSCOIN", 1000 * COIN, 100 * COIN, 10, 0, 0, IPFS).hex())
        assert_equal(reg["mineable_registration"]["ipfs_hash"], IPFS)
        n0.issuemineable("TXIDCOIN", 1000, 100, 10, 0, 0, "", True, TXID)
        # A long name with a hash: the script is above the default data carrier size and still standard
        n0.issue("MYCOIN/ABCDEFGHIJKLMNOPQRSTUVW", 1)
        n0.generate(1)
        long_name = "&MYCOIN/ABCDEFGHIJKLMNOPQRSTUVW"
        assert_equal(len(long_name), 31)
        txid = n0.issuemineable(long_name, 1000, 100, 10, 8, Decimal("0.00000001"), "", True, IPFS)
        reg = [o["scriptPubKey"] for o in self.tx(txid)["vout"] if "mineable_registration" in o["scriptPubKey"]][0]
        assert_equal(len(reg["hex"]) // 2, 102)
        wait_until(lambda: txid in n2.getrawmempool(), err_msg="the registration is relayed", timeout=60)
        n0.generate(1)
        sync_blocks([n0, n2])
        for node in (n0, n2):
            assert_equal(node.getassetdata("&IPFSCOIN")["ipfs_hash"], IPFS)
            assert_equal(node.getassetdata("&TXIDCOIN")["txid"], TXID)
            # the same keys as getassetdata: ipfs_hash for an IPFS hash, txid for a transaction id
            assert_equal(node.getmineableinfo("&TXIDCOIN")["txid"], TXID)
            assert "ipfs_hash" not in node.getmineableinfo("&TXIDCOIN")
            assert_equal(node.getmineableinfo("&IPFSCOIN")["ipfs_hash"], IPFS)
            assert_equal(node.getmineableinfo(long_name)["ipfs_hash"], IPFS)
            assert_equal(node.getassetdata(long_name)["units"], 8)
            assert_equal(node.getassetdata(long_name)["ipfs_hash"], IPFS)
        # Plain data of that size is still not standard
        rvn = [u for u in n0.listunspent() if u["amount"] > 1][0]
        raw = n0.createrawtransaction([{"txid": rvn["txid"], "vout": rvn["vout"]}], {n0.getnewaddress(): rvn["amount"] - Decimal("0.01"), "data": "00" * 90})
        assert_raises_rpc_error(-26, "scriptpubkey", n0.sendrawtransaction, n0.signrawtransaction(raw)["hex"])

    def script_destinations(self):
        n0, n1, n2 = self.nodes
        self.log.info("Miner and fund outputs on P2SH")

        def multisig():
            return n0.addmultisigaddress(1, [n0.validateaddress(n0.getnewaddress())["pubkey"]])
        pool, solo, treasury = multisig(), multisig(), multisig()
        n0.issuemineable("SCRIPTCOIN", 200, 100, 3, 0, 10)
        n0.generate(1)
        n0.transfer("SCRIPTCOIN!", 1, treasury)
        n0.generate(1)
        info = n0.getmineableinfo("&SCRIPTCOIN")
        assert_equal(info["fund_address"], treasury)
        # A pool with a P2SH address
        self.mine_until_due(n0, "&SCRIPTCOIN")
        claims = [c for c in n0.getblocktemplate()["mineable"]["claims"] if c["asset"] == "&SCRIPTCOIN"]
        assert_equal(claims[0]["fund_address"], treasury)
        assert_equal(n0.submitblock(pool_block(n0, claims, pool)), None)
        assert (pool, "&SCRIPTCOIN", 90) in self.coinbase_assets(n0, n0.getblockcount())
        assert (treasury, "&SCRIPTCOIN", 10) in self.coinbase_assets(n0, n0.getblockcount())
        # The node's own miner paying a P2SH address
        self.mine_until_due(n0, "&SCRIPTCOIN")
        n0.generatetoaddress(1, solo)
        assert (solo, "&SCRIPTCOIN", 90) in self.coinbase_assets(n0, n0.getblockcount())
        assert_equal(n0.getmineableinfo("&SCRIPTCOIN")["complete"], True)
        # The units are spendable after maturity
        n0.generate(101)
        dest = n0.getnewaddress()
        n0.transfer("&SCRIPTCOIN", 200, dest)
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(dest)["&SCRIPTCOIN"], 200)
        sync_blocks([n0, n2])

    def mempool(self):
        n0, n1, n2 = self.nodes
        self.log.info("Mempool conflicts between registrations")
        first = registration_script("&POOLCOIN", 1000 * COIN, 100 * COIN, 10).hex()
        second = registration_script("&POOLCOIN", 2000 * COIN, 100 * COIN, 10).hex()
        conflict = self.raw_registration(n0, second, 500, ["POOLCOIN!"])
        n0.sendrawtransaction(self.raw_registration(n0, first, 500, ["POOLCOIN!"]))
        # Spending the same owner token
        assert_raises_rpc_error(-26, "txn-mempool-conflict", n0.sendrawtransaction, conflict)
        # Chained on the first one's owner token
        pool = n0.getrawmempool()
        assert_equal(len(pool), 1)
        chained = self.raw_registration(n0, second, 500, ["POOLCOIN!"])
        spent = [(i["txid"], i["vout"]) for i in n0.decoderawtransaction(chained)["vin"]]
        assert pool[0] in [t for t, _ in spent]
        assert_raises_rpc_error(-26, "mineable-registration-already-in-mempool", n0.sendrawtransaction, chained)
        assert_raises_rpc_error(-8, "in the mempool", n0.issuemineable, "POOLCOIN", 1000, 100)

        self.log.info("The mempool survives a restart, still refuses a second registration, and is mined")
        self.restart_node(0, self.extra_args[0] + ["-mocktime=%d" % self.mocktime])
        n0 = self.nodes[0]
        wait_until(lambda: n0.getrawmempool() == pool, err_msg="mempool is loaded", timeout=60)
        assert_raises_rpc_error(-26, "mineable-registration-already-in-mempool", n0.sendrawtransaction, chained)
        connect_nodes_bi(self.nodes, 0, 2)
        n0.generate(1)
        assert_equal(n0.getrawmempool(), [])
        assert_equal(n0.getmineableinfo("&POOLCOIN")["total"], 1000)
        assert_raises_rpc_error(-26, "bad-mineable-already-exists", n0.sendrawtransaction, chained)
        sync_blocks([n0, n2])

    def reorg_registration(self):
        n0, n1, n2 = self.nodes
        self.log.info("A registration reorged out returns to the mempool; mined again, it starts at the new height")
        txid = n0.issuemineable("REORG", 1000, 100, 2, 0, 10, "", True, IPFS)
        block = n0.generate(1)[0]
        start = n0.getblockcount()
        n0.generate(4)
        assert_equal(n0.getmineableinfo("&REORG")["minted"], 200)
        n0.invalidateblock(block)
        assert_raises_rpc_error(-8, "No mineable asset", n0.getmineableinfo, "&REORG")
        assert_equal(n0.getassetdata("&REORG"), None)
        assert_equal(n0.getrawmempool(), [txid])
        assert_raises_rpc_error(-8, "in the mempool", n0.issuemineable, "REORG", 1000, 100)
        # An empty block first, so that the new chain differs: the registration is one block later
        n0.prioritisetransaction(txid=txid, fee_delta=-10 * COIN)
        n0.generate(1)
        assert txid in n0.getrawmempool()
        n0.prioritisetransaction(txid=txid, fee_delta=10 * COIN)
        n0.generate(1)
        assert_equal(n0.getmineableinfo("&REORG")["start_height"], start + 1)
        assert_equal(n0.getmineableinfo("&REORG")["minted"], 0)
        assert_equal(n0.getassetdata("&REORG")["ipfs_hash"], IPFS)
        n0.generate(6)
        n0.reconsiderblock(block)  # the shorter branch stays inactive
        assert_equal(n0.getmineableinfo("&REORG")["start_height"], start + 1)
        sync_blocks([n0, n2])
        assert_equal(n2.getmineableinfo("&REORG"), n0.getmineableinfo("&REORG"))

    def reorg_competing(self):
        n0, n1, n2 = self.nodes
        self.log.info("Two chains register the same name with different terms; the longer one's registration wins")
        n0.transfer("RIVAL!", 1, n0.getnewaddress())
        n0.generate(1)
        n0.sendtoaddress(n2.getnewaddress(), 2000)
        n0.generate(1)
        sync_blocks([n0, n2])
        # Two registrations that spend the same owner token output
        on_n0 = self.raw_registration(n0, registration_script("&RIVAL", 1000 * COIN, 100 * COIN, 2).hex(), 500, ["RIVAL!"])
        on_n2 = self.raw_registration(n0, registration_script("&RIVAL", 3000 * COIN, 300 * COIN, 3, 0, 30 * COIN).hex(), 500, ["RIVAL!"])
        disconnect_nodes(n0, 2)
        n0.sendrawtransaction(on_n0)
        n0.generate(3)
        n2.sendrawtransaction(on_n2)
        n2.generate(6)
        assert_equal(n0.getmineableinfo("&RIVAL")["total"], 1000)
        assert_equal(n0.getmineableinfo("&RIVAL")["minted"], 100)
        assert_equal(n2.getmineableinfo("&RIVAL")["total"], 3000)
        connect_nodes_bi(self.nodes, 0, 2)
        sync_blocks([n0, n2])
        assert_equal(n0.getmineableinfo("&RIVAL")["total"], 3000)
        assert_equal(n0.getmineableinfo("&RIVAL")["minted"], 300)
        assert_equal(n0.listmineableassets(), n2.listmineableassets())
        assert_equal(n0.getrawmempool(), [])  # its own registration conflicts with the confirmed one
        assert_raises_rpc_error(-25, "Missing inputs", n0.sendrawtransaction, on_n0)
        n0.generate(3)
        assert_equal(n0.getmineableinfo("&RIVAL")["minted"], 600)
        sync_blocks([n0, n2])

    def below_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Reorg below activation: pending registrations leave the mempool, the registry is empty")
        tip = n0.getbestblockhash()
        before = n0.listmineableassets()
        disconnect_nodes(n0, 2)
        txid = n0.issuemineable("LOWCOIN", 1000, 100)
        assert txid in n0.getrawmempool()
        below = n0.getblockhash(self.since - 20)
        n0.invalidateblock(below)
        assert self.status(n0) != "active"
        assert_equal(n0.listmineableassets(), [])
        assert "mineable" not in n0.getblocktemplate()
        assert txid not in n0.getrawmempool()
        assert_raises_rpc_error(-32600, "not active", n0.issuemineable, "LOWCOIN", 1000, 100)
        n0.reconsiderblock(below)
        assert_equal(n0.getbestblockhash(), tip)
        assert_equal(n0.listmineableassets(), before)
        connect_nodes_bi(self.nodes, 0, 2)

    def restarts(self):
        n0, n1, n2 = self.nodes
        self.log.info("Restart, -reindex-chainstate and -reindex give the same registry and asset data")
        names = [a["name"] for a in n0.listmineableassets()]
        assert_equal(len(names), 10)

        def state():
            node = self.nodes[0]
            return node.listmineableassets(), [node.getassetdata(name) for name in names], node.listassets("&*", True)
        before = state()
        tip = n0.getbestblockhash()
        for extra in ([], ["-checklevel=4", "-checkblocks=20"], ["-reindex-chainstate"], ["-reindex"]):
            self.restart_node(0, self.extra_args[0] + ["-mocktime=%d" % (self.mocktime + 3600)] + extra)
            wait_until(lambda: self.nodes[0].getbestblockhash() == tip, err_msg="tip after %s" % extra, timeout=300)
            assert_equal(state(), before)

        self.log.info("Mining goes on")
        n0 = self.nodes[0]
        n0.generate(10)
        assert n0.getmineableinfo("&MYCOIN")["minted"] >= before[0][names.index("&MYCOIN")]["minted"] + 100


if __name__ == '__main__':
    MineableIssueTest().main()
