#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""pq_v2 signatures obey the SIGHASH_ALL rule of assets_v2 (P-6; docs/proposals/pq-outputs.md, D-5 and G1).

The owner token of a token-controlled (P2AH) address is held by a P2SH-wrapped PQ address:
- the wallet spends the P2AH address with it (spendassetauth), signing ALL: accepted
- the same transaction with the PQ input signed SINGLE|ANYONECANPAY (0x83): refused by the mempool and in a block
- the same 0x83 signature where the rule doesn't apply (no P2AH input): accepted
Restricted assets on a wrapped PQ holder (G16): a tagged holder receives one and spends it to a tagged address, an
untagged holder can't receive it.
"""

from decimal import Decimal
from io import BytesIO

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, hex_str_to_bytes
from test_framework.mininode import CTransaction
from test_framework.blocktools import create_coinbase, create_block, add_witness_commitment

MNEMONIC = 'glass random such ginger media want pink comfort portion large ability spare'


def tx_from_hex(hexstr):
    tx = CTransaction()
    tx.deserialize(BytesIO(hex_str_to_bytes(hexstr)))
    tx.rehash()
    return tx


class PQSighashAllTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [["-mnemonic=" + MNEMONIC, "-assetindex", "-fallbackfee=0.0001"]]

    def submit_block(self, node, txs, accept):
        tip = node.getbestblockhash()
        block = create_block(int(tip, 16), create_coinbase(node.getblockcount() + 1), node.getblock(tip)["time"] + 1)
        block.nVersion = 0x30000000
        block.vtx.extend(txs)
        block.hashMerkleRoot = block.calc_merkle_root()
        add_witness_commitment(block)
        block.rehash()
        block.solve()
        node.submitblock(block.serialize(True).hex())
        assert_equal(node.getbestblockhash(), block.hash if accept else tip)

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(432)
        forks = n0.getblockchaininfo()["bip9_softforks"]
        assert_equal((forks["assets_v2"]["status"], forks["pq_v2"]["status"]), ("active", "active"))

        self.log.info("A P2AH address whose owner token sits at a P2SH-wrapped PQ address")
        n0.issue("PQA", 1000)
        n0.generate(1)
        tca = n0.addassetauthaddress(1, ["PQA!"])
        n0.sendtoaddress(tca["address"], 10)
        n0.sendtoaddress(tca["address"], 10)
        holder = n0.getnewaddress("", "pq-p2sh")
        n0.transfer("PQA!", 1, holder)
        n0.generate(1)
        token = n0.listmyassets("PQA!", True)["PQA!"]["outpoints"][0]
        assert_equal(n0.gettxout(token["txid"], token["vout"])["scriptPubKey"]["addresses"], [holder])

        self.log.info("The wallet signs ALL: accepted")
        spend = n0.spendassetauth(tca["address"], {n0.getnewaddress(): 1})
        n0.generate(1)
        assert_equal(n0.getrawtransaction(spend["txid"], 1)["confirmations"], 1)

        self.log.info("The PQ input signed SINGLE|ANYONECANPAY next to a P2AH input: refused")
        token = n0.listmyassets("PQA!", True)["PQA!"]["outpoints"][0]
        assert_equal(n0.gettxout(token["txid"], token["vout"])["scriptPubKey"]["addresses"], [holder])
        coin = [u for u in n0.listunspent() if u["address"] == tca["address"]][0]
        fee = [u for u in n0.listunspent() if u["spendable"] and u["amount"] > 5 and u["address"] != tca["address"]][0]
        tdest, dest = n0.getnewaddress(), n0.getnewaddress()
        # the token is input 0 and its asset output output 0, so a SINGLE|ANYONECANPAY signature of the token alone fits
        inputs = [{"txid": token["txid"], "vout": token["vout"]}, {"txid": coin["txid"], "vout": coin["vout"]},
                  {"txid": fee["txid"], "vout": fee["vout"]}]
        outputs = {tdest: {"transfer": {"PQA!": 1}}, dest: coin["amount"] + fee["amount"] - Decimal("0.1")}
        prevs = [{"txid": coin["txid"], "vout": coin["vout"], "scriptPubKey": coin["scriptPubKey"], "amount": coin["amount"],
                  "assetAuthPreimage": tca["preimage"]}]
        good = n0.signrawtransaction(n0.createrawtransaction(inputs, outputs), prevs, None, "ALL", True)
        assert good["complete"]
        assert_raises_rpc_error(-8, "SIGHASH_ALL", n0.signrawtransaction, n0.createrawtransaction(inputs, outputs), prevs,
                                None, "SINGLE|ANYONECANPAY", True)
        alone = n0.signrawtransaction(n0.createrawtransaction(inputs[:1], {tdest: {"transfer": {"PQA!": 1}}}), None, None,
                                      "SINGLE|ANYONECANPAY")
        acp_witness = tx_from_hex(alone["hex"]).wit.vtxinwit[0]
        bad = tx_from_hex(good["hex"])
        assert len(acp_witness.scriptWitness.stack[0]) == len(bad.wit.vtxinwit[0].scriptWitness.stack[0]) + 1
        bad.wit.vtxinwit[0] = acp_witness
        bad.rehash()
        assert_raises_rpc_error(-26, "Signature hash type missing or not understood", n0.sendrawtransaction, bad.serialize_with_witness().hex())
        self.submit_block(n0, [bad], False)

        self.log.info("ALL on the same transaction: accepted")
        n0.sendrawtransaction(good["hex"])
        n0.generate(1)
        assert_equal(n0.getrawtransaction(tx_from_hex(good["hex"]).hash, 1)["confirmations"], 1)

        self.log.info("Where the rule doesn't apply (no P2AH input), the 0x83 PQ signature is accepted")
        token = n0.listmyassets("PQA!", True)["PQA!"]["outpoints"][0]
        n0.transfer("PQA!", 1, holder)
        n0.generate(1)
        token = n0.listmyassets("PQA!", True)["PQA!"]["outpoints"][0]
        fee = [u for u in n0.listunspent() if u["spendable"] and u["amount"] > 5 and u["address"] != tca["address"]][0]
        inputs = [{"txid": token["txid"], "vout": token["vout"]}, {"txid": fee["txid"], "vout": fee["vout"]}]
        outputs = {tdest: {"transfer": {"PQA!": 1}}, dest: fee["amount"] - Decimal("0.1")}
        full = tx_from_hex(n0.signrawtransaction(n0.createrawtransaction(inputs, outputs))["hex"])
        alone = n0.signrawtransaction(n0.createrawtransaction(inputs[:1], {tdest: {"transfer": {"PQA!": 1}}}), None, None,
                                      "SINGLE|ANYONECANPAY")
        full.wit.vtxinwit[0] = tx_from_hex(alone["hex"]).wit.vtxinwit[0]
        full.rehash()
        txid = n0.sendrawtransaction(full.serialize_with_witness().hex())
        n0.generate(1)
        assert_equal(n0.getrawtransaction(txid, 1)["confirmations"], 1)

        self.log.info("A restricted asset on a tagged wrapped PQ holder")
        n0.issuequalifierasset("#PQKYC", 10)
        n0.issue("PQR", 100)
        n0.generate(1)
        kyc = n0.getnewaddress()
        n0.addtagtoaddress("#PQKYC", kyc)
        n0.generate(1)
        n0.issuerestrictedasset("$PQR", 1000, "#PQKYC", kyc)
        n0.generate(1)
        tagged, untagged = n0.getnewaddress("", "pq-p2sh"), n0.getnewaddress("", "pq-p2sh")
        n0.addtagtoaddress("#PQKYC", tagged)
        n0.generate(1)
        assert_equal(n0.checkaddresstag(tagged, "#PQKYC"), True)
        assert_raises_rpc_error(-8, None, n0.transfer, "$PQR", 5, untagged)
        n0.transfer("$PQR", 50, tagged)
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(tagged)["$PQR"], 50)
        # the holder spends it to another tagged address (the wallet signs the PQ input)
        dest = n0.getnewaddress()
        n0.addtagtoaddress("#PQKYC", dest)
        n0.generate(1)
        n0.transferfromaddress("$PQR", tagged, 20, dest)
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(tagged)["$PQR"], 30)
        assert_equal(n0.listassetbalancesbyaddress(dest)["$PQR"], 20)


if __name__ == '__main__':
    PQSighashAllTest().main()
