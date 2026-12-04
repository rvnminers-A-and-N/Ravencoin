#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Post-quantum outputs, pq_v2 (docs/proposals/pq-outputs.md), regtest only.

- before activation: no PQ addresses, the mempool refuses outputs to a v2 program, a block may still
  create one and spend it with any witness (anyone-can-spend, as for every unknown witness version)
- the activation boundary (tip 430 -> 431 on regtest, window 144, threshold 108)
- receive, spend, change, mixed ECDSA and PQ inputs, the SLH-DSA backup leaf
- refusals in the mempool and in blocks (bad signature, malleated witness)
- reorg back across activation and forward again, restart, -reindex
- wallet backup and restore (backup file; seed with recoverpqkeys and rescan)
- migrateexposed and assets to a P2SH-wrapped PQ address (where the chain holds assets on P2SH)
"""

import os
import shutil
from io import BytesIO
from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_greater_than, assert_raises_rpc_error, hex_str_to_bytes, connect_nodes_bi, wait_until, sync_mempools
from test_framework.mininode import CTransaction, CTxIn, CTxOut, COutPoint, CTxInWitness
from test_framework.blocktools import create_coinbase, create_block, add_witness_commitment
from test_framework.script import CScript, OP_TRUE

MNEMONIC = 'glass random such ginger media want pink comfort portion large ability spare'

# BIP350 reference encoder (bech32m), for addresses the wallet would refuse to make before activation
CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"


def _polymod(values):
    gen = [0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3]
    chk = 1
    for v in values:
        b = chk >> 25
        chk = (chk & 0x1ffffff) << 5 ^ v
        for i in range(5):
            chk ^= gen[i] if ((b >> i) & 1) else 0
    return chk


def bech32m_address(hrp, version, program):
    data = [version]
    acc, bits = 0, 0
    for b in program:
        acc = (acc << 8) | b
        bits += 8
        while bits >= 5:
            bits -= 5
            data.append((acc >> bits) & 31)
    if bits:
        data.append((acc << (5 - bits)) & 31)
    values = [ord(x) >> 5 for x in hrp] + [0] + [ord(x) & 31 for x in hrp] + data
    pm = _polymod(values + [0] * 6) ^ 0x2bc830a3
    checksum = [(pm >> 5 * (5 - i)) & 31 for i in range(6)]
    return hrp + "1" + "".join(CHARSET[d] for d in data + checksum)


def regtest_hrp(node):
    # The chain's regtest HRP, read from an address the node decodes
    for hrp in ("rcrt", "ecrt"):
        if node.validateaddress(bech32m_address(hrp, 2, bytes(32)))["isvalid"]:
            return hrp
    raise AssertionError("no PQ HRP")


class PQOutputsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [["-avoidpartialspends=0", "-whitelist=127.0.0.1", "-assetindex"],
                           ["-mnemonic=" + MNEMONIC],
                           ["-mnemonic=" + MNEMONIC]]

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)
        # node 2 stays apart until the restore test

    def pq_status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["pq_v2"]["status"]

    def tx_from_hex(self, hexstr):
        tx = CTransaction()
        tx.deserialize(BytesIO(hex_str_to_bytes(hexstr)))
        tx.rehash()
        return tx

    def submit_block(self, node, txs, accept):
        tip = node.getbestblockhash()
        height = node.getblockcount() + 1
        block = create_block(int(tip, 16), create_coinbase(height), node.getblock(tip)["time"] + 1)
        block.nVersion = 0x30000000 | (1 << 15)
        for tx in txs:
            tx.rehash()
            block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        add_witness_commitment(block)
        block.rehash()
        block.solve()
        result = node.submitblock(block.serialize(True).hex())
        if accept:
            assert_equal(node.getbestblockhash(), block.hash)
        else:
            assert_equal(node.getbestblockhash(), tip)
        return result

    def fund_v2_output(self, node, script_hex, amount):
        """A signed transaction paying amount to a v2 program, built without the mempool"""
        addr = bech32m_address(self.hrp, 2, bytes.fromhex(script_hex[4:]))
        utxo = [u for u in node.listunspent() if u["amount"] > amount + 1][0]
        change = node.getnewaddress()
        raw = node.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}],
                                        {addr: amount, change: utxo["amount"] - amount - Decimal("0.01")})
        signed = node.signrawtransaction(raw)
        assert signed["complete"]
        return signed["hex"]

    def junk_spend(self, txid_hex, vout, value_sat):
        """Spend a v2 output with a witness of the right shape and no valid signature"""
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(int(txid_hex, 16), vout), b"", 0xffffffff))
        tx.vout.append(CTxOut(value_sat - 2000000, CScript([OP_TRUE])))  # 0.02: above the minimum relay fee for ~1 kvB
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = [b"\x01" * 2420, b"\x02" * 1312, b"\x01" + b"\x00" * 32]
        tx.rehash()
        return tx

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.hrp = regtest_hrp(n0)
        self.log.info("PQ HRP on this chain's regtest: %s" % self.hrp)

        self.log.info("Before activation: no PQ addresses, outputs to a v2 program refused by the mempool")
        n0.generate(200)
        self.sync_all([self.nodes[:2]])
        assert self.pq_status(n0) in ("defined", "started"), self.pq_status(n0)
        assert_raises_rpc_error(-1, "not active", n1.getnewaddress, "", "pq")
        assert_raises_rpc_error(-1, "not active", n1.getnewaddress, "", "pq-p2sh")
        assert_raises_rpc_error(-8, "Unknown address type", n1.getnewaddress, "", "bech32")
        program = "5220" + "11" * 32
        raw = self.fund_v2_output(n0, program, Decimal("2"))
        assert_raises_rpc_error(-26, "pq-v2-not-active", n0.sendrawtransaction, raw)

        self.log.info("Before activation a block may create a v2 output and spend it with any witness")
        fund = self.tx_from_hex(raw)
        self.submit_block(n0, [fund], True)
        vout = [i for i, o in enumerate(fund.vout) if o.scriptPubKey.hex() == program][0]
        junk = self.junk_spend(fund.hash, vout, fund.vout[vout].nValue)
        self.submit_block(n0, [junk], True)
        self.sync_all([self.nodes[:2]])

        self.log.info("Activation boundary")
        n0.generate(430 - n0.getblockcount())
        self.sync_all([self.nodes[:2]])
        assert_equal(n0.getblockcount(), 430)
        assert_equal(self.pq_status(n0), "locked_in")
        assert_raises_rpc_error(-1, "not active", n1.getnewaddress, "", "pq")
        # A pre-activation-style junk spend is still accepted in block 431 (the rule starts at 432)
        raw = self.fund_v2_output(n0, program, Decimal("1"))
        fund2 = self.tx_from_hex(raw)
        self.submit_block(n0, [fund2], True)
        assert_equal(n0.getblockcount(), 431)
        assert_equal(self.pq_status(n0), "active")
        vout2 = [i for i, o in enumerate(fund2.vout) if o.scriptPubKey.hex() == program][0]
        junk2 = self.junk_spend(fund2.hash, vout2, fund2.vout[vout2].nValue)
        res = self.submit_block(n0, [junk2], False)
        self.log.info("junk spend in block 432 refused: %s" % res)
        self.sync_all([self.nodes[:2]])

        self.log.info("Receive on a native PQ address")
        a1 = n1.getnewaddress("", "pq")
        assert a1.startswith(self.hrp + "1z"), a1
        info = n1.getpqaddressinfo(a1)
        assert_equal(info["ismine"], True)
        assert_equal(info["index"], 0)
        assert_equal([l["scheme"] for l in info["leaves"]], ["mldsa44", "slhdsa_sha2_128s"])
        assert info["leaves"][0]["keypath"].startswith("m/25'/")
        assert_equal(n1.validateaddress(a1)["ismine"], True)
        assert_equal(n1.validateaddress(a1)["witness_version"], 2)
        assert_equal(n0.validateaddress(a1)["ismine"], False)
        txid = n0.sendtoaddress(a1, 10)
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])
        assert_equal(n1.getbalance(), Decimal("10"))
        u = n1.listunspent()
        assert_equal(len(u), 1)
        assert_equal(u[0]["address"], a1)
        assert_equal(u[0]["spendable"], True)
        assert_equal(n1.getrawtransaction(txid, 1)["vout"][u[0]["vout"]]["scriptPubKey"]["type"], "witness_v2_pq_keyhash")

        self.log.info("Spend from it: ML-DSA-44 witness, change to a fresh PQ address (D-6)")
        dest = n0.getnewaddress()
        txid = n1.sendtoaddress(dest, 3)
        tx = n1.getrawtransaction(txid, 1)
        wit = tx["vin"][0]["txinwitness"]
        assert_equal([len(w) // 2 for w in wit], [2420, 1312, 33])
        assert_equal(wit[2][:2], "01")
        self.log.info("one PQ input, two outputs: size %d, vsize %d" % (tx["size"], tx["vsize"]))
        assert_greater_than(1100, tx["vsize"])
        fee = Decimal("10") - Decimal("3") - sum(o["value"] for o in tx["vout"] if o["scriptPubKey"]["addresses"][0] != dest)
        assert_greater_than(fee, Decimal("0"))
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])
        assert_equal(n0.getrawtransaction(txid, 1)["confirmations"], 1)
        change = [o for o in tx["vout"] if o["scriptPubKey"]["addresses"][0] != dest]
        assert_equal(len(change), 1)
        assert_equal(change[0]["scriptPubKey"]["type"], "witness_v2_pq_keyhash")
        change_addr = change[0]["scriptPubKey"]["addresses"][0]
        assert_equal(n1.getpqaddressinfo(change_addr)["ismine"], True)
        assert_equal(n1.getpqaddressinfo(change_addr)["index"], 1)

        self.log.info("PQ change: funded but unsent transactions leave no gap; coin control and -pqchange=0 keep a key hash")
        # The change program is only peeked: the same one twice, and the next handed-out address is it
        raw = n1.createrawtransaction([], {n0.getnewaddress(): 1})
        f1 = n1.decoderawtransaction(n1.fundrawtransaction(raw)["hex"])
        f2 = n1.decoderawtransaction(n1.fundrawtransaction(raw)["hex"])
        c1 = [o["scriptPubKey"] for o in f1["vout"] if o["value"] != 1]
        c2 = [o["scriptPubKey"] for o in f2["vout"] if o["value"] != 1]
        assert_equal(c1[0]["type"], "witness_v2_pq_keyhash")
        assert_equal(c1[0]["addresses"], c2[0]["addresses"])
        assert_equal(n1.getnewaddress("", "pq"), c1[0]["addresses"][0])
        # A change address from coin control wins
        legacy_change = n1.getnewaddress()
        f3 = n1.decoderawtransaction(n1.fundrawtransaction(raw, {"changeAddress": legacy_change})["hex"])
        assert_equal(sorted(a for o in f3["vout"] for a in o["scriptPubKey"]["addresses"] if o["value"] != 1), [legacy_change])
        # -pqchange=0 goes back to a key hash
        self.restart_node(1, ["-mnemonic=" + MNEMONIC, "-pqchange=0"])
        connect_nodes_bi(self.nodes, 0, 1)
        f4 = n1.decoderawtransaction(n1.fundrawtransaction(raw)["hex"])
        assert_equal([o["scriptPubKey"]["type"] for o in f4["vout"] if o["value"] != 1], ["pubkeyhash"])
        self.restart_node(1, ["-mnemonic=" + MNEMONIC])
        connect_nodes_bi(self.nodes, 0, 1)

        self.log.info("Mixed ECDSA and PQ inputs in one transaction")
        a2 = n1.getnewaddress("", "pq")
        assert a2 != a1
        n0.sendtoaddress(a2, 4)
        legacy = n1.getnewaddress()
        n0.sendtoaddress(legacy, 4)
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])
        bal = n1.getbalance()
        txid = n1.sendtoaddress(n0.getnewaddress(), bal - Decimal("0.5"))
        tx = n1.getrawtransaction(txid, 1)
        kinds = sorted("pq" if v.get("txinwitness") else "ecdsa" for v in tx["vin"])
        assert "pq" in kinds and "ecdsa" in kinds, kinds
        self.log.info("mixed inputs %s, %d outputs: size %d, vsize %d" % (",".join(kinds), len(tx["vout"]), tx["size"], tx["vsize"]))
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])

        self.log.info("The SLH-DSA backup leaf (-pqsignscheme=slhdsa)")
        a3 = n1.getnewaddress("", "pq")
        n0.sendtoaddress(a3, 2)
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])
        self.restart_node(1, ["-mnemonic=" + MNEMONIC, "-pqsignscheme=slhdsa"])
        connect_nodes_bi(self.nodes, 0, 1)
        others = [{"txid": x["txid"], "vout": x["vout"]} for x in n1.listunspent() if x["address"] != a3]
        n1.lockunspent(False, others)
        txid = n1.sendtoaddress(n0.getnewaddress(), 1)
        n1.lockunspent(True, others)
        wit = n1.getrawtransaction(txid, 1)["vin"][0]["txinwitness"]
        assert_equal([len(w) // 2 for w in wit], [7856, 32, 33])
        assert_equal(wit[2][:2], "02")
        stx = n1.getrawtransaction(txid, 1)
        self.log.info("one SLH-DSA input, %d outputs: size %d, vsize %d" % (len(stx["vout"]), stx["size"], stx["vsize"]))
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])
        self.restart_node(1, ["-mnemonic=" + MNEMONIC])
        connect_nodes_bi(self.nodes, 0, 1)

        self.log.info("Refusals after activation: bad signature in the mempool and in a block")
        a4 = n1.getnewaddress("", "pq")
        fund_txid = n0.sendtoaddress(a4, 3)
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])
        ftx = n0.getrawtransaction(fund_txid, 1)
        fv = [o for o in ftx["vout"] if o["scriptPubKey"].get("addresses") == [a4]][0]
        bad = self.junk_spend(fund_txid, fv["n"], int(fv["value"] * 100000000))
        assert_raises_rpc_error(-26, "script-verify-flag", n0.sendrawtransaction, bad.serialize_with_witness().hex())
        res = self.submit_block(n0, [bad], False)
        assert res in ("invalid", "block-validation-failed") or (res is not None and "script-verify" in res), res  # the tip stays (submit_block)
        # A good spend with its witness changed (one signature byte) is refused; the txid is the same
        others = [{"txid": x["txid"], "vout": x["vout"]} for x in n1.listunspent() if x["address"] != a4]
        n1.lockunspent(False, others)
        signed = n1.signrawtransaction(n1.createrawtransaction([{"txid": fund_txid, "vout": fv["n"]}], {n0.getnewaddress(): 2.97}))
        n1.lockunspent(True, others)
        assert signed["complete"], signed
        good = self.tx_from_hex(signed["hex"])
        mal = self.tx_from_hex(signed["hex"])
        sig = bytearray(mal.wit.vtxinwit[0].scriptWitness.stack[0])
        sig[10] ^= 1
        mal.wit.vtxinwit[0].scriptWitness.stack[0] = bytes(sig)
        mal.rehash()
        assert_equal(mal.hash, good.hash)
        assert_raises_rpc_error(-26, "script-verify-flag", n0.sendrawtransaction, mal.serialize_with_witness().hex())
        spend_txid = n0.sendrawtransaction(signed["hex"])
        assert_equal(spend_txid, good.hash)
        sync_mempools(self.nodes[:2])
        n0.generate(1)
        self.sync_all([self.nodes[:2]])

        self.log.info("Reorg back across activation, then forward again")
        balance = n1.getbalance()
        utxos = n0.gettxoutsetinfo()
        tip = n0.getbestblockhash()
        h431 = n0.getblockhash(431)
        n0.invalidateblock(h431)
        n1.invalidateblock(h431)
        assert_equal(n0.getblockcount(), 430)
        assert_equal(self.pq_status(n0), "locked_in")
        assert_raises_rpc_error(-1, "not active", n1.getnewaddress, "", "pq")
        # Transactions paying to PQ outputs cannot come back to the mempool before activation
        mempool = n0.getrawmempool()
        for t in mempool:
            for o in n0.getrawtransaction(t, 1)["vout"]:
                assert o["scriptPubKey"]["type"] != "witness_v2_pq_keyhash", t
        n0.reconsiderblock(h431)
        n1.reconsiderblock(h431)
        assert_equal(n0.getbestblockhash(), tip)
        self.sync_all([self.nodes[:2]])
        assert_equal(n1.getbalance(), balance)
        assert_equal(n0.gettxoutsetinfo()["hash_serialized_2"], utxos["hash_serialized_2"])

        self.log.info("Restart and -reindex keep PQ coins")
        self.restart_node(1, ["-mnemonic=" + MNEMONIC])
        assert_equal(n1.getbalance(), balance)
        self.restart_node(1, ["-mnemonic=" + MNEMONIC, "-reindex"])
        wait_until(lambda: n1.getbestblockhash() == tip, timeout=120, err_msg="reindex did not reach the tip")
        assert_equal(n1.getbalance(), balance)
        assert_equal(n1.gettxoutsetinfo()["hash_serialized_2"], utxos["hash_serialized_2"])
        connect_nodes_bi(self.nodes, 0, 1)

        self.log.info("Wallet backup file restores PQ keys")
        backup = os.path.join(self.options.tmpdir, "pq-backup.dat")
        n1.backupwallet(backup)
        self.stop_node(2)
        shutil.copyfile(backup, os.path.join(self.options.tmpdir, "node2", "regtest", "restored.dat"))
        self.start_node(2, ["-wallet=restored.dat"])
        connect_nodes_bi(self.nodes, 0, 2)
        self.sync_all()
        assert_equal(n2.getpqaddressinfo(a1)["ismine"], True)
        assert_equal(n2.getbalance(), balance)

        self.log.info("Restore from the mnemonic: recoverpqkeys, then rescan")
        self.stop_node(2)
        self.start_node(2, ["-mnemonic=" + MNEMONIC, "-wallet=fresh.dat"])
        connect_nodes_bi(self.nodes, 0, 2)
        self.sync_all()
        assert_equal(n2.getpqaddressinfo(a1)["ismine"], False)
        res = n2.recoverpqkeys(5)
        assert_equal(res["derived"], 5)
        n2.rescanblockchain()
        assert_equal(n2.getpqaddressinfo(a1)["ismine"], True)
        assert_equal(n2.getbalance(), balance)
        # The wallet then keeps its lookahead past the highest used key
        assert_greater_than(n2.recoverpqkeys(1)["total"], 20)

        self.log.info("Assets to a P2SH-wrapped PQ holder")
        n0.issue("PQASSET", 1000)
        sync_mempools(self.nodes)
        n0.generate(1)
        self.sync_all()
        holder = n1.getnewaddress("", "pq-p2sh")
        assert_equal(n1.getpqaddressinfo(holder)["wrapped"], True)
        try:
            n0.transfer("PQASSET", 100, holder)
            p2sh_assets = True
        except Exception as e:
            p2sh_assets = False
            self.log.info("this chain refuses assets on P2SH addresses (%s): Ravencoin needs assets_v2 for that" % e)
        if p2sh_assets:
            sync_mempools(self.nodes)
            n0.generate(1)
            self.sync_all()
            assert_equal(n1.listmyassets("PQASSET")["PQASSET"], Decimal("100"))
            back = n0.getnewaddress()
            txid = n1.transfer("PQASSET", 40, back)[0]
            wit = n1.getrawtransaction(txid, 1)["vin"]
            assert any(v.get("txinwitness") for v in wit)
            sync_mempools(self.nodes)
            n0.generate(1)
            self.sync_all()
            assert_equal(n1.listmyassets("PQASSET")["PQASSET"], Decimal("60"))
            assert_equal(n0.listassetbalancesbyaddress(back)["PQASSET"], Decimal("40"))

        self.log.info("migrateexposed moves coin (and assets where the chain allows) to PQ addresses")
        n0.generate(1)
        plan = n0.migrateexposed()
        assert_equal(plan["dryrun"], True)
        assert_greater_than(plan["coin"]["utxos"], 0)
        assert_greater_than(plan["coin"]["fee"], 0)
        assert_greater_than(plan["coin"]["vsize"], 0)
        exposed_before = len(n0.listexposedaddresses())
        assert_greater_than(exposed_before, 0)
        res = n0.migrateexposed(False)
        assert "txid" in res["coin"], res
        # the dry run's size and fee came from dummy signatures of the same inputs
        coin_tx = n0.decoderawtransaction(n0.gettransaction(res["coin"]["txid"])["hex"])
        assert_equal(len(coin_tx["vout"]), 1)
        assert_equal(coin_tx["vout"][0]["scriptPubKey"]["type"], "witness_v2_pq_keyhash")
        # (asset moves pay fees from the wallet's coin and can take exposed coins first)
        if res["coin"]["utxos"] == plan["coin"]["utxos"]:
            assert abs(coin_tx["size"] - plan["coin"]["size"]) <= 2 * plan["coin"]["utxos"], (coin_tx["size"], plan["coin"])
        assert abs(coin_tx["size"] - res["coin"]["size"]) <= 2 * res["coin"]["utxos"]
        for a in res["assets"]:
            assert ("txid" in a) == p2sh_assets or "txid" in a, a
        n0.generate(1)
        # generate pays every coinbase to one reused address, so the coinbase that matured with
        # this block is new exposed coin; everything that was spendable before has moved
        fresh = {u["address"]: 0 for u in n0.listunspent()}
        for u in n0.listunspent():
            if u["confirmations"] in (100, 101) and n0.gettransaction(u["txid"]).get("generated"):
                fresh[u["address"]] += u["amount"]
        left = [e for e in n0.listexposedaddresses() if e["amount"] > fresh.get(e["address"], 0)]
        assert_equal(left, [])
        assert_equal(n0.getpqaddressinfo(res["coin"]["to"])["ismine"], True)


if __name__ == '__main__':
    PQOutputsTest().main()
