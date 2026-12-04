#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Mempool address index deltas for asset transfers.

An unconfirmed asset transfer must show in getaddressmempool as a positive delta for the receiving
address and a negative one for the spent input, with the same signs getaddressdeltas gives once the
transfer is mined. v4.8.0 gives these signs, and this is
the same test as Evrmore's.
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal

COIN = 100000000


class AddressIndexAssetsMempoolTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [["-addressindex", "-assetindex"]]

    def asset_deltas(self, entries, name):
        return sorted(e["satoshis"] for e in entries if e.get("assetName") == name)

    def run_test(self):
        node = self.nodes[0]
        node.generate(432)

        issuer = node.getnewaddress()
        node.issue(asset_name="IDXDELTA", qty=100, to_address=issuer)
        node.generate(1)

        receiver = node.getnewaddress()
        txid = node.transfer("IDXDELTA", 30, receiver)[0]

        self.log.info("Receiving address: a positive mempool delta")
        mempool = node.getaddressmempool({"addresses": [receiver]}, True)
        assert_equal(self.asset_deltas(mempool, "IDXDELTA"), [30 * COIN])
        assert all(e["txid"] == txid for e in mempool)

        self.log.info("Spending address: a negative delta for the input")
        mempool = node.getaddressmempool({"addresses": [issuer]}, True)
        assert_equal(self.asset_deltas(mempool, "IDXDELTA"), [-100 * COIN])

        self.log.info("Mined: the confirmed deltas have the same signs")
        node.generate(1)
        assert_equal(node.getaddressmempool({"addresses": [receiver]}, True), [])
        deltas = node.getaddressdeltas({"addresses": [receiver], "assetName": "IDXDELTA"})
        assert_equal([d["satoshis"] for d in deltas], [30 * COIN])


if __name__ == '__main__':
    AddressIndexAssetsMempoolTest().main()
