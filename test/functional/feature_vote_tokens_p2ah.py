#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Vote tokens held by a token-controlled address (P2AH): claimvotetokens and castvotetoken with from_address, signed in
turn through PSBT (doc/vote-tokens.md section 14, impact matrix G5).

Nodes:
  node0  holds KEYA!; makes the PSBTs
  node1  holds KEYB!; signs second
  node2  holds nothing; finalizes and sends
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

NAMES = ["KEYA!", "KEYB!"]
CONSENT = (True, "ALL", True, True, True)  # sign, ALL, bip32derivs, finalize, allow_assetauth


class VoteTokensP2AHTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [["-assetindex", "-txindex", "-fallbackfee=0.0001"] for _ in range(3)]

    def mine(self, n=1):
        self.sync_all()
        while n > 0:
            self.nodes[0].generate(min(n, 50))
            n -= 50
        self.sync_all()

    def root(self, node, name):
        out = node.listmyassets(name, True)[name]["outpoints"][0]
        return {name: {"txid": out["txid"], "vout": out["vout"]}}

    def balance(self, address, name):
        return Decimal(self.nodes[2].listassetbalancesbyaddress(address).get(name, 0))

    def cosign(self, result):
        """node1 signs what node0 started, node2 finalizes and sends"""
        n1, n2 = self.nodes[1:3]
        assert_equal(result["complete"], False)
        assert "txid" not in result
        assert_equal(sorted(result["required_tokens"]), NAMES)
        signed = n1.walletprocesspsbt(result["psbt"], *CONSENT)
        assert_equal(signed["complete"], True)
        final = n2.finalizepsbt(signed["psbt"])
        assert_equal(final["complete"], True)
        txid = n2.sendrawtransaction(final["hex"])
        self.mine()
        return txid

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.log.info("assets_v2 and vote_tokens active; a 2-of-2 token-controlled address holds ACME")
        self.mine(600)
        forks = n0.getblockchaininfo()["bip9_softforks"]
        assert_equal((forks["assets_v2"]["status"], forks["vote_tokens"]["status"]), ("active", "active"))
        for name in ("KEYA", "KEYB", "ACME"):
            n0.issue(name, 1000)
        self.mine()
        n0.transfer("KEYB!", 1, n1.getnewaddress())
        n0.sendtoaddress(n1.getnewaddress(), 10)
        two = n0.addassetauthaddress(2, NAMES)["address"]
        assert_equal(n1.addassetauthaddress(2, NAMES)["address"], two)
        n0.transfer("ACME", 60, two)
        n0.sendtoaddress(two, 20)
        self.mine()
        n0.issuevotetoken("ACME", "BOARD", 2)
        self.mine()
        vote = "ACME^BOARD"

        self.log.info("Refusals")
        roots = self.root(n1, "KEYB!")
        assert_raises_rpc_error(-8, "These options need from_address", n0.claimvotetokens, vote, None, None, None, {"roots": roots})
        assert_raises_rpc_error(-8, "Unknown option", n0.claimvotetokens, vote, None, None, None, {"from_address": two, "colour": 1})
        assert_raises_rpc_error(-5, "not a token-controlled address", n0.claimvotetokens, vote, None, None, None,
                                {"from_address": n0.getnewaddress()})
        assert_raises_rpc_error(-8, "addresses and from_address", n0.claimvotetokens, vote, None, None, [two], {"from_address": two})
        assert_raises_rpc_error(-6, "can claim 60", n0.claimvotetokens, vote, two, 61, None, {"from_address": two, "roots": roots})
        # Without node1's token the wallet can't authorise it
        assert_raises_rpc_error(-4, "Need 2 of [KEYA!, KEYB!]", n0.claimvotetokens, vote, two, None, None, {"from_address": two})
        # The wallet's own claim leaves the address alone
        assert_raises_rpc_error(-6, "is a token-controlled address: claim for it with the option from_address", n0.claimvotetokens, vote, None, None, [two])

        self.log.info("Claim by the address, to the address, signed by both holders")
        result = n0.claimvotetokens(vote, two, None, None, {"from_address": two, "roots": roots})
        assert_equal(result["minted"], 60)
        self.cosign(result)
        assert_equal(self.balance(two, vote), 60)
        assert_equal(self.balance(two, "ACME"), 60)  # the snapshot coin went back
        rights = n0.getvotetokenrights(vote, two)
        assert_equal((rights["credited"], rights["claimed"]), (60, 60))
        assert_raises_rpc_error(-6, "Nothing to claim", n0.claimvotetokens, vote, two, None, None,
                                {"from_address": two, "roots": self.root(n1, "KEYB!")})

        # The wallet's own cast leaves the address's tokens alone
        assert_raises_rpc_error(-6, "The wallet holds none of this vote token", n0.castvotetoken, vote, 0, None, False)
        self.log.info("Cast by the address: part, then the rest")
        result = n0.castvotetoken(vote, 1, 25, None, {"from_address": two, "roots": self.root(n1, "KEYB!")})
        assert_equal((result["cast"], result["minted"]), (25, 0))
        self.cosign(result)
        result = n0.castvotetoken(vote, 0, None, None, {"from_address": two, "roots": self.root(n1, "KEYB!")})
        assert_equal(result["cast"], 35)
        self.cosign(result)
        tally = [o["votes"] for o in n0.getvotetokentally(vote)["options"]]
        assert_equal(tally, [35, 25])
        # The eligible supply counts every holder that has rights: the wallet's key address (940) and the
        # token-controlled address (60). Voting's snapshot counts a token-controlled holder from payload version 2 on
        # (assets voting v2); a node without it has no version argument and counts the key holders only.
        eligible = n0.getvotetokentally(vote, True)["eligible_supply"]
        if "version" in n0.help("getvotesnapshot"):
            assert_equal(eligible, 1000)
        else:
            self.log.info("Without payload version 2 the snapshot counts the key holders only: %s" % eligible)
        assert_equal(self.balance(two, vote), 0)
        assert_raises_rpc_error(-6, "holds none of this vote token", n0.castvotetoken, vote, 0, None, False,
                                {"from_address": two, "roots": self.root(n1, "KEYB!")})

        self.log.info("A 1-of-1 address of one wallet: claim and cast in one transaction, sent at once")
        one = n0.addassetauthaddress(1, ["KEYA!"])["address"]
        n0.transfer("ACME", 40, one)
        n0.sendtoaddress(one, 5)
        self.mine()
        n0.issuevotetoken("ACME", "AUDIT", 2)
        self.mine()
        result = n0.castvotetoken("ACME^AUDIT", 1, None, None, {"from_address": one})
        assert_equal(result["complete"], True)
        assert_equal(result["minted"], 40)
        assert "txid" in result
        self.mine()
        assert_equal([o["votes"] for o in n0.getvotetokentally("ACME^AUDIT")["options"]], [0, 40])
        assert_equal(self.balance(one, "ACME"), 40)

        self.log.info("Uniques at the address, the address named without from_address: the answer points to from_address")
        n0.issue("ART", 1)
        self.mine()
        n0.issueunique("ART", ["A", "B", "C"])
        self.mine()
        n0.transfer("ART#A", 1, one)
        n0.transfer("ART#B", 1, one)
        self.mine()
        n0.issuevotetoken("ART#", "CUR", 2)
        self.mine()
        assert_equal(n0.getvotetokenrights("ART^CUR", one)["claimable"], 2)
        assert_raises_rpc_error(-6, "is a token-controlled address: claim for it with the option from_address",
                                n0.claimvotetokens, "ART^CUR", None, None, [one])
        assert_equal(n0.claimvotetokens("ART^CUR")["minted"], 1)  # the wallet's own unique only
        # Again with the wallet's claim still in the mempool (the order of the integration join)
        assert_raises_rpc_error(-6, "is a token-controlled address: claim for it with the option from_address",
                                n0.claimvotetokens, "ART^CUR", None, None, [one])
        self.mine()
        assert_raises_rpc_error(-6, "is a token-controlled address: claim for it with the option from_address",
                                n0.claimvotetokens, "ART^CUR", None, None, [one])
        assert_equal(n0.claimvotetokens("ART^CUR", None, None, None, {"from_address": one})["minted"], 2)


if __name__ == '__main__':
    VoteTokensP2AHTest().main()
