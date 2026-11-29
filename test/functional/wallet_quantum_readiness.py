#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Wallet behaviour that keeps public keys off chain (docs/proposals/quantum-readiness.md).

- generate pays the coinbase to a key hash, not to a bare public key
- -avoidpartialspends (default on): spending one coin of an address spends all of them
- -avoidpartialspends=0: the coin left behind is reported as exposed
  (listunspent, validateaddress, getwalletinfo, listexposedaddresses), including assets
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_greater_than, Decimal


class WalletQuantumReadinessTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [[], ["-avoidpartialspends=0"], []]

    def utxos_at(self, node, address):
        return [u for u in node.listunspent(0) if u.get("address") == address]

    def run_test(self):
        n0, n1, n2 = self.nodes

        self.log.info("Coinbase outputs from generate pay to a key hash")
        block = n0.getblock(n0.generate(1)[0])
        coinbase = n0.decoderawtransaction(n0.getrawtransaction(block["tx"][0]))
        assert_equal(coinbase["vout"][0]["scriptPubKey"]["type"], "pubkeyhash")
        n0.generate(431)  # also activates assets
        self.sync_all()

        for node, label in ((n0, "default"), (n1, "-avoidpartialspends=0")):
            self.log.info("Two coins on one address, then spend a little (%s)" % label)
            addr = node.getnewaddress()
            n2.generate(1)
            self.sync_all()
            n0.sendtoaddress(addr, 10)
            n0.sendtoaddress(addr, 10)
            n0.generate(1)
            self.sync_all()
            assert_equal(len(self.utxos_at(node, addr)), 2)
            assert_equal(node.validateaddress(addr)["pubkey_exposed"], False)

            # Spend from this address only: lock every other coin of the wallet
            others = [{"txid": u["txid"], "vout": u["vout"]} for u in node.listunspent(0) if u.get("address") != addr]
            node.lockunspent(False, others)
            node.sendtoaddress(n2.getnewaddress(), 1)
            node.lockunspent(True, others)
            n0.generate(1)
            self.sync_all()

            left = self.utxos_at(node, addr)
            assert_equal(node.validateaddress(addr)["pubkey_exposed"], True)
            if label == "default":
                assert_equal(left, [])
                assert addr not in [e["address"] for e in node.listexposedaddresses()]
                assert addr in [e["address"] for e in node.listexposedaddresses(True)]
            else:
                assert_equal(len(left), 1)
                assert_equal(left[0]["pubkey_exposed"], True)
                exposed = {e["address"]: e for e in node.listexposedaddresses()}
                assert_equal(exposed[addr]["amount"], Decimal("10"))
                assert_equal(exposed[addr]["utxos"], 1)
                info = node.getwalletinfo()
                assert_greater_than(info["exposed_balance"], Decimal("9.99"))
                assert_greater_than(info["exposed_utxos"], 0)
                self.exposed_addr = addr

        self.log.info("Fresh addresses are not exposed")
        fresh = n1.getnewaddress()
        assert_equal(n1.validateaddress(fresh)["pubkey_exposed"], False)
        assert all(not u["pubkey_exposed"] for u in n1.listunspent() if u.get("address") != self.exposed_addr)

        self.log.info("Assets left on an exposed address are listed too")
        n1.generate(101)
        self.sync_all()
        n1.issue("QREADY", 1000, self.exposed_addr)
        n1.generate(1)
        self.sync_all()
        exposed = {e["address"]: e for e in n1.listexposedaddresses()}
        assert_equal(exposed[self.exposed_addr]["assets"]["QREADY"], Decimal("1000"))


if __name__ == '__main__':
    WalletQuantumReadinessTest().main()
