#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""PSBT with post-quantum (pq_v2) inputs, regtest only.

A pq_v2 spend has one signer; the PSBT carries its witness in three proprietary input fields
(identifier "PQ": 0 leaf public key, 1 control, 2 signature), so signing and finalizing can be
apart as for every other input.

- a bare PQ input: updater, signer, finalizer and extractor apart; analyzepsbt and decodepsbt
- an asset on a P2SH-wrapped PQ holder, funded by walletcreatefundedpsbt
- PQ and ECDSA inputs of two wallets, signed apart and combined
- SINGLE|ANYONECANPAY; a hash type pq_v2 doesn't have
- a signature altered after signing; fields of one signer never mixed with another's on merge
- the SLH-DSA backup leaf (-pqsignscheme=slhdsa)
"""

import base64
from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, sync_mempools

MNEMONIC = 'glass random such ginger media want pink comfort portion large ability spare'

PQ_KEY_PUBKEY = bytes([0xfc, 2]) + b"PQ" + bytes([0])
PQ_KEY_CONTROL = bytes([0xfc, 2]) + b"PQ" + bytes([1])
PQ_KEY_SIGNATURE = bytes([0xfc, 2]) + b"PQ" + bytes([2])


def flip_signature(psbt):
    """The PSBT with one byte of its (first) PQ signature changed"""
    raw = bytearray(base64.b64decode(psbt))
    at = raw.find(bytes([len(PQ_KEY_SIGNATURE)]) + PQ_KEY_SIGNATURE)
    assert at >= 0
    raw[at + 1 + len(PQ_KEY_SIGNATURE) + 3 + 100] ^= 1  # key, 3 bytes of length (0xfd + 2), into the signature
    return base64.b64encode(bytes(raw)).decode()


class PSBTPQTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [["-mnemonic=" + MNEMONIC, "-assetindex", "-fallbackfee=0.0001"],
                           ["-assetindex", "-fallbackfee=0.0001"]]

    def mine(self):
        sync_mempools(self.nodes)
        self.nodes[0].generate(1)
        self.sync_all()

    def coin_at(self, node, address):
        coins = [u for u in node.listunspent(1) if u["address"] == address]
        assert_equal(len(coins), 1)
        return {"txid": coins[0]["txid"], "vout": coins[0]["vout"]}

    def run_test(self):
        n0, n1 = self.nodes
        n0.generate(432)
        self.sync_all()
        forks = n0.getblockchaininfo()["bip9_softforks"]
        assert_equal((forks["assets_v2"]["status"], forks["pq_v2"]["status"]), ("active", "active"))
        n0.sendtoaddress(n1.getnewaddress(), 100)
        self.mine()

        self.log.info("A bare PQ input: updater, signer, finalizer, extractor")
        a1 = n0.getnewaddress("", "pq")
        n0.sendtoaddress(a1, 10)
        self.mine()
        coin = self.coin_at(n0, a1)
        dest = n1.getnewaddress()
        created = n1.createpsbt([coin], {dest: Decimal("9.95")})
        assert_equal(n1.analyzepsbt(created)["next"], "updater")
        updated = n1.utxoupdatepsbt(created)
        analysis = n1.analyzepsbt(updated)
        assert_equal(analysis["inputs"][0]["missing"], {"pq_signature": True})
        assert_equal(analysis["next"], "signer")

        other = n1.walletprocesspsbt(updated)  # not n1's key
        assert_equal(other["complete"], False)
        assert "pq" not in n1.decodepsbt(other["psbt"])["inputs"][0]
        assert_equal(n1.finalizepsbt(updated)["complete"], False)

        signed = n0.walletprocesspsbt(updated, True, "ALL", True, False)
        assert_equal(signed["complete"], True)
        fields = n0.decodepsbt(signed["psbt"])["inputs"][0]
        assert_equal(fields["pq"]["scheme"], "mldsa44")
        assert_equal(fields["pq"]["sighash"], "ALL")
        assert_equal([len(fields["pq"][k]) // 2 for k in ("signature", "pubkey", "control")], [2420, 1312, 33])
        assert_equal(sorted(fields["unknown"]), sorted(k.hex() for k in (PQ_KEY_PUBKEY, PQ_KEY_CONTROL, PQ_KEY_SIGNATURE)))
        assert "sighash" not in fields  # ALL isn't written
        analysis = n1.analyzepsbt(signed["psbt"])
        assert "missing" not in analysis["inputs"][0]
        assert_equal(analysis["next"], "finalizer")
        # signing again changes nothing, with the key or without
        assert_equal(n0.walletprocesspsbt(signed["psbt"], True, "ALL", True, False)["psbt"], signed["psbt"])
        assert_equal(n1.walletprocesspsbt(signed["psbt"], True, "ALL", False, False)["psbt"], signed["psbt"])

        self.log.info("A signature altered after signing")
        bad = flip_signature(signed["psbt"])
        for node in (n0, n1):
            assert_raises_rpc_error(-8, "Input 0: the post-quantum signature is not valid", node.walletprocesspsbt, bad)
        assert_raises_rpc_error(-8, "Input 0: the post-quantum signature is not valid", n1.finalizepsbt, bad)
        assert_raises_rpc_error(-8, "Input 0: the post-quantum signature is not valid", n1.combinepsbt, [signed["psbt"], bad])
        analysis = n1.analyzepsbt(bad)
        assert_equal(analysis["inputs"][0]["invalid_pq_signature"], True)
        assert "post-quantum signature is not valid" in analysis["error"]
        assert_equal(n1.decodepsbt(bad)["signatures_valid"], False)
        assert_equal(n1.decodepsbt(signed["psbt"])["signatures_valid"], True)
        assert_equal(n1.combinepsbt([updated, signed["psbt"]]), signed["psbt"])
        assert_equal(n1.combinepsbt([signed["psbt"], updated]), signed["psbt"])

        self.log.info("A node without the key finalizes and extracts")
        final = n1.finalizepsbt(signed["psbt"], False)
        assert_equal(final["complete"], True)
        done = n1.decodepsbt(final["psbt"])["inputs"][0]
        assert "pq" not in done and "unknown" not in done
        assert_equal([len(w) // 2 for w in done["final_scriptwitness"]], [2420, 1312, 33])
        assert_equal(n1.analyzepsbt(final["psbt"])["next"], "extractor")
        txid = n1.sendrawtransaction(n1.finalizepsbt(final["psbt"])["hex"])
        self.mine()
        assert_equal(n1.getrawtransaction(txid, 1)["confirmations"], 1)

        self.log.info("An asset on a P2SH-wrapped PQ holder, funded by the wallet")
        n0.issue("PQGOLD", 1000)
        self.mine()
        holder = n0.getnewaddress("", "pq-p2sh")
        n0.transfer("PQGOLD", 100, holder)
        self.mine()
        back = n1.getnewaddress()
        funded = n0.walletcreatefundedpsbt([], [{back: {"transfer": {"PQGOLD": 100}}}])
        signed = n0.walletprocesspsbt(funded["psbt"], True, "ALL", True, False)
        assert_equal(signed["complete"], True)
        decoded = n0.decodepsbt(signed["psbt"])
        wrapped = [i for i in decoded["inputs"] if "pq" in i]
        assert_equal(len(wrapped), 1)
        assert_equal(wrapped[0]["redeem_script"]["asm"][:2], "2 ")
        assert_raises_rpc_error(-8, "the post-quantum signature is not valid", n1.walletprocesspsbt, flip_signature(signed["psbt"]))
        final = n1.finalizepsbt(signed["psbt"])
        assert_equal(final["complete"], True)
        txid = n1.sendrawtransaction(final["hex"])
        assert any(len(v.get("txinwitness", [])) == 3 for v in n1.getrawtransaction(txid, 1)["vin"])
        self.mine()
        assert_equal(n1.listmyassets("PQGOLD")["PQGOLD"], Decimal("100"))

        self.log.info("PQ and ECDSA inputs of two wallets, signed apart and combined")
        a2 = n0.getnewaddress("", "pq")
        a3 = n0.getnewaddress("", "pq-p2sh")
        e1 = n1.getnewaddress()
        n0.sendmany("", {a2: 5, a3: 5, e1: 5})
        self.mine()
        ins = [self.coin_at(n0, a2), self.coin_at(n1, e1), self.coin_at(n0, a3)]
        created = n0.createpsbt(ins, {n0.getnewaddress(): Decimal("14.9")})
        parts = [n.walletprocesspsbt(created, True, "ALL", True, False) for n in (n0, n1)]
        assert_equal([p["complete"] for p in parts], [False, False])
        mine = n0.decodepsbt(parts[0]["psbt"])["inputs"]
        assert_equal(["pq" in i for i in mine], [True, False, True])
        assert_equal(["partial_signatures" in i for i in n1.decodepsbt(parts[1]["psbt"])["inputs"]], [False, True, False])
        combined = n1.combinepsbt([p["psbt"] for p in parts])
        assert_equal(combined, n1.combinepsbt([p["psbt"] for p in reversed(parts)]))
        assert_equal(n1.analyzepsbt(combined)["next"], "finalizer")
        txid = n1.sendrawtransaction(n1.finalizepsbt(combined)["hex"])
        self.mine()
        assert_equal(n0.getrawtransaction(txid, 1)["confirmations"], 1)

        self.log.info("Hash types: SINGLE|ANYONECANPAY, and one pq_v2 doesn't have")
        a4 = n0.getnewaddress("", "pq")
        n0.sendtoaddress(a4, 3)
        self.mine()
        created = n0.createpsbt([self.coin_at(n0, a4)], {n1.getnewaddress(): Decimal("2.95")})
        for name in ("NONE", "SINGLE", "ALL|ANYONECANPAY"):
            assert_raises_rpc_error(-8, "Input 0 is a post-quantum input, signed with ALL or SINGLE|ANYONECANPAY only", n0.walletprocesspsbt, created, True, name)
        signed = n0.walletprocesspsbt(created, True, "SINGLE|ANYONECANPAY", True, False)
        fields = n0.decodepsbt(signed["psbt"])["inputs"][0]
        assert_equal(fields["sighash"], "SINGLE|ANYONECANPAY")
        assert_equal(fields["pq"]["sighash"], "SINGLE|ANYONECANPAY")
        assert_equal(len(fields["pq"]["signature"]) // 2, 2421)
        assert_equal(fields["pq"]["signature"][-2:], "83")
        txid = n1.sendrawtransaction(n1.finalizepsbt(signed["psbt"])["hex"])
        self.mine()
        assert_equal(n0.getrawtransaction(txid, 1)["confirmations"], 1)

        self.log.info("The SLH-DSA backup leaf (-pqsignscheme=slhdsa)")
        a5 = n0.getnewaddress("", "pq")
        n0.sendtoaddress(a5, 4)
        self.mine()
        created = n0.createpsbt([self.coin_at(n0, a5)], {n1.getnewaddress(): Decimal("3.9")})
        self.restart_node(0, self.extra_args[0] + ["-pqsignscheme=slhdsa"])
        connect_nodes_bi(self.nodes, 0, 1)
        signed = n0.walletprocesspsbt(created, True, "ALL", True, False)
        fields = n0.decodepsbt(signed["psbt"])["inputs"][0]["pq"]
        assert_equal(fields["scheme"], "slhdsa_sha2_128s")
        assert_equal([len(fields[k]) // 2 for k in ("signature", "pubkey", "control")], [7856, 32, 33])
        assert_raises_rpc_error(-8, "the post-quantum signature is not valid", n1.walletprocesspsbt, flip_signature(signed["psbt"]))
        txid = n1.sendrawtransaction(n1.finalizepsbt(signed["psbt"])["hex"])
        self.mine()
        assert_equal(n0.getrawtransaction(txid, 1)["confirmations"], 1)


if __name__ == '__main__':
    PSBTPQTest().main()
