#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
BIP 125 opt-in in partially signed transactions (docs/proposals/rbf.md, PSBT row).

- createpsbt: the replaceable argument, as createrawtransaction; a contradicting sequence is refused;
- walletcreatefundedpsbt: the replaceable option (default -walletrbf) for the inputs given and the ones the wallet adds;
- a replaceable PSBT transaction, once sent, is bumped with bumpfee (all inputs are the wallet's);
- the inputs of a PSBT to start from (an offer) keep their sequence numbers.
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

RBF = 0xfffffffd
NO_RBF = 0xfffffffe
FINAL = 0xffffffff


class PSBTRbfTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        common = ["-txindex", "-fallbackfee=0.01", "-mempoolreplacement=1"]
        self.extra_args = [common, common + ["-walletrbf=1"]]

    def sequences(self, node, psbt):
        return [i["sequence"] for i in node.decodepsbt(psbt)["tx"]["vin"]]

    def run_test(self):
        n0, n1 = self.nodes
        n0.generate(110)  # several mature coinbase outputs: the funding below needs more than one
        self.sync_all()
        coin = n0.listunspent()[0]
        ins = [{"txid": coin["txid"], "vout": coin["vout"]}]
        outs = [{n1.getnewaddress(): 1}]

        self.log.info("createpsbt")
        assert_equal(self.sequences(n0, n0.createpsbt(ins, outs)), [FINAL])
        assert_equal(self.sequences(n0, n0.createpsbt(ins, outs, 0, False)), [FINAL])
        assert_equal(self.sequences(n0, n0.createpsbt(ins, outs, 0, True)), [RBF])
        assert_equal(self.sequences(n0, n0.createpsbt(ins, outs, 1, False)), [NO_RBF])
        assert_raises_rpc_error(-8, "contradict replaceable", n0.createpsbt,
                                [dict(ins[0], sequence=FINAL)], outs, 0, True)

        self.log.info("walletcreatefundedpsbt: the option, else -walletrbf")
        many = [{n1.getnewaddress(): coin["amount"] + 1}]  # more than one coinbase output: the wallet adds inputs
        default = n0.walletcreatefundedpsbt([], many)["psbt"]
        assert set(self.sequences(n0, default)) == {NO_RBF}
        rbf = n0.walletcreatefundedpsbt(ins, many, 0, {"replaceable": True})["psbt"]
        seq = self.sequences(n0, rbf)
        assert len(seq) > 1 and set(seq) == {RBF}, seq
        off = n0.walletcreatefundedpsbt(ins, many, 0, {"replaceable": False})["psbt"]
        assert RBF not in self.sequences(n0, off)
        # node1 runs with -walletrbf=1 (the coin of the PSBTs above stays out of this send)
        n0.lockunspent(False, ins)
        n0.sendtoaddress(n1.getnewaddress(), 50)
        n0.lockunspent(True, ins)
        n0.generate(1)
        self.sync_all()
        assert_equal(set(self.sequences(n1, n1.walletcreatefundedpsbt([], [{n0.getnewaddress(): 1}])["psbt"])), {RBF})
        assert RBF not in self.sequences(n1, n1.walletcreatefundedpsbt([], [{n0.getnewaddress(): 1}], 0, {"replaceable": False})["psbt"])

        self.log.info("A replaceable PSBT transaction is bumped")
        # made again: walletcreatefundedpsbt doesn't lock its coins, and the send above may have spent some
        rbf = n0.walletcreatefundedpsbt(ins, many, 0, {"replaceable": True})["psbt"]
        signed = n0.walletprocesspsbt(rbf)
        assert_equal(signed["complete"], True)
        txid = n0.sendrawtransaction(n0.finalizepsbt(signed["psbt"])["hex"])
        assert_equal(n0.gettransaction(txid)["bip125-replaceable"], "yes")
        bumped = n0.bumpfee(txid)
        assert bumped["fee"] > bumped["origfee"]
        mempool = n0.getrawmempool()
        assert txid not in mempool and bumped["txid"] in mempool
        n0.generate(1)
        self.sync_all()
        assert bumped["txid"] in n0.getblock(n0.getbestblockhash())["tx"]

        self.log.info("The inputs of a PSBT to start from keep their sequence numbers")
        theirs = n1.listunspent()[0]
        offer = n1.createpsbt([{"txid": theirs["txid"], "vout": theirs["vout"], "sighashtype": "SINGLE|ANYONECANPAY"}],
                              [{n1.getnewaddress(): theirs["amount"] - Decimal("0.1")}])
        offer = n1.walletprocesspsbt(offer, True, "SINGLE|ANYONECANPAY")["psbt"]
        joined = n0.walletcreatefundedpsbt([], [{n0.getnewaddress(): 1}], 0, {"psbt": offer, "replaceable": True})["psbt"]
        seq = self.sequences(n0, joined)
        assert_equal(seq[0], FINAL)
        assert set(seq[1:]) == {RBF}, seq


if __name__ == '__main__':
    PSBTRbfTest().main()
