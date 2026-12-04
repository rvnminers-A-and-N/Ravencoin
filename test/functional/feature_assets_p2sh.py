#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Assets on P2SH outputs (DEPLOYMENT_P2SH_ASSETS), before and after activation.

Nodes:
  node0  upgraded, -acceptnonstdtxn=0 (main-net relay policy), -addressindex
  node1  upgraded, regtest default policy (accepts non-standard transactions)
  node2  deployment never starts: follows the 4.8.0 rules for P2SH assets

Covers:
  - refusal before activation (wallet transfer to a P2SH address)
  - activation through BIP9 signalling
  - the hard-fork boundary: node2 refuses the first block with an asset on P2SH
  - an HTLC holding an asset: wrong-secret claim refused, claim, early refund refused, refund
  - a 2-of-3 multisig holding an asset, signed by two wallets
  - attribution: decoderawtransaction, the asset index and the address index credit the P2SH address
  - restricted assets refused on P2SH
  - asset data after 25 bytes that are not P2PKH: non-standard, still valid, credited to nobody
"""

import hashlib
import struct
import time

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes, disconnect_nodes, sync_blocks, set_node_times, hex_str_to_bytes, bytes_to_hex_str
from test_framework.messages import CTransaction, CTxOut, from_hex, to_hex, hash256
from test_framework.blocktools import create_block, create_coinbase
from test_framework.key import ECKey
from test_framework.address import key_to_p2pkh, keyhash_to_p2pkh
from test_framework.script import CScript, OP_IF, OP_ELSE, OP_ENDIF, OP_SHA256, OP_EQUALVERIFY, OP_CHECKSIG, OP_CHECKLOCKTIMEVERIFY, OP_DROP, OP_NOP, OP_TRUE, OP_FALSE, OP_HASH160, OP_EQUAL, SIGHASH_ALL, hash160

ASSET = "P2SHA"
NEVER = 4102444800  # Jan 1 2100


def legacy_sighash(script, tx, idx):
    """SIGHASH_ALL legacy signature hash (the scripts here have no OP_CODESEPARATOR)."""
    tmp = CTransaction(tx)
    for txin in tmp.vin:
        txin.scriptSig = b""
    tmp.vin[idx].scriptSig = bytes(script)
    return hash256(tmp.serialize() + struct.pack("<I", SIGHASH_ALL))


def sign_input(tx, idx, script, key):
    return key.sign_ecdsa(legacy_sighash(script, tx, idx)) + bytes([SIGHASH_ALL])


class P2SHAssetsTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.p2sh_start = int(time.time()) + 3600
        vb = "-vbparams=p2sh_assets:%d:999999999999" % self.p2sh_start
        # assets_v2 lifts the refusal of restricted assets on P2SH (see feature_p2ah.py)
        v2 = "-vbparams=assets_v2:%d:%d" % (NEVER, NEVER + 1)
        self.extra_args = [
            ["-assetindex", "-addressindex", "-acceptnonstdtxn=0", vb, v2],
            ["-assetindex", vb, v2],
            ["-assetindex", "-vbparams=p2sh_assets:%d:%d" % (NEVER, NEVER + 1), v2],
        ]

    def p2sh_status(self, node):
        return node.getblockchaininfo()["bip9_softforks"]["p2sh_assets"]["status"]

    def htlc(self, secret_hash, recipient, sender, locktime):
        return CScript([OP_IF, OP_SHA256, secret_hash, OP_EQUALVERIFY, recipient.get_pubkey().get_bytes(), OP_CHECKSIG,
                        OP_ELSE, locktime, OP_CHECKLOCKTIMEVERIFY, OP_DROP, sender.get_pubkey().get_bytes(), OP_CHECKSIG,
                        OP_ENDIF])

    def fund_key(self, key, amount=10):
        """Send RVN to a key the test holds; return (utxo dict, scriptPubKey bytes)."""
        n0 = self.nodes[0]
        addr = key_to_p2pkh(key.get_pubkey().get_bytes())
        txid = n0.sendtoaddress(addr, amount)
        tx = n0.decoderawtransaction(n0.getrawtransaction(txid))
        for out in tx["vout"]:
            if out["scriptPubKey"].get("addresses") == [addr]:
                return {"txid": txid, "vout": out["n"], "amount": out["value"]}, hex_str_to_bytes(out["scriptPubKey"]["hex"]), addr
        raise AssertionError("funding output not found")

    def find_asset_vout(self, txid, address, node=None):
        node = node or self.nodes[0]
        tx = node.decoderawtransaction(node.getrawtransaction(txid))
        for out in tx["vout"]:
            spk = out["scriptPubKey"]
            if "asset" in spk and spk.get("addresses") == [address]:
                return out["n"], hex_str_to_bytes(spk["hex"]), spk
        raise AssertionError("asset output to %s not found" % address)

    def reissue_to(self, node, owner_address):
        """A reissue of ASSET whose owner token change goes to owner_address"""
        utxo = [u for u in node.listunspent() if u["amount"] > 200][0]
        owner = node.listmyassets(ASSET + "!", True)[ASSET + "!"]["outpoints"][0]
        raw = node.createrawtransaction(
            [{"txid": utxo["txid"], "vout": utxo["vout"]}, {"txid": owner["txid"], "vout": owner["vout"]}],
            {"n1ReissueAssetXXXXXXXXXXXXXXWG9NLd": 100, node.getnewaddress(): utxo["amount"] - 101,
             owner_address: {"transfer": {ASSET + "!": 1}},
             node.getnewaddress(): {"reissue": {"asset_name": ASSET, "asset_quantity": 10}}})
        # createrawtransaction adds the owner token's change on the key hash of to_address: only the one to owner_address stays
        tx = from_hex(CTransaction(), raw)
        tx.vout = [o for o in tx.vout if not (o.scriptPubKey[:3] == b"\x76\xa9\x14" and b"rvnt" in o.scriptPubKey)]
        return from_hex(CTransaction(), node.signrawtransaction(to_hex(tx))["hex"])

    def block_with(self, node, tx):
        tmpl = node.getblocktemplate()
        coinbase = create_coinbase(tmpl["height"])
        coinbase.vout = [CTxOut(tmpl["coinbasevalue"], hex_str_to_bytes(node.validateaddress(node.getnewaddress())["scriptPubKey"]))]
        coinbase.rehash()
        block = create_block(int(tmpl["previousblockhash"], 16), coinbase, tmpl["curtime"])
        block.nVersion = tmpl["version"]
        block.nBits = int(tmpl["bits"], 16)
        tx.rehash()
        block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        block.solve()
        return to_hex(block)

    def run_test(self):
        n0, n1, n2 = self.nodes
        secret = b"sisyphus-p2sh-asset-secret"
        secret_hash = hashlib.sha256(secret).digest()
        alice, bob, fee_key = ECKey(), ECKey(), ECKey()
        alice.generate()
        bob.generate()
        fee_key.generate()
        alice_addr = key_to_p2pkh(alice.get_pubkey().get_bytes())
        bob_addr = key_to_p2pkh(bob.get_pubkey().get_bytes())

        self.log.info("Activate assets, P2SH assets still defined")
        n0.generate(432)
        self.sync_all()
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets"]["status"], "active")
        assert_equal(self.p2sh_status(n0), "defined")
        n0.issue(ASSET, 10000)
        n0.generate(1)
        self.sync_all()

        htlc1 = self.htlc(secret_hash, bob, alice, 5000)
        htlc1_addr = n0.decodescript(bytes_to_hex_str(htlc1))["p2sh"]

        self.log.info("Before activation: a transfer to a P2SH address is refused")
        assert_raises_rpc_error(None, "bad-txns-p2sh-assets-not-active", n0.transfer, ASSET, 100, htlc1_addr)

        owner_p2sh = n0.addmultisigaddress(1, [n0.getnewaddress()])
        reissue = self.reissue_to(n0, owner_p2sh)
        reissue_hex = to_hex(reissue)

        self.log.info("Signal and activate DEPLOYMENT_P2SH_ASSETS, up to the last block before it")
        mocktime = self.p2sh_start + 60
        # to the last block of a window each time: the state changes for the next block, so this stops at the last block before
        for _ in range(60):
            set_node_times(self.nodes, mocktime)
            if self.p2sh_status(n0) == "active":
                break
            left = 144 - (n0.getblockcount() + 1) % 144
            n0.generate(left)
            mocktime += left
        self.sync_all()
        activation = n0.getblockcount() + 1
        last_before = n0.getbestblockhash()

        self.log.info("Block %d, the last before activation, and the mempool below it: a reissue whose owner token change goes to P2SH is refused" % (activation - 1))
        n0.invalidateblock(last_before)
        assert_equal(n0.getblockcount(), activation - 2)
        assert_equal(self.p2sh_status(n0), "locked_in")
        assert_raises_rpc_error(None, "bad-txns-reissue-owner-outpoint-not-found", n0.sendrawtransaction, reissue_hex)
        early = self.block_with(n0, reissue)
        assert_equal(n0.getblocktemplate({"mode": "proposal", "data": early}), "bad-txns-reissue-owner-outpoint-not-found")
        assert_equal(n0.submitblock(early), "bad-txns-reissue-owner-outpoint-not-found")
        # the checks without context are made for it, in the block's reading: a coin spent twice
        twice = from_hex(CTransaction(), reissue_hex)
        twice.vin.append(twice.vin[0])
        assert_equal(n0.getblocktemplate({"mode": "proposal", "data": self.block_with(n0, twice)}), "bad-txns-inputs-duplicate")
        n0.reconsiderblock(last_before)
        assert_equal(n0.getbestblockhash(), last_before)
        assert_equal(self.p2sh_status(n0), "active")
        assert_equal(self.p2sh_status(n1), "active")
        assert_equal(self.p2sh_status(n2), "defined")
        set_node_times(self.nodes, mocktime)

        self.log.info("Block %d, the first with p2sh_assets: the same reissue is valid, the mempool takes it and it is mined" % activation)
        assert_equal(n0.getblocktemplate({"mode": "proposal", "data": self.block_with(n0, reissue)}), None)
        twice_block = self.block_with(n0, twice)
        assert_equal(n0.getblocktemplate({"mode": "proposal", "data": twice_block}), "bad-txns-inputs-duplicate")
        assert_equal(n0.submitblock(twice_block), "bad-txns-inputs-duplicate")
        assert_equal(n0.getbestblockhash(), last_before)
        reissue_txid = n0.sendrawtransaction(reissue_hex)
        mocktime += 10  # getblocktemplate keeps its last template for 5 seconds
        set_node_times(self.nodes, mocktime)
        assert reissue_txid in [t["txid"] for t in n0.getblocktemplate()["transactions"]]
        first = n0.generate(1)[0]
        assert_equal(n0.getblockcount(), activation)
        assert reissue_txid in n0.getblock(first)["tx"]
        assert_equal(n0.listassetbalancesbyaddress(owner_p2sh), {ASSET + "!": 1})
        sync_blocks(self.nodes[0:2])

        self.log.info("node2 (4.8.0 rules) refuses that block")
        time.sleep(2)
        assert_equal(n2.getbestblockhash(), last_before)
        assert first in [t["hash"] for t in n2.getchaintips() if t["status"] == "invalid"]
        disconnect_nodes(n1, 2)

        self.log.info("After activation: wallet transfer of an asset into an HTLC (P2SH)")
        txid = n0.transfer(ASSET, 100, htlc1_addr)[0]
        vout, htlc1_spk, spk = self.find_asset_vout(txid, htlc1_addr)
        assert_equal(spk["type"], "transfer_asset")
        assert_equal(spk["asset_script_type"], "scripthash")
        assert_equal(spk["asset"]["name"], ASSET)
        assert_equal(spk["asset"]["amount"], 100)
        assert_equal(htlc1_spk[0:23], CScript([OP_HASH160, hash160(htlc1), OP_EQUAL]))

        n0.generate(1)
        sync_blocks(self.nodes[0:2])

        self.log.info("Attribution: asset index and address index credit the P2SH address")
        assert_equal(n0.listassetbalancesbyaddress(htlc1_addr), {ASSET: 100})
        balances = {b["assetName"]: b["balance"] for b in n0.getaddressbalance({"addresses": [htlc1_addr]}, True)}
        assert_equal(balances[ASSET], 100 * 100000000)
        utxos = n0.getaddressutxos({"addresses": [htlc1_addr], "assetName": ASSET})
        assert_equal([(u["txid"], u["outputIndex"], u["satoshis"]) for u in utxos], [(txid, vout, 100 * 100000000)])

        self.log.info("After activation: a wallet reissue whose owner token change goes to P2SH is mined (block templates take it)")
        reissue_txid = n0.reissue(ASSET, 10, n0.getnewaddress(), owner_p2sh)[0]
        assert reissue_txid in n0.getrawmempool()
        assert reissue_txid in [t["txid"] for t in n0.getblocktemplate()["transactions"]]
        block = n0.generate(1)[0]
        assert reissue_txid in n0.getblock(block)["tx"]
        assert_equal(n0.listassetbalancesbyaddress(owner_p2sh), {ASSET + "!": 1})
        sync_blocks(self.nodes[0:2])

        self.log.info("HTLC claim: wrong secret refused, right secret accepted")
        fee_utxo, fee_spk, fee_addr = self.fund_key(fee_key)
        n0.generate(1)
        raw = n0.createrawtransaction([{"txid": txid, "vout": vout}, {"txid": fee_utxo["txid"], "vout": fee_utxo["vout"]}],
                                      {bob_addr: {"transfer": {ASSET: 100}}, fee_addr: fee_utxo["amount"] - 1})
        claim = from_hex(CTransaction(), raw)

        def sign_claim(preimage):
            claim.vin[1].scriptSig = CScript([sign_input(claim, 1, CScript(fee_spk), fee_key), fee_key.get_pubkey().get_bytes()])
            claim.vin[0].scriptSig = CScript([sign_input(claim, 0, htlc1, bob), preimage, OP_TRUE, htlc1])

        sign_claim(b"wrong-secret")
        assert_raises_rpc_error(-26, "mandatory-script-verify-flag-failed", n0.sendrawtransaction, to_hex(claim))
        sign_claim(secret)
        claim_txid = n0.sendrawtransaction(to_hex(claim))
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(bob_addr), {ASSET: 100})
        assert_equal(n0.listassetbalancesbyaddress(htlc1_addr), {})
        assert_equal(n0.getaddressutxos({"addresses": [htlc1_addr], "assetName": ASSET}), [])
        # The secret is in the claim, as a swap counterparty would read it
        assert secret.hex() in n0.getrawtransaction(claim_txid)

        self.log.info("HTLC refund: refused before the locktime, accepted after it")
        height = n0.getblockcount()
        locktime = height + 10
        htlc2 = self.htlc(secret_hash, bob, alice, locktime)
        htlc2_addr = n0.decodescript(bytes_to_hex_str(htlc2))["p2sh"]
        txid2 = n0.transfer(ASSET, 50, htlc2_addr)[0]
        vout2, _, _ = self.find_asset_vout(txid2, htlc2_addr)
        fee_utxo, fee_spk, fee_addr = self.fund_key(fee_key)
        n0.generate(1)
        raw = n0.createrawtransaction([{"txid": txid2, "vout": vout2, "sequence": 0xfffffffe},
                                       {"txid": fee_utxo["txid"], "vout": fee_utxo["vout"], "sequence": 0xfffffffe}],
                                      {alice_addr: {"transfer": {ASSET: 50}}, fee_addr: fee_utxo["amount"] - 1}, locktime)
        refund = from_hex(CTransaction(), raw)
        refund.vin[1].scriptSig = CScript([sign_input(refund, 1, CScript(fee_spk), fee_key), fee_key.get_pubkey().get_bytes()])
        refund.vin[0].scriptSig = CScript([sign_input(refund, 0, htlc2, alice), OP_FALSE, htlc2])
        assert_raises_rpc_error(-26, "non-final", n0.sendrawtransaction, to_hex(refund))
        n0.generate(locktime - n0.getblockcount())
        n0.sendrawtransaction(to_hex(refund))
        n0.generate(1)
        assert_equal(n0.listassetbalancesbyaddress(alice_addr), {ASSET: 50})
        assert_equal(n0.listassetbalancesbyaddress(htlc2_addr), {})

        self.log.info("2-of-3 multisig holding an asset, signed by two wallets")
        third = ECKey()
        third.generate()
        pub0 = n0.validateaddress(n0.getnewaddress())["pubkey"]
        n1_addr = n1.getnewaddress()
        pub1 = n1.validateaddress(n1_addr)["pubkey"]
        keys = [pub0, pub1, bytes_to_hex_str(third.get_pubkey().get_bytes())]
        ms = n0.addmultisigaddress(2, keys)
        assert_equal(n1.addmultisigaddress(2, keys), ms)
        ms_info = n0.validateaddress(ms)
        txid3 = n0.transfer(ASSET, 200, ms)[0]
        vout3, ms_spk, _ = self.find_asset_vout(txid3, ms)
        n0.generate(1)
        self.sync_all([self.nodes[0:2]])
        fee = n0.listunspent()[0]
        change = n0.getnewaddress()
        raw = n0.createrawtransaction([{"txid": txid3, "vout": vout3}, {"txid": fee["txid"], "vout": fee["vout"]}],
                                      {n1_addr: {"transfer": {ASSET: 200}}, change: fee["amount"] - 1})
        prevtxs = [{"txid": txid3, "vout": vout3, "scriptPubKey": bytes_to_hex_str(ms_spk), "redeemScript": ms_info["hex"], "amount": 0}]
        half = n0.signrawtransaction(raw, prevtxs)
        assert_equal(half["complete"], False)
        full = n1.signrawtransaction(half["hex"], prevtxs)
        assert_equal(full["complete"], True)
        n0.sendrawtransaction(full["hex"])
        n0.generate(1)
        self.sync_all([self.nodes[0:2]])
        assert_equal(n1.listmyassets(ASSET), {ASSET: 200})
        assert_equal(n0.listassetbalancesbyaddress(ms), {})

        self.log.info("Restricted assets are refused on P2SH")
        n0.issue("RESTR", 1000)
        n0.generate(1)
        n0.issuerestrictedasset("$RESTR", 1000, "true", n0.getnewaddress())
        n0.generate(1)
        assert_raises_rpc_error(None, "bad-txns-p2sh-restricted-asset", n0.transfer, "$RESTR", 1, htlc1_addr)

        self.log.info("Asset after a 25 byte prefix that is not P2PKH: non-standard, valid, credited to nobody")
        dummy = ECKey()
        dummy.generate()
        dummy_addr = key_to_p2pkh(dummy.get_pubkey().get_bytes())
        asset_utxo = max(n0.listmyassets(ASSET, True)[ASSET]["outpoints"], key=lambda u: u["amount"])
        rvn = n0.listunspent()[0]
        raw = n0.createrawtransaction([{"txid": asset_utxo["txid"], "vout": asset_utxo["vout"]}, {"txid": rvn["txid"], "vout": rvn["vout"]}],
                                      {dummy_addr: {"transfer": {ASSET: 10}}, n0.getnewaddress(): rvn["amount"] - 1,
                                       n0.getnewaddress(): {"transfer": {ASSET: asset_utxo["amount"] - 10}}})
        tx = from_hex(CTransaction(), raw)
        for out in tx.vout:
            spk = bytearray(out.scriptPubKey)
            if len(spk) > 25 and spk[25] == 0xc0 and spk[3:23] == hash160(dummy.get_pubkey().get_bytes()):
                spk[0] = int(OP_NOP)
                spk[24] = int(OP_NOP)
                out.scriptPubKey = bytes(spk)
        signed = n0.signrawtransaction(to_hex(tx))
        assert_equal(signed["complete"], True)
        assert_raises_rpc_error(-26, "scriptpubkey", n0.sendrawtransaction, signed["hex"])
        odd_txid = n1.sendrawtransaction(signed["hex"])
        n1.generate(1)
        self.sync_all([self.nodes[0:2]])
        decoded = n0.decoderawtransaction(n0.getrawtransaction(odd_txid))
        odd = [o for o in decoded["vout"] if o["scriptPubKey"].get("asset_script_type") == "nonstandard"]
        assert_equal(len(odd), 1)
        assert_equal(odd[0]["scriptPubKey"]["addresses"], [])
        assert_equal(odd[0]["scriptPubKey"]["asset"]["amount"], 10)
        # The address index does not credit the key hash in bytes 3-22 with an output that key cannot spend
        assert_equal(n0.getaddressutxos({"addresses": [dummy_addr], "assetName": ASSET}), [])
        # Consensus bookkeeping is unchanged: the asset database still credits that key hash
        assert_equal(n0.listassetbalancesbyaddress(dummy_addr), {ASSET: 10})


if __name__ == '__main__':
    P2SHAssetsTest().main()
