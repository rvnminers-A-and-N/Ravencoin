#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""walletassetauthop with broadcast=false: an operation with a token held at a token-controlled address that needs
the tokens of two holders. node0 prepares and signs what it can, node1 adds its signature, the result is sent.
Also: the default still sends at once and gives the txid; without the other holder's token place it can't be built."""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, sync_blocks, sync_mempools


class AssetAuthOpCosignTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [["-assetindex", "-vbparams=assets_v2:0:999999999999"]] * 2

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)

    def mine(self, n=1):
        self.nodes[0].generate(n)
        sync_blocks(self.nodes)

    def token(self, node, name):
        out = node.listmyassets(name, True)[name]["outpoints"][0]
        return {"txid": out["txid"], "vout": out["vout"]}

    def run_test(self):
        n0, n1 = self.nodes
        self.mine(440)
        while n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"] != "active":
            self.mine(144)

        self.log.info("A token-controlled address that needs KEYA! and KEYB!, holding OPS!")
        for name in ("KEYA", "KEYB", "OPS"):
            n0.issue(name, 1000)
        self.mine()
        n0.transfer("KEYB!", 1, n1.getnewaddress())
        n0.sendtoaddress(n1.getnewaddress(), 10)
        tca = n0.addassetauthaddress(2, ["KEYA!", "KEYB!"])["address"]
        n0.transfer("OPS!", 1, tca)
        n0.sendtoaddress(tca, 600)
        self.mine()
        n1.addassetauthaddress(2, ["KEYA!", "KEYB!"])
        to = n0.getnewaddress()

        self.log.info("Alone, node0 can't authorise it")
        assert_raises_rpc_error(-4, "cannot authorize", n0.walletassetauthop, tca, "reissue", {"asset_name": "OPS", "qty": 5, "to_address": to})

        self.log.info("Prepared for the other holder: signed by node0, not complete, not sent")
        roots = {"KEYB!": self.token(n1, "KEYB!")}
        before = n0.getrawmempool()
        tx = n0.walletassetauthop(tca, "reissue", {"asset_name": "OPS", "qty": 5, "to_address": to}, {"roots": roots, "broadcast": False})
        assert_equal(tx["complete"], False)
        assert_equal(sorted(tx["required_tokens"]), ["KEYA!", "KEYB!"])
        assert_equal(list(tx["preimages"]), [tca])
        assert_equal(n0.getrawmempool(), before)
        assert_raises_rpc_error(-26, "", n0.sendrawtransaction, tx["hex"])

        self.log.info("node1 checks and adds its signature; then it is complete and valid")
        both = n1.signrawtransaction(tx["hex"], tx["prevtxs"], None, "ALL", True)
        assert_equal(both["complete"], True)
        assert_equal(n1.verifyassetauth(both["hex"])["valid"], True)
        n1.sendrawtransaction(both["hex"])
        sync_mempools(self.nodes)
        self.mine()
        assert_equal(n0.getassetdata("OPS")["amount"], 1005)
        # the token went back to the address
        assert_equal(n0.listassetbalancesbyaddress(tca)["OPS!"], 1)

        self.log.info("A wallet that holds enough tokens: broadcast=false is complete; the default sends and gives the txid")
        n1.transfer("KEYB!", 1, n0.getnewaddress())
        sync_mempools(self.nodes)
        self.mine()
        tx = n0.walletassetauthop(tca, "reissue", {"asset_name": "OPS", "qty": 1, "to_address": to}, {"broadcast": False})
        assert_equal(tx["complete"], True)
        txid = n0.walletassetauthop(tca, "reissue", {"asset_name": "OPS", "qty": 2, "to_address": to})
        assert_equal(len(txid), 64)
        self.mine()
        assert_equal(n0.getassetdata("OPS")["amount"], 1007)


if __name__ == '__main__':
    AssetAuthOpCosignTest().main()
