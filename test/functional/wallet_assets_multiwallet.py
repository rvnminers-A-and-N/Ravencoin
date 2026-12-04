#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Test that asset lists, restricted-asset tags and message channels cover every loaded wallet, not only the first one."""

import os
import shutil

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, wait_until


class AssetsMultiwalletTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [["-assetindex", "-wallet=w1", "-wallet=w2"]]

    def wallets(self):
        node = self.nodes[0]
        return node.get_wallet_rpc("w1"), node.get_wallet_rpc("w2")

    def run_test(self):
        node = self.nodes[0]
        w1, w2 = self.wallets()
        w1.generate(432)
        forks = node.getblockchaininfo()["bip9_softforks"]
        if "messaging_restricted" in forks:  # active from the start where it isn't listed
            assert_equal("active", forks["messaging_restricted"]["status"])
        w1.sendtoaddress(w2.getnewaddress(), 5000)
        w1.generate(1)

        self.log.info("listmyassets lists the assets of the wallet that asks")
        w1.issue("ONE", 100)
        w2.issue("TWO", 200)
        w1.generate(1)
        assert_equal(w1.listmyassets(), {"ONE": 100, "ONE!": 1})
        assert_equal(w2.listmyassets(), {"TWO": 200, "TWO!": 1})
        assert_equal(w2.listmyassets("TWO", True)["TWO"]["balance"], 200)
        assert_equal(w1.listmyassets("TWO"), {})
        assert_equal(w2.listmyassets("T*"), {"TWO": 200, "TWO!": 1})
        assert_raises_rpc_error(-19, "Wallet file not specified", node.listmyassets)

        self.log.info("An asset sent to the second wallet moves between the lists")
        w1.transfer("ONE", 40, w2.getnewaddress())
        w1.generate(1)
        assert_equal(w1.listmyassets("ONE"), {"ONE": 60, "ONE!": 1})  # a name is also a prefix
        assert_equal(w2.listmyassets("ONE"), {"ONE": 40})

        self.log.info("Owner tokens and assets received by the second wallet subscribe to their channels")
        assert "TWO!" in node.viewallmessagechannels()
        assert "ONE!" in node.viewallmessagechannels()
        w1.issue("THREE", 10)
        w1.generate(1)
        node.unsubscribefromchannel("THREE!")
        w1.transfer("THREE!", 1, w2.getnewaddress())
        w1.generate(1)
        assert "THREE!" in node.viewallmessagechannels()

        self.log.info("Tags on addresses of the second wallet are kept as the node's own")
        w2_tagged = w2.getnewaddress()
        w1_tagged = w1.getnewaddress()
        w1.issuequalifierasset("#KYC")
        w1.generate(1)
        w1.addtagtoaddress("#KYC", w2_tagged)
        w1.addtagtoaddress("#KYC", w1_tagged)
        w1.generate(1)
        tagged = sorted(t["Address"] for t in node.viewmytaggedaddresses() if t["Tag Name"] == "#KYC")
        assert_equal(tagged, sorted([w1_tagged, w2_tagged]))

        self.log.info("Freezing an address of the second wallet is kept as well")
        w1.issue("RES", 10)
        w1.generate(1)
        w1.issuerestrictedasset("$RES", 100, "KYC", w1_tagged)
        w1.generate(1)
        w1.freezeaddress("$RES", w2_tagged)
        w1.generate(1)
        frozen = [r["Address"] for r in node.viewmyrestrictedaddresses() if r["Asset Name"] == "$RES"]
        assert_equal(frozen, [w2_tagged])

        self.log.info("The first scan for channels covers every wallet")
        self.stop_node(0)
        shutil.rmtree(os.path.join(node.datadir, "regtest", "messages"))
        self.start_node(0, self.extra_args[0])
        # The scan runs at the end of the start, while calls are already answered
        wait_until(lambda: {"ONE!", "TWO!", "THREE!"} <= set(self.nodes[0].viewallmessagechannels()), err_msg="channels of both wallets", timeout=60)


if __name__ == '__main__':
    AssetsMultiwalletTest().main()
