#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Fee bumping (BIP 125) for offer takes, HTLC claims and refunds: decision O-1 (docs/proposals/rbf.md, offerwallet.h).

- A take doesn't signal unless the taker asks (not even with -walletrbf=1), so the maker can't replace a pending take
  by spending the offered input with a higher fee. With replaceable=true the maker can.
- An HTLC claim signals while more than -htlcclaimmargin blocks are left before the refund opens. When the margin
  starts the wallet replaces a pending claim with a final one, and a refund can't evict that. Inside the margin a claim
  can't be made to signal.
- A refund signals.

node 0 makes offers and funds HTLCs, node 1 takes and claims (and mines, so it can keep a claim pending), node 2 holds
an HTLC refund key and runs with -blocksonly, so it builds a refund without seeing the pending claim.
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import (assert_equal, assert_raises_rpc_error, sync_blocks, sync_mempools, wait_until)

MARGIN = 12
HOLD = -100000000  # satoshis: keeps a transaction in the miner's mempool and out of its blocks


class OffersRBFTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        base = ["-assetindex", "-txindex", "-fallbackfee=0.01", "-mempoolreplacement=1"]
        self.extra_args = [base, base + ["-walletrbf=1"], base + ["-blocksonly"]]

    def mine(self, node, n=1):
        node.generate(n)
        sync_blocks(self.nodes)

    def signals(self, node, txid):
        return any(i["sequence"] <= 0xfffffffd for i in node.getrawtransaction(txid, 1)["vin"])

    def pubkey(self, node):
        return node.validateaddress(node.getnewaddress())["pubkey"]

    def spender(self, node, txid, vout):
        for t in node.getrawmempool():
            if any(i.get("txid") == txid and i.get("vout") == vout for i in node.getrawtransaction(t, 1)["vin"]):
                return t
        return None

    def setup_chain_state(self):
        n0, n1, n2 = self.nodes
        n0.generate(1)
        sync_blocks(self.nodes)
        for _ in range(18):
            n0.generate(25)
        sync_blocks(self.nodes)
        for node in (n1, n2):
            for _ in range(3):
                n0.sendtoaddress(node.getnewaddress(), 1000)
        self.mine(n0)
        n1.issue("SILVER", 500, "", "", 0, True)
        sync_mempools([n0, n1])
        self.mine(n0)

    def maker_cancel(self, made, fee):
        """The maker spends the offered coins back to itself with the given fee: signed raw hex"""
        n0 = self.nodes[0]
        txid, vout = made["outpoints"][0][:64], int(made["outpoints"][0][65:])
        value = n0.gettxout(txid, vout, False)["value"]
        raw = n0.createrawtransaction([{"txid": txid, "vout": vout}], {n0.getnewaddress(): value - fee})
        signed = n0.signrawtransaction(raw)
        assert signed["complete"]
        return signed["hex"]

    def test_take(self):
        n0, n1, n2 = self.nodes
        self.log.info("Take: doesn't signal by default, even with -walletrbf=1")
        made = n0.createoffer({"coins": 5}, {"asset": "SILVER", "quantity": 1})
        self.mine(n0)
        # the maker's input of a core offer is final (0xffffffff): it never makes a take signal
        maker_in = [i for i in n1.decoderawtransaction(n1.takeoffer(made["offer"], {"dry_run": True})["hex"])["vin"]
                    if "%s:%d" % (i["txid"], i["vout"]) == made["outpoints"][0]]
        assert_equal([i["sequence"] for i in maker_in], [0xffffffff])
        take = n1.takeoffer(made["offer"])
        sync_mempools([n0, n1])
        assert not self.signals(n1, take["txid"])
        assert_equal(n1.getrawtransaction(take["txid"], 1)["vin"][0]["sequence"], 0xffffffff)
        assert_equal(n1.gettransaction(take["txid"])["bip125-replaceable"], "no")

        self.log.info("Take: the maker can't cancel a pending take, not even with a much higher fee")
        assert_raises_rpc_error(-4, None, n0.canceloffer, made["offer"])
        assert_raises_rpc_error(-26, "txn-mempool-conflict", n0.sendrawtransaction, self.maker_cancel(made, 1), True)
        assert take["txid"] in n0.getrawmempool()
        self.mine(n0)
        assert take["txid"] in n0.getblock(n0.getbestblockhash())["tx"]

        self.log.info("Take with replaceable=true signals, and then the maker can replace it by fee")
        made = n0.createoffer({"coins": 5}, {"asset": "SILVER", "quantity": 1})
        self.mine(n0)
        take = n1.takeoffer(made["offer"], {"replaceable": True})
        sync_mempools([n0, n1])
        assert self.signals(n1, take["txid"])
        assert_equal(n1.gettransaction(take["txid"])["bip125-replaceable"], "yes")
        cancel = n0.sendrawtransaction(self.maker_cancel(made, 1), True)
        assert take["txid"] not in n0.getrawmempool()
        self.mine(n0)
        assert cancel in n0.getblock(n0.getbestblockhash())["tx"]

    def test_refund(self):
        n0, n1, n2 = self.nodes
        self.log.info("Refund: signals by default; replaceable=false makes it final")
        for replaceable in (None, False):
            made = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "blocks": 3, "fund": {"coins": 3}})
            self.mine(n0, 4)
            refund = n0.refundhtlc(made["address"]) if replaceable is None else n0.refundhtlc(made["address"], None, {"replaceable": False})
            assert_equal(refund["replaceable"], replaceable is None)
            assert_equal(self.signals(n0, refund["txid"]), replaceable is None)
            self.mine(n0)

    def test_claim_margin(self):
        n0, n1, n2 = self.nodes
        self.log.info("Claim inside the margin: doesn't signal, and can't be made to")
        near = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "blocks": MARGIN - 4, "fund": {"coins": 1}})
        self.mine(n0)
        dry = n1.claimhtlc(near["script"], near["secret"], near["txid"], {"dry_run": True})
        assert_equal(dry["replaceable"], False)
        assert_raises_rpc_error(-4, "htlcclaimmargin", n1.claimhtlc, near["script"], near["secret"], near["txid"], {"replaceable": True})

        self.log.info("Time locks: the margin is in block times")
        mtp = n0.getblockchaininfo()["mediantime"]
        for offset, expect in ((300, False), (100000, True)):
            made = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "template": "sisyphus", "locktime": mtp + offset, "fund": {"coins": 1}})
            self.mine(n0)
            assert_equal(n1.claimhtlc(made["script"], made["secret"], made["txid"], {"dry_run": True})["replaceable"], expect)

        self.log.info("Claim far from the refund: signals; when the margin starts the wallet replaces it with a final claim")
        made = n0.createhtlc({"recipient_pubkey": self.pubkey(n1), "refund_pubkey": self.pubkey(n2), "blocks": MARGIN + 8, "fund": {"coins": 7}})
        self.mine(n0)
        locktime = made["locktime"]
        claim = n1.claimhtlc(made["script"], made["secret"], made["txid"])
        assert_equal(claim["replaceable"], True)
        assert self.signals(n1, claim["txid"])
        vin = n1.getrawtransaction(claim["txid"], 1)["vin"][0]
        contract_out = (vin["txid"], vin["vout"])
        n1.prioritisetransaction(claim["txid"], 0, HOLD)
        while True:
            self.mine(n1)
            if locktime - (n1.getblockcount() + 1) < MARGIN:
                break
            assert claim["txid"] in n1.getrawmempool()
            assert_equal(self.spender(n1, *contract_out), claim["txid"])
        wait_until(lambda: claim["txid"] not in n1.getrawmempool(), err_msg="the signalling claim was not replaced", timeout=30)
        final = self.spender(n1, *contract_out)
        assert final is not None
        assert not self.signals(n1, final)
        assert_equal(n1.gettransaction(final)["bip125-replaceable"], "no")
        sync_mempools([n0, n1])
        assert_equal(n0.decodehtlc(final)["secret"], made["secret"])

        self.log.info("The refund opens: a refund can't evict the pending final claim")
        n1.prioritisetransaction(final, 0, HOLD)
        while n1.getblockcount() < locktime:
            self.mine(n1)
        assert final in n1.getrawmempool()
        assert final not in n2.getrawmempool()  # -blocksonly: node 2 hasn't seen the claim
        refund = n2.refundhtlc(made["script"], "%s:%d" % contract_out)
        assert_equal(refund["replaceable"], True)
        # with the hold the claim's fee counts as negative, so a signalling claim would lose to this refund
        assert_raises_rpc_error(-26, "txn-mempool-conflict", n1.sendrawtransaction, refund["hex"], True)
        assert final in n1.getrawmempool()
        n1.prioritisetransaction(final, 0, -HOLD)
        self.mine(n1)
        assert final in n1.getblock(n1.getbestblockhash())["tx"]

    def run_test(self):
        self.setup_chain_state()
        self.test_take()
        self.test_refund()
        self.test_claim_margin()


if __name__ == '__main__':
    OffersRBFTest().main()
