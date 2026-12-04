#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Vault assets ^NAME held at a token-controlled address (P2AH): top-up, melt and votes with from_address, signed in turn
through PSBT. docs/proposals/vault-assets.md section 13, docs/proposals/psbt.md

Nodes:
  node0  holds KEYA! and the vault's owner token; makes the PSBTs
  node1  holds KEYB!; signs second
  node2  holds nothing; finalizes and sends
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

NAMES = ["KEYA!", "KEYB!"]
CONSENT = (True, "ALL", True, True, True)  # sign, ALL, bip32derivs, finalize, allow_assetauth


class VaultAssetsP2AHTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [["-assetindex", "-txindex", "-fallbackfee=0.0001"] for _ in range(3)]

    def mine(self, n=1):
        self.sync_all()
        while n > 0:  # in pieces, so that no call runs into the RPC timeout on a busy machine
            self.nodes[0].generate(min(n, 50))
            n -= 50
        self.sync_all()

    def root(self, node, name):
        out = node.listmyassets(name, True)[name]["outpoints"][0]
        return {name: {"txid": out["txid"], "vout": out["vout"]}}

    def units(self, address, name="^SHARE"):
        return Decimal(self.nodes[2].listassetbalancesbyaddress(address).get(name, 0))

    def held(self, address):
        return [a for a in self.nodes[0].listassetauthaddresses() if a["address"] == address][0]

    def cosign(self, result):
        """node1 signs what node0 started, node2 finalizes and sends"""
        n1, n2 = self.nodes[1:3]
        assert_equal(result["complete"], False)
        assert "txid" not in result
        assert_equal(sorted(result["required_tokens"]), NAMES)
        warnings = n2.decodepsbt(result["psbt"])["summary"]["warnings"]
        assert not any("which chain" in w for w in warnings), warnings
        # Without consent node1 refuses: signing KEYB! spends the token-controlled address
        assert_raises_rpc_error(-8, "KEYB! authorises this transaction to spend", n1.walletprocesspsbt, result["psbt"])
        signed = n1.walletprocesspsbt(result["psbt"], *CONSENT)
        assert_equal(signed["complete"], True)
        final = n2.finalizepsbt(signed["psbt"])
        assert_equal(final["complete"], True)
        txid = n2.sendrawtransaction(final["hex"])
        self.mine()
        return txid

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.log.info("assets_v2 and vault_assets active; tokens, a 2-of-2 token-controlled address and a vault")
        self.mine(600)
        forks = n0.getblockchaininfo()["bip9_softforks"]
        assert_equal((forks["assets_v2"]["status"], forks["vault_assets"]["status"]), ("active", "active"))
        for name in ("KEYA", "KEYB", "SHARE"):
            n0.issue(name, 1000)
        self.mine()
        n0.transfer("KEYB!", 1, n1.getnewaddress())
        n0.sendtoaddress(n1.getnewaddress(), 10)
        two = n0.addassetauthaddress(2, NAMES)["address"]
        assert_equal(n1.addassetauthaddress(2, NAMES)["address"], two)
        n0.issuevault("^SHARE", 100, 100, {"zero_remint_by_vote": True, "quorum_min": 1000, "threshold_min": 5001})
        self.mine()
        n0.transfer("^SHARE", 60, two)
        n0.sendtoaddress(two, 20)
        self.mine()
        assert_equal(self.units(two), 60)
        assert_equal(self.held(two)["balance"], 20)

        self.log.info("Refusals")
        roots = self.root(n1, "KEYB!")
        assert_raises_rpc_error(-8, "roots needs from_address", n0.meltvault, "^SHARE", 1, "", {"roots": roots})
        assert_raises_rpc_error(-8, "need from_address", n0.topupvault, "^SHARE", 1, {"fee_from": "wallet"})
        assert_raises_rpc_error(-8, "fee_from must be one of", n0.topupvault, "^SHARE", 1, {"from_address": two, "fee_from": "payout"})
        assert_raises_rpc_error(-5, "Not a P2AH address", n0.topupvault, "^SHARE", 1, {"from_address": n0.getnewaddress()})
        # Without node1's token the wallet can't authorize it
        assert_raises_rpc_error(-4, "Need 2 of [KEYA!, KEYB!]", n0.topupvault, "^SHARE", 1, {"from_address": two})
        assert_raises_rpc_error(-6, "Insufficient funds at the P2AH address", n0.topupvault, "^SHARE", 500, {"from_address": two, "roots": roots})

        self.log.info("Top-up from the token-controlled address, signed by both holders")
        result = n0.topupvault("^SHARE", 5, {"from_address": two, "roots": roots})
        assert_equal(n2.decodepsbt(result["psbt"])["summary"]["coins"]["fee"], result["fee"])
        self.cosign(result)
        info = n0.getvaultinfo("^SHARE")
        assert_equal((info["fund"], info["circulating"]), (105, 100))
        assert_equal(self.held(two)["balance"], 20 - 5 - result["fee"])

        self.log.info("Melt from it: the payout goes back to it, less the fee")
        coins = self.held(two)["balance"]
        result = n0.meltvault("^SHARE", 10, "", {"from_address": two, "roots": self.root(n1, "KEYB!")})
        assert_equal(result["payout"] + result["fee"], Decimal("10.5"))
        # The escrow release counts with the inputs: the PSBT shows the real fee, not a negative one
        coins_view = n2.decodepsbt(result["psbt"])["summary"]["coins"]
        assert_equal((coins_view["vault_release"], coins_view["fee"]), (Decimal("10.5"), result["fee"]))
        assert_equal(n2.analyzepsbt(result["psbt"])["fee"], result["fee"])
        self.cosign(result)
        info = n0.getvaultinfo("^SHARE")
        assert_equal((info["fund"], info["circulating"], info["melted"]), (Decimal("94.5"), 90, 10))
        assert_equal(self.units(two), 50)
        assert_equal(self.held(two)["balance"], coins + result["payout"])

        self.log.info("Melt to another address, fee from the token-controlled address")
        dest = n2.getnewaddress()
        coins = self.held(two)["balance"]
        result = n0.meltvault("^SHARE", 5, dest, {"from_address": two, "roots": self.root(n1, "KEYB!"), "fee_from": "address"})
        assert_equal(result["payout"], Decimal("5.25"))
        self.cosign(result)
        assert_equal(n2.getreceivedbyaddress(dest), Decimal("5.25"))
        assert_equal(self.units(two), 45)
        assert_equal(self.held(two)["balance"], coins - result["fee"])
        # More than it holds
        assert_raises_rpc_error(-4, "Not enough of asset ^SHARE", n0.meltvault, "^SHARE", 46, "", {"from_address": two, "roots": self.root(n1, "KEYB!")})

        self.log.info("A binding vote: the token-controlled address votes with its snapshot weight")
        action = {"type": "zero_remint", "amount": 5}
        p = n0.proposevaultaction("^SHARE", action, {"snapshot_delay": 0, "duration": 20})
        self.mine(p["voting_starts"] - n0.getblockcount() - 1)
        one = n0.addassetauthaddress(1, ["KEYA!"])["address"]  # held nothing at the snapshot
        n0.sendtoaddress(one, 1)
        self.mine()
        assert_raises_rpc_error(-32600, "held no ^SHARE after the snapshot", n0.votevault, p["txid"], "yes", {"from_address": one})
        result = n0.votevault(p["txid"], "yes", {"from_address": two, "roots": self.root(n1, "KEYB!")})
        self.cosign(result)
        n0.votevault(p["txid"], "no")  # node0's own 40 units
        self.mine()
        v = n0.getvaultvote(p["txid"])["proposal"]
        assert_equal((v["yes"], v["no"]), (45, 40))
        assert_equal(self.units(two), 45)  # its units went back to it
        # It votes again with no units left: one of its coins signs
        result = n0.meltvault("^SHARE", 45, "", {"from_address": two, "roots": self.root(n1, "KEYB!")})
        self.cosign(result)
        assert_equal(self.units(two), 0)
        result = n0.votevault(p["txid"], "abstain", {"from_address": two, "roots": self.root(n1, "KEYB!")})
        self.cosign(result)
        v = n0.getvaultvote(p["txid"])["proposal"]
        assert_equal((v["yes"], v["no"], v["abstain"]), (0, 40, 45))

        self.log.info("When this wallet's tokens are enough, it is sent at once")
        n0.transfer("^SHARE", 4, one)
        self.mine()
        result = n0.meltvault("^SHARE", 1, "", {"from_address": one})
        assert_equal(result["complete"], True)
        assert_equal(result["required_tokens"], ["KEYA!"])
        assert result["txid"] in n0.getrawmempool()
        self.mine()
        assert_equal(self.units(one), 3)
        fund = n0.getvaultinfo("^SHARE")["fund"]
        result = n0.topupvault("^SHARE", Decimal("0.5"), {"from_address": one, "broadcast": False})
        assert_equal((result["complete"], "txid" in result), (True, False))
        final = n2.finalizepsbt(result["psbt"])["hex"]
        pending = n2.sendrawtransaction(final)
        self.sync_all()

        self.log.info("One operation of a vault at a time in the mempool (VL-2), and the reason says so")
        assert_equal(n0.getvaultinfo("^SHARE")["pending_txid"], pending)
        assert_equal([v["pending_txid"] for v in n0.listvaults("^SHARE")], [pending])
        assert_raises_rpc_error(-26, "vault-op-already-in-mempool: ^SHARE has an unconfirmed operation, %s. A vault takes one at a time" % pending,
                                n0.topupvault, "^SHARE", 1)
        assert_raises_rpc_error(-26, "vault-op-already-in-mempool: ^SHARE has an unconfirmed operation", n0.meltvault, "^SHARE", 1, "", {"from_address": one})
        self.mine()
        assert_equal(n0.getvaultinfo("^SHARE")["pending_txid"], None)
        assert_equal(n0.getvaultinfo("^SHARE")["fund"], fund + Decimal("0.5"))
        # Signed before another operation was sent, then sent while that one waits: the node says why
        b = n0.topupvault("^SHARE", 2, {"from_address": two, "roots": self.root(n1, "KEYB!")})
        second = n1.walletprocesspsbt(b["psbt"], *CONSENT)
        n1.topupvault("^SHARE", 1)  # from node1's own coins, sent at once
        self.sync_all()
        assert_raises_rpc_error(-26, "a vault takes one at a time, as each is checked against its state at the next block (VL-2)",
                                n2.sendrawtransaction, n2.finalizepsbt(second["psbt"])["hex"])
        self.mine()
        n2.sendrawtransaction(n2.finalizepsbt(second["psbt"])["hex"])  # fine once the first is mined
        self.mine()
        assert_equal(n0.getvaultinfo("^SHARE")["fund"], fund + Decimal("3.5"))


if __name__ == '__main__':
    VaultAssetsP2AHTest().main()
