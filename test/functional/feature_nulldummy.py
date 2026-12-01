#!/usr/bin/env python3
# Copyright (c) 2016 The Bitcoin Core developers
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-mit-license.php.

"""
Test NULLDUMMY softfork.

Segwit, and with it NULLDUMMY, is active from the genesis block here (nSegwitEnabled in chainparams.cpp), so there
is no time before the activation that could be tested.

Connect to a single node.
Generate 2 blocks (save the coinbases for later).
Generate 430 more blocks (assets are active then).
[Policy/Consensus] Check that NULLDUMMY compliant transactions are accepted in the 433rd block.
[Policy/Consensus] Check that non-NULLDUMMY transactions are rejected.
"""

from io import BytesIO
import time
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_raises_rpc_error, hex_str_to_bytes, assert_equal
from test_framework.mininode import CTransaction, NetworkThread
from test_framework.blocktools import create_coinbase, create_block, add_witness_commitment
from test_framework.script import CScript

NULLDUMMY_ERROR = "64: non-mandatory-script-verify-flag (Dummy CHECKMULTISIG argument must be zero)"


def true_dummy(tx):
    script_sig = CScript(tx.vin[0].scriptSig)
    newscript = []
    for i in script_sig:
        if len(newscript) == 0:
            assert (len(i) == 0)
            newscript.append(b'\x51')
        else:
            newscript.append(i)
    # noinspection PyPep8Naming
    tx.vin[0].scriptSig = CScript(newscript)
    tx.rehash()


class NULLDUMMYTest(RavenTestFramework):

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [['-whitelist=127.0.0.1', '-walletprematurewitness']]

    def run_test(self):
        self.address = self.nodes[0].getnewaddress()
        self.ms_address = self.nodes[0].addmultisigaddress(1, [self.address])
        self.wit_address = self.nodes[0].addwitnessaddress(self.address)
        self.wit_ms_address = self.nodes[0].addwitnessaddress(self.ms_address)

        NetworkThread().start()  # Start up network handling in another thread
        self.coinbase_blocks = self.nodes[0].generate(2)  # Block 2
        coinbase_txid = []
        for i in self.coinbase_blocks:
            coinbase_txid.append(self.nodes[0].getblock(i)['tx'][0])
        self.nodes[0].generate(430)  # Block 432
        self.lastblockhash = self.nodes[0].getbestblockhash()
        self.tip = int("0x" + self.lastblockhash, 0)
        self.lastblockheight = 432
        self.lastblocktime = int(time.time()) + 432

        self.log.info("Test 1: NULLDUMMY compliant base transactions should be accepted to mempool and mined [433]")
        test1txs = [self.create_transaction(self.nodes[0], coinbase_txid[0], self.ms_address, 49)]
        txid1 = self.nodes[0].sendrawtransaction(test1txs[0].serialize_with_witness().hex(), True)
        test1txs.append(self.create_transaction(self.nodes[0], txid1, self.ms_address, 48))
        txid2 = self.nodes[0].sendrawtransaction(test1txs[1].serialize_with_witness().hex(), True)
        test1txs.append(self.create_transaction(self.nodes[0], coinbase_txid[1], self.wit_ms_address, 49))
        txid3 = self.nodes[0].sendrawtransaction(test1txs[2].serialize_with_witness().hex(), True)
        self.block_submit(self.nodes[0], test1txs, False, True)

        self.log.info("Test 2: Non-NULLDUMMY base multisig transaction is invalid")
        test2tx = self.create_transaction(self.nodes[0], txid2, self.address, 46)
        test4txs = [CTransaction(test2tx)]
        true_dummy(test2tx)
        assert_raises_rpc_error(-26, NULLDUMMY_ERROR, self.nodes[0].sendrawtransaction, test2tx.serialize_with_witness().hex(), True)
        self.block_submit(self.nodes[0], [test2tx])

        self.log.info("Test 3: Non-NULLDUMMY P2WSH multisig transaction invalid")
        test3tx = self.create_transaction(self.nodes[0], txid3, self.wit_address, 48)
        test4txs.append(CTransaction(test3tx))
        test3tx.wit.vtxinwit[0].scriptWitness.stack[0] = b'\x01'
        assert_raises_rpc_error(-26, NULLDUMMY_ERROR, self.nodes[0].sendrawtransaction, test3tx.serialize_with_witness().hex(), True)
        self.block_submit(self.nodes[0], [test3tx], True)

        self.log.info("Test 4: NULLDUMMY compliant base/witness transactions should be accepted to mempool and in block [434]")
        for i in test4txs:
            self.nodes[0].sendrawtransaction(i.serialize_with_witness().hex(), True)
        self.block_submit(self.nodes[0], test4txs, True, True)

    @staticmethod
    def create_transaction(node, txid, to_address, amount):
        inputs = [{"txid": txid, "vout": 0}]
        outputs = {to_address: amount}
        rawtx = node.createrawtransaction(inputs, outputs)
        signresult = node.signrawtransaction(rawtx)
        tx = CTransaction()
        f = BytesIO(hex_str_to_bytes(signresult['hex']))
        tx.deserialize(f)
        return tx

    def block_submit(self, node, txs, witness=False, accept=False):
        block = create_block(self.tip, create_coinbase(self.lastblockheight + 1), self.lastblocktime + 1)
        for tx in txs:
            tx.rehash()
            block.vtx.append(tx)
        block.hashMerkleRoot = block.calc_merkle_root()
        witness and add_witness_commitment(block)
        block.rehash()
        block.solve()
        node.submitblock(block.serialize(True).hex())
        if accept:
            assert_equal(node.getbestblockhash(), block.hash)
            self.tip = block.x16r
            self.lastblockhash = block.hash
            self.lastblocktime += 1
            self.lastblockheight += 1
        else:
            assert_equal(node.getbestblockhash(), self.lastblockhash)


if __name__ == '__main__':
    NULLDUMMYTest().main()
