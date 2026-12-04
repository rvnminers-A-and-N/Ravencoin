#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""P2AH (pay-to-asset-hash) as part of assets_v2. docs/proposals/p2ah.md

Nodes:
  node0  wallet with the tokens, all indexes
  node1  second holder
  node2  assets_v2 never starts: the rules before P2AH

Set P2AH_OLD_RAVEND to a v4.8.0 ravend to use it as node2 instead.

Covers activation and the boundary, old hash locks, thresholds, unique assets as keys, chains, rings, assets, the
source of fees and change, signing by several holders, hash types, preimage encoding and size, restricted assets and
tags, operations from a token-controlled address, reorganisations, restart, reindex, rescan, and a node without the deployment.
"""

import os
import time
from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import (assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, hex_str_to_bytes,
                                 bytes_to_hex_str, set_node_times, sync_blocks, sync_mempools)
from test_framework.messages import CTransaction, from_hex, to_hex
from test_framework.script import CScript, hash160

NEVER = 4102444800  # Jan 1 2100
WINDOW = 144


def preimage(m, names):
    names = sorted(n.encode() for n in names)
    return bytes([m, len(names)]) + b"".join(bytes([len(n)]) + n for n in names)


def p2ah_script(raw):
    return b"\x76\xa9\x14" + hash160(raw) + b"\x87\x77"


def push(data):
    if len(data) < 76:
        return bytes([len(data)]) + data
    if len(data) < 256:
        return b"\x4c" + bytes([len(data)]) + data
    return b"\x4d" + len(data).to_bytes(2, "little") + data


class P2AHTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.v2_start = int(time.time()) + 3600
        vb = "-vbparams=assets_v2:%d:999999999999" % self.v2_start
        self.old_binary = os.getenv("P2AH_OLD_RAVEND")
        indexes = ["-assetindex", "-addressindex", "-spentindex", "-timestampindex", "-txindex", "-fallbackfee=0.0001"]
        self.extra_args = [
            indexes + [vb],
            indexes + [vb],
            # block script flags only (P2SH, WITNESS), so that it mines what policy refuses
            indexes + ["-promiscuousmempoolflags=2049"] + ([] if self.old_binary else ["-vbparams=assets_v2:%d:%d" % (NEVER, NEVER + 1)]),
        ]

    def setup_nodes(self):
        self.add_nodes(self.num_nodes, self.extra_args, False, binary=[None, None, self.old_binary])
        self.start_nodes()

    # ---- helpers

    def mine(self, n=1, nodes=None):
        hashes = self.nodes[0].generate(n)
        self.sync_blocks(nodes or self.live)
        return hashes

    def sync_blocks(self, nodes):
        """A real old node isn't a peer any more after activation: hand it the blocks"""
        n0, n2 = self.nodes[0], self.nodes[2]
        if self.old_binary and n2 in nodes:
            height = n2.getblockcount()
            while n2.getblockhash(height) != n0.getblockhash(height):
                height -= 1
            for h in range(height + 1, n0.getblockcount() + 1):
                n2.submitblock(n0.getblock(n0.getblockhash(h), False))
        sync_blocks(nodes)

    def status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"]

    def issue(self, *names):
        for name in names:
            self.nodes[0].issue(name, 1000)
        self.mine()

    def vout(self, txid, address, asset=None, node=None):
        node = node or self.nodes[0]
        for out in node.getrawtransaction(txid, 1)["vout"]:
            spk = out["scriptPubKey"]
            if address in spk.get("addresses", []) and (spk.get("asset", {}).get("name") == asset):
                return out["n"], out
        raise AssertionError("no output of %s to %s (%s)" % (txid, address, asset))

    def token(self, name, node=None):
        node = node or self.nodes[0]
        out = node.listmyassets(name, True)[name]["outpoints"][0]
        return {"txid": out["txid"], "vout": out["vout"]}

    def coin(self, amount=5, node=None):
        node = node or self.nodes[0]
        for u in node.listunspent():
            if u["spendable"] and u["amount"] > amount and u.get("confirmations", 0) > 0:
                return u
        raise AssertionError("no coin")

    def prev(self, utxo, raw=None, node=None):
        """prevtxs entry for an unspent output"""
        node = node or self.nodes[0]
        out = node.gettxout(utxo["txid"], utxo["vout"])
        entry = {"txid": utxo["txid"], "vout": utxo["vout"], "scriptPubKey": out["scriptPubKey"]["hex"], "amount": out["value"]}
        if raw is not None:
            entry["assetAuthPreimage"] = bytes_to_hex_str(raw)
        return entry

    def raw_spend(self, tca_inputs, tokens, outputs, fee=True, node=None):
        """Sign a transaction that spends P2AH outputs, with the wallet's tokens, without the wallet's own checks"""
        node = node or self.nodes[0]
        inputs = [u for u, _ in tca_inputs] + tokens
        prevs = [self.prev(u, raw) for u, raw in tca_inputs]
        outputs = dict(outputs)
        if fee:
            c = self.coin(node=node)
            inputs.append({"txid": c["txid"], "vout": c["vout"]})
            outputs[node.getnewaddress()] = c["amount"] - Decimal("0.1")
        raw = node.createrawtransaction(inputs, outputs)
        return node.signrawtransaction(raw, prevs, None, "ALL", True)["hex"]

    def set_script_sig(self, hextx, i, script):
        tx = from_hex(CTransaction(), hextx)
        tx.vin[i].scriptSig = CScript(script)
        return to_hex(tx)

    def snapshot(self, node, addresses, tags=()):
        """Everything the indexes say about some addresses"""
        result = {}
        for a in addresses:
            deltas = sorted((d["assetName"] if "assetName" in d else "RVN", d["satoshis"], d["txid"], d["index"], d["height"])
                            for d in node.getaddressdeltas({"addresses": [a]}))
            utxos = sorted((u["txid"], u["outputIndex"], u["satoshis"]) for u in node.getaddressutxos({"addresses": [a]}))
            # a disconnected receipt leaves an entry of 0
            balances = {k: v for k, v in node.listassetbalancesbyaddress(a).items() if v}
            result[a] = [balances, deltas, utxos, sorted(node.listtagsforaddress(a)),
                         sorted(node.listaddressrestrictions(a))]
            for tag in tags:
                result[a].append(node.checkaddresstag(a, tag))
        return result

    # ---- tests

    def test_before_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Before activation: refused by wallet and mempool")
        n0.generate(432)
        self.sync_all()
        assert_equal(self.status(n0), "defined")
        for name in ("ACME", "BETA", "GAMMA", "OLD"):
            n0.issue(name, 1000)
        self.sync_all()
        self.mine()

        self.acme = n0.getassetauthaddress("ACME")
        assert_equal(self.acme["address"], n0.createassetauthaddress(1, ["ACME!"])["address"])
        assert_equal(self.acme["preimage"], bytes_to_hex_str(preimage(1, ["ACME!"])))
        assert_equal(self.acme["hash"], bytes_to_hex_str(hash160(preimage(1, ["ACME!"]))))
        assert_equal(self.acme["warnings"], [])
        address = self.acme["address"]
        assert_equal(n0.getassetauthaddress("NOSUCH")["warnings"], ["NOSUCH! is not issued on this chain"])
        assert_raises_rpc_error(-8, "has no owner token", n0.getassetauthaddress, "#KYC")

        assert_raises_rpc_error(None, "not active yet", n0.sendtoaddress, address, 1)
        assert_raises_rpc_error(None, "not active yet", n0.transfer, "OLD", 1, address)
        assert_raises_rpc_error(-32600, "not active", n0.spendassetauth, address, {n0.getnewaddress(): 1})
        c = self.coin()
        raw = n0.createrawtransaction([{"txid": c["txid"], "vout": c["vout"]}], {address: c["amount"] - Decimal("0.1")})
        signed = n0.signrawtransaction(raw)["hex"]
        assert_raises_rpc_error(-26, "assets-v2-not-active", n0.sendrawtransaction, signed)
        # tags in the typed form as well, and no tag is written for a script hash in the untyped form
        n0.issuequalifierasset("#EARLY", 5)
        self.mine()
        assert_raises_rpc_error(-32600, "not active", n0.addtagtoaddress, "#EARLY", address)
        redeem = n0.decodescript("51")["p2sh"]
        assert_raises_rpc_error(-32600, "not active", n0.addtagtoaddress, "#EARLY", redeem)

        self.log.info("Outputs of the form in blocks before activation are hash locks")
        assert_equal(n0.listassetauthaddresses(), [])
        self.old_coins = [self.coinbase_to(address)]

    def coinbase_to(self, address):
        n0 = self.nodes[0]
        block = n0.generatetoaddress(1, address)[0]
        self.sync_blocks(self.live)
        txid = n0.getblock(block)["tx"][0]
        return {"txid": txid, "vout": 0, "amount": n0.gettxout(txid, 0)["value"]}

    def test_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Signal and activate")
        address = self.acme["address"]
        mocktime = self.v2_start + 60
        while True:
            set_node_times(self.nodes, mocktime)
            state = n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"]
            left = WINDOW - (n0.getblockcount() + 1) % WINDOW
            if state == "locked_in":
                # the last block before activation, then the first with it
                self.mine(left - 1)
                assert_equal(self.status(n0), "locked_in")
                self.old_coins.append(self.coinbase_to(address))
                assert_equal(self.status(n0), "active")
                self.activation_height = n0.getblockcount() + 1
                assert_equal(self.activation_height % WINDOW, 0)
                self.new_coin = self.coinbase_to(address)
                assert_equal(n0.getblockcount(), self.activation_height)
                break
            self.mine(left)
            mocktime += left
        self.mocktime = mocktime
        assert_equal(self.status(n1), "active")
        if not self.old_binary:
            assert_equal(self.status(n2), "defined")

        self.log.info("Coins from before stay hash locks, coins from the first block are P2AH")
        self.mine(100)
        raw = preimage(1, ["ACME!"])
        # A chain may instead cover early coins: the same transactions are refused then
        c = self.old_coins[0]
        hextx = n0.createrawtransaction([{"txid": c["txid"], "vout": 0}], {n0.getnewaddress(): c["amount"] - Decimal("0.1")})
        hextx = self.set_script_sig(hextx, 0, push(raw))
        self.restart_node(1, self.extra_args[1] + ["-assetauthearlycoins=1"])
        set_node_times([n1], self.mocktime)
        assert_raises_rpc_error(-26, "bad-txns-assetauth-insufficient-owner-movement", n1.sendrawtransaction, hextx)
        self.restart_node(1, self.extra_args[1])
        set_node_times([n1], self.mocktime)
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 1, 2)
        for c in self.old_coins:
            hextx = n0.createrawtransaction([{"txid": c["txid"], "vout": 0}], {n0.getnewaddress(): c["amount"] - Decimal("0.1")})
            hextx = self.set_script_sig(hextx, 0, push(raw))
            assert_equal(n0.verifyassetauth(hextx)["inputs"], [])
            n0.sendrawtransaction(hextx)
        hextx = n0.createrawtransaction([{"txid": self.new_coin["txid"], "vout": 0}], {n0.getnewaddress(): self.new_coin["amount"] - Decimal("0.1")})
        hextx = self.set_script_sig(hextx, 0, push(raw))
        assert_raises_rpc_error(-26, "bad-txns-assetauth-insufficient-owner-movement", n0.sendrawtransaction, hextx)
        assert_equal(n0.verifyassetauth(hextx)["valid"], False)
        self.unauthorised = hextx
        self.mine()
        assert_equal(n0.getaddressbalance({"addresses": [address]})["balance"], int(self.new_coin["amount"] * 100000000))
        # Nodes without the deployment agree on all of it so far
        assert_equal(n2.getbestblockhash(), n0.getbestblockhash())

        self.log.info("The wallet watches the token-controlled addresses of its tokens, and doesn't see old coins as theirs")
        tcas = {v["address"]: v for v in n0.listassetauthaddresses()}
        assert_equal(tcas[address]["balance"], self.new_coin["amount"])
        assert_equal(tcas[address]["held_by_wallet"], ["ACME!"])
        for name in ("BETA!", "GAMMA!", "OLD!"):
            assert n0.getassetauthaddress(name)["address"] in tcas
        n0.rescanblockchain()
        assert_equal([u["txid"] for u in n0.listassetauthutxos(address)], [self.new_coin["txid"]])

    def test_block_rules(self):
        """Blocks that break the rules, mined by the node without them"""
        n0, n1, n2 = self.nodes
        self.log.info("A block with an unauthorised spend is refused")
        self.refuse_block(self.unauthorised)

        self.log.info("Hash types other than ALL on any input are refused, in the mempool and in blocks")
        raw = preimage(1, ["ACME!"])
        tok = self.token("ACME!")
        c = self.coin()
        dest, tdest = n0.getnewaddress(), n0.getnewaddress()
        outputs = {dest: self.new_coin["amount"] + c["amount"] - Decimal("0.1"), tdest: {"transfer": {"ACME!": 1}}}
        inputs = [{"txid": self.new_coin["txid"], "vout": 0}, tok, {"txid": c["txid"], "vout": c["vout"]}]
        unsigned = n0.createrawtransaction(inputs, outputs)
        prevs = [self.prev(inputs[0], raw)]
        for kind in ("ALL|ANYONECANPAY", "NONE", "SINGLE", "NONE|ANYONECANPAY", "SINGLE|ANYONECANPAY"):
            assert_raises_rpc_error(-8, "SIGHASH_ALL", n0.signrawtransaction, unsigned, prevs, None, kind, True)
        good = n0.signrawtransaction(unsigned, prevs, None, "ALL", True)
        assert good["complete"]
        # sign each key input with another type on the node that doesn't know the rule
        for u, name in ((tok, "token"), (c, "fee")):
            txout = n0.gettxout(u["txid"], u["vout"])
            key = n0.dumpprivkey(txout["scriptPubKey"]["addresses"][0])
            for kind in ("ALL|ANYONECANPAY", "NONE", "SINGLE") if name == "token" else ("ALL|ANYONECANPAY", "NONE"):
                i = 1 if name == "token" else 2
                other = n2.signrawtransaction(self.set_script_sig(good["hex"], i, b""), [self.prev(u)], [key], kind)["hex"]
                other_sig = from_hex(CTransaction(), other).vin[i].scriptSig
                bad = self.set_script_sig(good["hex"], i, other_sig)
                assert_raises_rpc_error(-26, "Signature hash type missing or not understood", n0.sendrawtransaction, bad)
        self.refuse_block(bad)

        self.log.info("Encodings of the preimage")
        for script, reason in ((b"\x4c" + push(raw), "bad-txns-assetauth-bad-scriptsig"),
                               (b"\x4d" + len(raw).to_bytes(2, "little") + raw, "bad-txns-assetauth-bad-scriptsig"),
                               (b"\x51" + push(raw), "bad-txns-assetauth-bad-scriptsig"),
                               (push(raw) + b"\x61", "bad-txns-assetauth-bad-scriptsig"),
                               (b"", "bad-txns-assetauth-bad-scriptsig"),
                               (push(preimage(1, ["BETA!"])), "bad-txns-assetauth-hash-mismatch"),
                               (push(raw + b"\x00"), "bad-txns-assetauth-bad-preimage"),
                               (push(b"\x02" + raw[1:]), "bad-txns-assetauth-bad-preimage"),
                               (push(b"\x10" + raw[1:]), "bad-txns-assetauth-bad-preimage")):
            assert_raises_rpc_error(-26, reason, n0.sendrawtransaction, self.set_script_sig(good["hex"], 0, script))
        # one of them is valid for the script alone: PUSHDATA1 reveals the same bytes
        self.refuse_block(self.set_script_sig(good["hex"], 0, b"\x4c" + push(raw)))

        self.log.info("The right one is accepted, and its txid can't be changed by anybody")
        n0.sendrawtransaction(good["hex"])
        sync_mempools(self.nodes[0:2])
        self.mine()
        assert_equal(n0.getaddressbalance({"addresses": [self.acme["address"]]})["balance"], 0)

    def refuse_block(self, hextx):
        n0, n1, n2 = self.nodes
        self.sync_blocks(self.nodes)
        disconnect_nodes(n1, 2)
        tip = n0.getbestblockhash()
        n2.sendrawtransaction(hextx, True)
        block = n2.generate(1)[0]
        assert n2.getrawmempool() == []
        assert_equal(n0.submitblock(n2.getblock(block, False)) is None, False)
        assert_equal(n0.getbestblockhash(), tip)
        n2.invalidateblock(block)
        n2.clearmempool()
        # the same height again without it
        self.mine(2, self.nodes[0:2])
        connect_nodes_bi(self.nodes, 1, 2)
        self.sync_blocks(self.nodes)

    def test_thresholds(self):
        n0, n1, n2 = self.nodes
        self.log.info("2-of-3 over owner tokens and uniques")
        n0.issueunique("ACME", ["CFO", "CTO"])
        self.mine()
        names = ["ACME!", "ACME#CFO", "ACME#CTO"]
        tca = n0.addassetauthaddress(2, names)
        assert_equal(tca["owner_assets"], sorted(names))
        raw = preimage(2, names)
        assert_equal(tca["preimage"], bytes_to_hex_str(raw))
        txid = n0.sendtoaddress(tca["address"], 10)
        self.mine()
        n, _ = self.vout(txid, tca["address"])
        utxo = {"txid": txid, "vout": n}
        dest = n1.getnewaddress()

        def outs(tokens):
            o = {n0.getnewaddress(): {"transfer": {t: 1}} for t in tokens}
            o[dest] = 10
            return o
        for tokens in (["ACME!"], ["ACME#CTO"]):
            hextx = self.raw_spend([(utxo, raw)], [self.token(t) for t in tokens], outs(tokens))
            assert_raises_rpc_error(-26, "bad-txns-assetauth-insufficient-owner-movement", n0.sendrawtransaction, hextx)
        # fungible units and other uniques don't count
        n0.issueunique("BETA", ["CFO"])
        self.mine()
        hextx = self.raw_spend([(utxo, raw)], [self.token("ACME#CFO"), self.token("BETA#CFO")], outs(["ACME#CFO", "BETA#CFO"]))
        assert_raises_rpc_error(-26, "bad-txns-assetauth-insufficient-owner-movement", n0.sendrawtransaction, hextx)
        hextx = self.raw_spend([(utxo, raw)], [self.token("ACME#CFO"), self.token("ACME#CTO")], outs(["ACME#CFO", "ACME#CTO"]))
        result = n0.verifyassetauth(hextx)
        assert_equal((result["valid"], result["inputs"][0]["moved"]), (True, ["ACME#CFO", "ACME#CTO"]))
        n0.sendrawtransaction(hextx)
        self.mine()
        assert_equal(n1.getreceivedbyaddress(dest), 10)

        self.log.info("A unique as the only key, through the wallet")
        cfo = n0.getassetauthaddress("ACME#CFO")["address"]
        n0.sendtoaddress(cfo, 20)
        n0.transfer("BETA", 50, cfo)
        self.mine()
        before = n0.listassetauthutxos(cfo)
        assert_equal(len(before), 2)
        spend = n0.spendassetauth(cfo, {n1.getnewaddress(): 5, n1.getnewaddress(): {"transfer": {"BETA": 20}}})
        assert_equal(spend["owner_assets_moved"], ["ACME#CFO"])
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(cfo), {"BETA": 30})

        self.log.info("The largest preimage: 15 of 15, 31 byte names")
        base = "ABCDEFGHIJKLMNOPQRSTUVWXYZ01"
        big = [base + "%02d" % i for i in range(15)]
        for name in big:
            n0.issue(name, 1)
        self.mine()
        tca = n0.addassetauthaddress(15, [b + "!" for b in big])
        assert_equal(len(tca["preimage"]) // 2, 482)
        n0.sendtoaddress(tca["address"], 3)
        self.mine()
        spend = n0.spendassetauth(tca["address"], {n1.getnewaddress(): 1})
        assert_equal(len(spend["owner_assets_moved"]), 15)
        self.mine()
        assert_raises_rpc_error(-8, "larger than 15", n0.createassetauthaddress, 1, [base + "%02d!" % i for i in range(16)])

    def test_fee_and_change(self):
        n0, n1, n2 = self.nodes
        self.log.info("Change goes back to its source")
        self.issue("FEES")
        tca = n0.getassetauthaddress("FEES")["address"]

        def values(txid):
            tx = n0.getrawtransaction(txid, 1)
            to_tca = sum(o["value"] for o in tx["vout"] if tca in o["scriptPubKey"].get("addresses", []))
            own = [o for o in tx["vout"] if o["value"] > 0 and tca not in o["scriptPubKey"].get("addresses", [])]
            return to_tca, own, tx

        # the token-controlled address pays: its change returns, nothing of the wallet's coin moves
        n0.sendtoaddress(tca, 100)
        self.mine()
        dest = n1.getnewaddress()
        spend = n0.spendassetauth(tca, {dest: 40})
        to_tca, own, tx = values(spend["txid"])
        assert_equal(to_tca, 60 - spend["fee"])
        assert_equal([o["scriptPubKey"]["addresses"] for o in own], [[dest]])
        self.mine()
        # the same said explicitly, and with "vault", the deprecated name of that value
        for value in ("address", "vault"):
            before = sum(u["amount"] for u in n0.listassetauthutxos(tca))
            spend = n0.spendassetauth(tca, {dest: 5}, "", "", {"fee_from": value})
            to_tca, own, tx = values(spend["txid"])
            assert_equal(to_tca, before - 5 - spend["fee"])
            assert_equal([o["scriptPubKey"]["addresses"] for o in own], [[dest]])
            self.mine()
        assert_raises_rpc_error(-8, 'fee_from must be "address" or "wallet"', n0.spendassetauth, tca, {dest: 5}, "", "", {"fee_from": "key"})

        # the wallet pays: the token-controlled address's change is exact, the wallet's change is the wallet's
        balance = sum(u["amount"] for u in n0.listassetauthutxos(tca))
        spend = n0.spendassetauth(tca, {dest: 10}, "", "", {"fee_from": "wallet"})
        to_tca, own, tx = values(spend["txid"])
        assert_equal(to_tca, balance - 10)
        mine = [o for o in own if o["scriptPubKey"]["addresses"] != [dest]]
        assert_equal(len(mine), 1)
        assert n0.validateaddress(mine[0]["scriptPubKey"]["addresses"][0])["ismine"]
        self.mine()

        # assets only: the token-controlled address has no coin for the fee, so the wallet pays, and gets its change
        self.issue("FEESB")
        tca = n0.getassetauthaddress("FEESB")["address"]
        n0.transfer("FEES", 10, tca)
        self.mine()
        spend = n0.spendassetauth(tca, {dest: {"transfer": {"FEES": 4}}})
        to_tca, own, tx = values(spend["txid"])
        assert_equal(to_tca, 0)
        assert_equal(len(own), 1)
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(tca), {"FEES": 6})
        assert_equal(n0.getaddressbalance({"addresses": [tca]})["balance"], 0)

        # the token-controlled address can't pay the outputs: refused, the wallet doesn't
        assert_raises_rpc_error(-6, "Insufficient funds at the P2AH address", n0.spendassetauth, tca, {dest: 1})

        self.log.info("Where tokens go")
        spend = n0.spendassetauth(tca, {dest: {"transfer": {"FEES": 1}}})
        fresh = spend["owner_asset_destinations"][0]
        self.mine()
        spend = n0.spendassetauth(tca, {dest: {"transfer": {"FEES": 1}}}, "", "", {"root_change": "same"})
        assert_equal(spend["owner_asset_destinations"], [fresh])
        self.mine()
        there = n1.getnewaddress()
        spend = n0.spendassetauth(tca, {dest: {"transfer": {"FEES": 1}}}, "", "", {"token_outputs": {"FEESB!": there}})
        assert_equal(spend["owner_asset_destinations"], [there])
        self.mine()
        # the token is gone, and with it the token-controlled address
        assert_raises_rpc_error(-4, "cannot authorize", n0.spendassetauth, tca, {dest: {"transfer": {"FEES": 1}}})
        assert tca in [v["address"] for v in n1.listassetauthaddresses()]
        n1.rescanblockchain()
        n1.spendassetauth(tca, {n1.getnewaddress(): {"transfer": {"FEES": 1}}})
        sync_mempools(self.nodes[0:2])
        self.mine()

    def test_deposits(self):
        n0, n1, n2 = self.nodes
        self.log.info("Deposits that nobody could undo are refused")
        self.issue("LOCKA", "LOCKB")
        a, b = n0.getassetauthaddress("LOCKA")["address"], n0.getassetauthaddress("LOCKB")["address"]
        assert_raises_rpc_error(None, "lock it for ever", n0.transfer, "LOCKA!", 1, a)
        n0.transfer("LOCKA!", 1, b)
        self.mine()
        assert_raises_rpc_error(None, "lock it for ever", n0.transfer, "LOCKB!", 1, a)
        # 1-of-2 with a key outside is fine
        either = n0.addassetauthaddress(1, ["LOCKA!", "LOCKB!"])["address"]
        assert_raises_rpc_error(None, "lock it for ever", n0.transfer, "LOCKB!", 1, either)
        recover = n0.addassetauthaddress(1, ["ACME!", "LOCKB!"])["address"]
        n0.transfer("LOCKB!", 1, recover)
        self.mine()
        unissued = n0.addassetauthaddress(1, ["NOTYET!"])
        assert_equal(unissued["warnings"], ["NOTYET! is not issued on this chain"])
        assert_raises_rpc_error(None, "has not been issued", n0.sendtoaddress, unissued["address"], 1)

        self.log.info("Consensus refuses a ring, whoever made it")
        self.issue("RINGA", "RINGB")
        ra, rb = preimage(1, ["RINGA!"]), preimage(1, ["RINGB!"])
        ta, tb = self.token("RINGA!"), self.token("RINGB!")
        aa, ab = n0.getassetauthaddress("RINGA")["address"], n0.getassetauthaddress("RINGB")["address"]
        c = self.coin()
        hextx = n0.signrawtransaction(n0.createrawtransaction(
            [ta, tb, {"txid": c["txid"], "vout": c["vout"]}],
            {ab: {"transfer": {"RINGA!": 1}}, aa: {"transfer": {"RINGB!": 1}}, n0.getnewaddress(): c["amount"] - Decimal("0.1")}))["hex"]
        txid = n0.sendrawtransaction(hextx)
        self.mine()
        ua = {"txid": txid, "vout": self.vout(txid, ab, "RINGA!")[0]}
        ub = {"txid": txid, "vout": self.vout(txid, aa, "RINGB!")[0]}
        hextx = self.raw_spend([(ua, rb), (ub, ra)], [], {n0.getnewaddress(): {"transfer": {"RINGA!": 1}}, n0.getnewaddress(): {"transfer": {"RINGB!": 1}}})
        assert_raises_rpc_error(-26, "bad-txns-assetauth-insufficient-owner-movement", n0.sendrawtransaction, hextx)
        assert_raises_rpc_error(-4, "cannot authorize", n0.spendassetauth, aa, {n0.getnewaddress(): 1})

    def test_chain(self):
        n0, n1, n2 = self.nodes
        self.log.info("Chained authority, three deep")
        self.issue("CHA", "CHB", "CHC")
        va, vb, vc = [n0.getassetauthaddress(x)["address"] for x in ("CHA", "CHB", "CHC")]
        n0.transfer("CHB!", 1, va)
        n0.transfer("CHC!", 1, vb)
        n0.sendtoaddress(vc, 10)
        self.mine()
        spend = n0.spendassetauth(vc, {n1.getnewaddress(): 4})
        moved = dict(zip(spend["owner_assets_moved"], spend["owner_asset_destinations"]))
        assert_equal(sorted(moved), ["CHA!", "CHB!", "CHC!"])
        assert_equal((moved["CHB!"], moved["CHC!"]), (va, vb))
        assert moved["CHA!"] not in (va, vb, vc)
        assert_equal(len(n0.verifyassetauth(n0.getrawtransaction(spend["txid"]))["inputs"]), 3)
        self.mine()

        self.log.info("Without the root it stops")
        rc = [u for u in n0.listassetauthutxos(vc)][0]
        lb = [u for u in n0.listassetauthutxos(va)][0]
        lc = [u for u in n0.listassetauthutxos(vb)][0]
        ins = [({"txid": u["txid"], "vout": u["vout"]}, preimage(1, [k])) for u, k in ((rc, "CHC!"), (lc, "CHB!"), (lb, "CHA!"))]
        outs = {va: {"transfer": {"CHB!": 1}}, vb: {"transfer": {"CHC!": 1}}, n1.getnewaddress(): 1}
        hextx = self.raw_spend(ins, [], outs)
        assert_raises_rpc_error(-26, "bad-txns-assetauth-insufficient-owner-movement", n0.sendrawtransaction, hextx)
        hextx = self.raw_spend(ins, [self.token("CHA!")], dict(outs, **{n0.getnewaddress(): {"transfer": {"CHA!": 1}}}))
        assert_equal(n0.verifyassetauth(hextx)["valid"], True)

        self.log.info("Custody of a link can change in the same spend")
        spend = n0.spendassetauth(vc, {n1.getnewaddress(): 1}, "", "", {"token_outputs": {"CHB!": n0.getnewaddress()}})
        self.mine()
        assert_equal(n0.listassetauthutxos(va), [])
        self.chain_tcas = [va, vb, vc]

    def test_holders(self):
        n0, n1, n2 = self.nodes
        self.log.info("Several holders sign one raw transaction")
        self.issue("HOLDA", "HOLDB", "HOLDC")
        holder_address = n1.getnewaddress()
        n0.transfer("HOLDB!", 1, holder_address)
        n0.transfer("HOLDC!", 1, n1.getnewaddress())
        names = ["HOLDA!", "HOLDB!", "HOLDC!"]
        tca = n0.addassetauthaddress(2, names)["address"]
        n0.sendtoaddress(tca, 50)
        self.mine()
        dest = n1.getnewaddress()
        assert_raises_rpc_error(-4, "cannot authorize", n0.spendassetauth, tca, {dest: 20})
        assert_raises_rpc_error(-4, "cannot authorize", n0.createassetauthtx, tca, {dest: 20})
        root = self.token("HOLDB!", n1)
        assert_raises_rpc_error(-8, "does not hold it", n0.createassetauthtx, tca, {dest: 20}, {"roots": {"HOLDC!": root}})
        tx = n0.createassetauthtx(tca, {dest: 20}, {"roots": {"HOLDB!": root}})
        assert_equal(sorted(tx["required_tokens"]), ["HOLDA!", "HOLDB!"])
        assert_equal(list(tx["preimages"]), [tca])

        # signing needs consent, and the refusal says what would be spent
        assert_raises_rpc_error(-8, "HOLDA! authorises this transaction to spend: 50.00 RVN from " + tca, n0.signrawtransaction, tx["hex"], tx["prevtxs"])
        assert_raises_rpc_error(-8, "HOLDB! authorises", n1.signrawtransaction, tx["hex"], tx["prevtxs"])
        # also when the other side leaves the token-controlled address input out of what it tells
        assert_raises_rpc_error(-8, "Signing for HOLDB!", n1.signrawtransaction, tx["hex"])
        one = n0.signrawtransaction(tx["hex"], tx["prevtxs"], None, "ALL", True)
        assert_equal(one["complete"], False)
        assert_raises_rpc_error(-26, "mandatory-script-verify-flag-failed", n0.sendrawtransaction, one["hex"])
        # one after the other
        both = n1.signrawtransaction(one["hex"], tx["prevtxs"], None, "ALL", True)
        assert_equal(both["complete"], True)
        assert_equal(n1.verifyassetauth(both["hex"])["valid"], True)
        # or side by side
        two = n1.signrawtransaction(tx["hex"], tx["prevtxs"], None, "ALL", True)
        assert_equal(n0.combinerawtransaction([one["hex"], two["hex"]]), both["hex"])
        # a change after signing breaks it
        changed = from_hex(CTransaction(), both["hex"])
        changed.vout[0].nValue -= 1
        assert_raises_rpc_error(-26, "mandatory-script-verify-flag-failed", n0.sendrawtransaction, to_hex(changed))
        txid = n0.sendrawtransaction(both["hex"])
        self.mine()
        assert_equal(n1.getreceivedbyaddress(dest), 20)
        assert_equal(self.vout(txid, holder_address, "HOLDB!")[1]["scriptPubKey"]["asset"]["amount"], 1)

        self.log.info("The other holder never watched the token-controlled address: it gets the preimage with the transaction")
        txid = n0.sendtoaddress(tca, 1)
        self.mine()
        assert_equal(n1.getassetauthinfo(tca)["known"], True)

        # signing for a token that no spent token-controlled address names needs no consent
        c = self.coin()
        raw = n0.createrawtransaction([self.token("HOLDA!"), {"txid": c["txid"], "vout": c["vout"]}],
                                      {n0.getnewaddress(): {"transfer": {"HOLDA!": 1}}, n0.getnewaddress(): c["amount"] - Decimal("0.1")})
        assert n0.signrawtransaction(raw)["complete"]

    def test_restricted(self):
        n0, n1, n2 = self.nodes
        self.log.info("Tags and freezes of P2AH and P2SH holders")
        n0.issuequalifierasset("#KYC", 10)
        n0.issue("SEC", 1000)
        self.mine()
        mine = n0.getnewaddress()
        n0.addtagtoaddress("#KYC", mine)
        self.mine()
        n0.issuerestrictedasset("$SEC", 10000, "#KYC", mine)
        self.mine()
        tca = n0.getassetauthaddress("ACME")["address"]
        twin = twin_address(n0, tca)
        p2sh = n0.addmultisigaddress(1, [n0.getnewaddress()])
        for address in (tca, p2sh):
            assert_raises_rpc_error(-8, None, n0.transfer, "$SEC", 100, address)

        txid = n0.addtagtoaddress("#KYC", tca)[0]
        data = [o["scriptPubKey"] for o in n0.getrawtransaction(txid, 1)["vout"] if o["scriptPubKey"]["type"] == "nullassetdata"]
        assert_equal(len(data), 1)
        assert_equal(data[0]["asset_data"]["holder_type"], "assetauth")
        assert_equal(data[0]["asset_data"]["address"], tca)
        assert data[0]["hex"].startswith("c01503" + self.acme["hash"])
        n0.addtagtoaddress("#KYC", p2sh)
        self.mine()
        assert_equal(n0.checkaddresstag(tca, "#KYC"), True)
        assert_equal(n0.checkaddresstag(p2sh, "#KYC"), True)
        # a tag of the token-controlled address is not a tag of the key hash of the same bytes, nor the other way
        assert_equal(n0.checkaddresstag(twin, "#KYC"), False)
        assert_equal(n1.checkaddresstag(tca, "#KYC"), True)
        # the node without the deployment read the same blocks and recorded nothing
        self.sync_blocks(self.nodes)
        assert_equal(n2.checkaddresstag(twin, "#KYC"), False)

        self.log.info("A block with a restricted asset on a tagged token-controlled address stops the old node")
        disconnect_nodes(n1, 2)
        self.live = self.nodes[0:2]
        self.fork_height = n0.getblockcount()
        n0.transfer("$SEC", 100, tca)
        self.mine()
        assert n2.submitblock(n0.getblock(n0.getbestblockhash(), False)) is not None
        assert_equal(n2.getblockcount(), self.fork_height)
        n0.transfer("$SEC", 50, p2sh)
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(tca)["$SEC"], 100)
        assert_equal(n0.listassetbalancesbyaddress(p2sh)["$SEC"], 50)

        self.log.info("Out of the token-controlled address: to tagged holders only, change included")
        n0.sendtoaddress(tca, 10)
        self.mine()
        untagged, tagged = n1.getnewaddress(), n1.getnewaddress()
        n0.addtagtoaddress("#KYC", tagged)
        self.mine()
        assert_raises_rpc_error(-4, "Transaction was rejected", n0.spendassetauth, tca, {untagged: {"transfer": {"$SEC": 5}}})
        n0.spendassetauth(tca, {tagged: {"transfer": {"$SEC": 5}}})
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(tca)["$SEC"], 95)

        self.log.info("Freeze")
        n0.freezeaddress("$SEC", tca)
        self.mine()
        assert_equal(n0.checkaddressrestriction(tca, "$SEC"), True)
        assert_equal(n0.checkaddressrestriction(twin, "$SEC"), False)
        assert_raises_rpc_error(-4, "Transaction was rejected", n0.spendassetauth, tca, {tagged: {"transfer": {"$SEC": 5}}})
        # other contents move
        n0.spendassetauth(tca, {tagged: 1})
        self.mine()
        n0.unfreezeaddress("$SEC", tca)
        self.mine()
        n0.spendassetauth(tca, {tagged: {"transfer": {"$SEC": 5}}})
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(tca)["$SEC"], 90)

        self.log.info("One change per asset and holder, the burn, and the authority")
        qual = self.token("#KYC")
        amount = n0.listmyassets("#KYC", True)["#KYC"]["outpoints"][0]["amount"]
        other = n0.getassetauthaddress("BETA")["address"]
        c = self.coin(5)
        base = [qual, {"txid": c["txid"], "vout": c["vout"]}]
        typed = "c01503" + n0.getassetauthaddress("BETA")["hash"] + "06" + "04" + b"#KYC".hex() + "01"

        burn = n0.getrawtransaction(txid, 1)
        burn_address = [o["scriptPubKey"]["addresses"][0] for o in burn["vout"] if o["value"] == Decimal("0.1")][0]

        def build(scripts, burns, move=True):
            outputs = {n0.getnewaddress(): c["amount"] - Decimal("2")}
            if burns:
                outputs[burn_address] = Decimal("0.1") * burns
            if move:
                outputs[n0.getnewaddress()] = {"transfer": {"#KYC": amount}}
            tx = from_hex(CTransaction(), n0.createrawtransaction(base if move else base[1:], outputs))
            for s in scripts:
                tx.vout.insert(0, type(tx.vout[0])(0, CScript(hex_str_to_bytes(s))))
            return n0.signrawtransaction(to_hex(tx), [], None, "ALL", True)["hex"]
        assert_raises_rpc_error(-26, "burn-fee-for-adding-tags", n0.sendrawtransaction, build([typed], 0))
        assert_raises_rpc_error(-26, "only-one-change-per-asset-address", n0.sendrawtransaction, build([typed, typed], 2))
        assert_raises_rpc_error(-26, "without-asset-transfer", n0.sendrawtransaction, build([typed], 1, False))
        untyped = "c014" + "22" * 20 + "06" + "04" + b"#KYC".hex() + "01"
        assert_raises_rpc_error(-26, "typed-and-untyped", n0.sendrawtransaction, build([typed, untyped], 1))
        for bad in (typed.replace("c01503", "c01501", 1), typed.replace("c01503", "c01504", 1), typed[:-2] + "02", typed + "00",
                    "c02104" + "11" * 32 + "06" + "04" + b"#KYC".hex() + "01"):
            assert_raises_rpc_error(-26, "bad-txns-null-data-typed", n0.sendrawtransaction, build([bad], 1))
        n0.sendrawtransaction(build([typed], 1))
        self.mine()
        assert_equal(n0.checkaddresstag(other, "#KYC"), True)
        self.tagged = [tca, p2sh, other, twin, tagged]

    def test_operations(self):
        n0, n1, n2 = self.nodes
        # (here, because a real 4.8.0 node stops at assets on P2SH as well)
        self.log.info("A root behind a 2-of-2 P2SH")
        self.issue("MSROOT")
        k0, k1 = n0.getnewaddress(), n0.getnewaddress()
        ms = n0.addmultisigaddress(2, [k0, k1])
        n0.transfer("MSROOT!", 1, ms)
        mstca = n0.getassetauthaddress("MSROOT")["address"]
        n0.addassetauthaddress(1, ["MSROOT!"])
        n0.sendtoaddress(mstca, 5)
        self.mine()
        spend = n0.spendassetauth(mstca, {n1.getnewaddress(): 1})
        assert_equal(spend["owner_asset_destinations"], [ms])
        self.mine()

        self.log.info("Using a token that is held at a token-controlled address")
        self.issue("OPSKEY", "OPS")
        n0.issuequalifierasset("#OPS", 10)
        self.mine()
        tca = n0.getassetauthaddress("OPSKEY")["address"]
        n0.transfer("OPS!", 1, tca)
        n0.transferqualifier("#OPS", 10, tca)
        self.mine()
        to = n0.getnewaddress()
        assert_raises_rpc_error(None, None, n0.reissue, "OPS", 5, to)
        n0.walletassetauthop(tca, "reissue", {"asset_name": "OPS", "qty": 5, "to_address": to})
        self.mine()
        assert_equal(n0.getassetdata("OPS")["amount"], 1005)
        n0.walletassetauthop(tca, "issue", {"asset_name": "OPS/SUB", "qty": 7, "to_address": to})
        self.mine()
        assert_equal(n0.getassetdata("OPS/SUB")["amount"], 7)
        n0.walletassetauthop(tca, "issueunique", {"root_name": "OPS", "asset_tags": ["A", "B"], "to_address": to})
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(to)["OPS#A"], 1)
        target = n1.getnewaddress()
        n0.walletassetauthop(tca, "tag", {"tag_name": "#OPS", "address": target})
        self.mine()
        assert_equal(n0.checkaddresstag(target, "#OPS"), True)
        n0.walletassetauthop(tca, "untag", {"tag_name": "#OPS", "address": target})
        self.mine()
        assert_equal(n0.checkaddresstag(target, "#OPS"), False)
        n0.addtagtoaddress("#KYC", to)
        self.mine()
        # freezes need NAME! of the restricted asset
        n0.transfer("SEC!", 1, tca)
        self.mine()
        n0.walletassetauthop(tca, "freeze", {"asset_name": "$SEC", "address": target})
        self.mine()
        assert_equal(n0.checkaddressrestriction(target, "$SEC"), True)
        n0.walletassetauthop(tca, "unfreeze", {"asset_name": "$SEC", "address": target})
        n0.generate(1)
        n0.walletassetauthop(tca, "freezeall", {"asset_name": "$SEC"})
        self.mine()
        assert_equal(n0.checkglobalrestriction("$SEC"), True)
        n0.walletassetauthop(tca, "unfreezeall", {"asset_name": "$SEC"})
        self.mine()
        n0.walletassetauthop(tca, "message", {"channel": "OPS!", "ipfs_hash": "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"})
        self.mine()
        assert_raises_rpc_error(-8, "Unknown operation", n0.walletassetauthop, tca, "nothing", {})
        assert_raises_rpc_error(-8, "Unknown argument", n0.walletassetauthop, tca, "reissue", {"asset_name": "OPS", "quantity": 1})
        # it all came back
        assert_equal(n0.listassetbalancesbyaddress(tca), {"OPS!": 1, "#OPS": 10, "SEC!": 1})
        self.ops_tca = tca

    def test_issue_to_tca(self):
        n0, n1, n2 = self.nodes
        self.log.info("New assets straight at a token-controlled address; owner and asset must go to one holder")
        tca = n0.getassetauthaddress("ACME")["address"]
        n0.issue("INVAULT", 10, tca)
        self.mine()
        balances = n0.listassetbalancesbyaddress(tca)
        assert_equal((balances["INVAULT"], balances["INVAULT!"]), (10, 1))
        n0.spendassetauth(tca, {n0.getnewaddress(): {"transfer": {"INVAULT!": 1}}})
        self.mine()
        assert "INVAULT!" not in n0.listassetbalancesbyaddress(tca)

        # issue with the owner output at the key hash of the same bytes
        c = [u for u in n0.listunspent() if u["spendable"] and u["amount"] > 510][0]
        raw = n0.createrawtransaction([{"txid": c["txid"], "vout": c["vout"]}], {
            n0.getnewaddress(): c["amount"] - 501, "n1issueAssetXXXXXXXXXXXXXXXXWdnemQ": 500,
            tca: {"issue": {"asset_name": "SPLIT", "asset_quantity": 1, "units": 0, "reissuable": 1, "has_ipfs": 0}}})
        tx = from_hex(CTransaction(), raw)
        owner = bytes(tx.vout[-2].scriptPubKey)
        assert owner.startswith(p2ah_script(preimage(1, ["ACME!"])))
        tx.vout[-2].scriptPubKey = CScript(owner[:23] + b"\x88\xac" + owner[25:])
        assert_raises_rpc_error(-26, "bad-txns-owner-address-mismatch", n0.sendrawtransaction, n0.signrawtransaction(to_hex(tx))["hex"])
        txid = n0.sendrawtransaction(n0.signrawtransaction(raw)["hex"])
        self.mine()
        assert_equal(n0.listassetbalancesbyaddress(tca)["SPLIT"], 1)

        self.log.info("One encoding for assets on P2AH")
        c = self.coin()
        raw = n0.createrawtransaction([self.token("GAMMA"), {"txid": c["txid"], "vout": c["vout"]}],
                                      {tca: {"transfer": {"GAMMA": 1000}}, n0.getnewaddress(): c["amount"] - Decimal("0.1")})
        tx = from_hex(CTransaction(), raw)
        for o in tx.vout:
            if bytes(o.scriptPubKey).startswith(p2ah_script(preimage(1, ["ACME!"]))):
                o.scriptPubKey = CScript(bytes(o.scriptPubKey) + b"\x61")
        assert_raises_rpc_error(-26, "bad-asset-v2-envelope", n0.sendrawtransaction, n0.signrawtransaction(to_hex(tx))["hex"])

    def test_reorg_and_restart(self):
        n0, n1, n2 = self.nodes
        self.log.info("Reorganise over tags, freezes, deposits and spends")
        addresses = self.tagged + self.chain_tcas + [self.acme["address"], self.ops_tca]
        before = self.snapshot(n0, addresses, ["#KYC"])
        assert_equal(self.snapshot(n1, addresses, ["#KYC"]), before)
        tip, height = n0.getbestblockhash(), n0.getblockcount()
        for depth in (1, 5, height - self.fork_height + 3, height - self.activation_height - 101):
            bad = n0.getblockhash(height - depth + 1)
            n0.invalidateblock(bad)
            assert_equal(n0.getblockcount(), height - depth)
            n0.reconsiderblock(bad)
            assert_equal(n0.getbestblockhash(), tip)
            assert_equal(self.snapshot(n0, addresses, ["#KYC"]), before)

        self.log.info("A longer chain without them, against a node that never saw them")
        disconnect_nodes(n0, 1)
        fork = n0.getblockhash(self.fork_height + 1)
        for node in (n0, n1):
            node.invalidateblock(fork)
        assert_equal(n0.listassetbalancesbyaddress(self.tagged[0]).get("$SEC", 0), 0)
        assert_equal(self.snapshot(n0, addresses, ["#KYC"]), self.snapshot(n1, addresses, ["#KYC"]))
        for node in (n0, n1):
            node.reconsiderblock(fork)
        connect_nodes_bi(self.nodes, 0, 1)
        self.sync_blocks(self.live)
        assert_equal(self.snapshot(n0, addresses, ["#KYC"]), before)

        # (level 4 over a block with a tag of any kind stops v4.8.0 too, so only the last blocks)
        self.log.info("Restart, -checklevel=4, -reindex-chainstate, -reindex, rescan")
        wallet = n0.listassetauthaddresses()
        utxos = sorted((u["txid"], u["vout"]) for u in n0.listassetauthutxos(self.acme["address"]))
        for extra in ([], ["-checklevel=4", "-checkblocks=3"], ["-reindex-chainstate"], ["-reindex"], ["-rescan"]):
            # the clock from the start: -reindex reads the blocks before the test could set it
            self.restart_node(0, self.extra_args[0] + extra + ["-mocktime=%d" % self.mocktime])
            set_node_times([n0], self.mocktime)
            wait_height(n0, height)
            assert_equal(n0.getbestblockhash(), tip)
            assert_equal(self.snapshot(n0, addresses, ["#KYC"]), before)
            assert_equal(n0.listassetauthaddresses(), wallet)
            assert_equal(sorted((u["txid"], u["vout"]) for u in n0.listassetauthutxos(self.acme["address"])), utxos)
        self.restart_node(0, self.extra_args[0])
        set_node_times([n0], self.mocktime)
        wait_height(n0, height)
        connect_nodes_bi(self.nodes, 0, 1)

    def test_wallet_discovery(self):
        n0, n1, n2 = self.nodes
        self.log.info("A wallet with the token's key finds the token-controlled address")
        self.issue("FIND")
        tca = n0.getassetauthaddress("FIND")["address"]
        n0.sendtoaddress(tca, 2)
        self.mine()
        tok = self.token("FIND!")
        key_address = n0.gettxout(tok["txid"], tok["vout"])["scriptPubKey"]["addresses"][0]
        key = n0.dumpprivkey(key_address)
        assert tca not in [v["address"] for v in n1.listassetauthaddresses()]
        n1.importprivkey(key)
        n1.rescanblockchain()
        found = {v["address"]: v for v in n1.listassetauthaddresses()}
        assert_equal(found[tca]["balance"], 2)
        assert_equal(found[tca]["held_by_wallet"], ["FIND!"])
        n1.spendassetauth(tca, {n1.getnewaddress(): 1})
        sync_mempools(self.live)
        self.mine()

    def test_reorg_below_activation(self):
        n0, n1, n2 = self.nodes
        self.log.info("Reorganise to a tip before activation: P2AH transactions leave the mempool")
        height = n0.getblockcount()
        tca = self.acme["address"]
        pending = [n0.sendtoaddress(tca, 1)]
        pending.append(n0.sendtoaddress(n0.getnewaddress(), 1))
        assert set(pending) <= set(n0.getrawmempool())
        bad = n0.getblockhash(self.activation_height)
        # (a restart at the old tip would do the same; -maxreorg is far above this on regtest)
        disconnect_nodes(n0, 1)
        n0.invalidateblock(bad)
        assert_equal(n0.getblockcount(), self.activation_height - 1)
        assert_equal(self.status(n0), "active")  # for the next block, which is the first one
        bad2 = n0.getblockhash(self.activation_height - 1)
        n0.invalidateblock(bad2)
        assert_equal(self.status(n0), "locked_in")
        for txid in n0.getrawmempool():
            for out in n0.getrawtransaction(txid, 1)["vout"]:
                assert out["scriptPubKey"]["type"] != "assetauth"
                assert out["scriptPubKey"].get("asset_script_type") != "assetauth"
        assert_raises_rpc_error(None, "not active yet", n0.sendtoaddress, tca, 1)
        n0.generate(1)
        assert_equal(self.status(n0), "active")
        n0.reconsiderblock(bad2)
        n0.reconsiderblock(bad)
        assert_equal(n0.getblockcount(), height)
        connect_nodes_bi(self.nodes, 0, 1)
        self.sync_blocks(self.live)

    def run_test(self):
        self.live = self.nodes
        self.test_before_activation()
        self.test_activation()
        self.test_block_rules()
        self.test_thresholds()
        self.test_fee_and_change()
        self.test_deposits()
        self.test_chain()
        self.test_holders()
        self.test_restricted()
        self.test_operations()
        self.test_issue_to_tca()
        self.test_reorg_and_restart()
        self.test_wallet_discovery()
        self.test_reorg_below_activation()


def twin_address(node, tca):
    """the key hash address of the same 20 bytes"""
    info = node.getassetauthinfo(tca)
    return node.decodescript("76a914" + info["hash"] + "88ac")["addresses"][0]


def wait_height(node, height):
    for _ in range(600):
        try:
            if node.getblockcount() == height:
                return
        except Exception:
            pass
        time.sleep(0.2)
    raise AssertionError("height %d not reached" % height)


if __name__ == '__main__':
    P2AHTest().main()
