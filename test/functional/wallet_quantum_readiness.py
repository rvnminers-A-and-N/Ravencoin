#!/usr/bin/env python3
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Wallet behaviour that keeps public keys off chain (docs/proposals/quantum-readiness.md).

- generate pays the coinbase to a key hash, not to a bare public key
- -avoidpartialspends (default on): spending one coin of an address spends all of them
- -avoidpartialspends=0: the coin left behind is reported as exposed
  (listunspent, validateaddress, getwalletinfo, listexposedaddresses), including assets
- -avoidpartialspends also sweeps asset coins on a spent address (never owner tokens, qualifiers or restricted
  assets), and the coins of an address spent
  only for an asset
- signmessage marks its key as exposed, and the wallet remembers that across a restart
- importexposedhashes / dumpexposedhashes: hashes exposed on the sister chain (array, file, addresses)
"""

import os

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_greater_than, assert_raises_rpc_error, Decimal, connect_nodes_bi


class WalletQuantumReadinessTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        # the framework turns the sweep off by default; nodes 0 and 2 run with the release default (on)
        self.extra_args = [["-avoidpartialspends=1", "-assetindex"], ["-avoidpartialspends=0", "-assetindex"], ["-avoidpartialspends=1", "-assetindex"]]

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

        self.test_asset_sweep()
        self.test_signmessage()
        self.test_exposed_hashes()

    def hash160_of(self, node, address):
        spk = node.validateaddress(address)["scriptPubKey"]
        assert spk.startswith("76a914") and spk.endswith("88ac")
        return spk[6:46]

    def lock_all_but(self, node, address):
        others = [{"txid": u["txid"], "vout": u["vout"]} for u in node.listunspent(0) if u.get("address") != address]
        node.lockunspent(False, others)
        return others

    def test_asset_sweep(self):
        n0, n1, n2 = self.nodes
        for node, label in ((n0, "default"), (n1, "-avoidpartialspends=0")):
            self.log.info("Asset coins on a spent address are swept along (%s)" % label)
            name = "QSWEEP" + ("A" if label == "default" else "B")
            addr = node.getnewaddress()
            node.issue(name, 100, addr)  # the owner token NAME! goes to addr too
            if label == "default":
                node.issuequalifierasset("#" + name, 1, addr)
            n0.sendtoaddress(addr, 10)
            self.sync_all()  # the issue may come from another node: into n0's mempool before n0 mines
            n0.generate(1)
            self.sync_all()
            assert_equal(node.listassetbalancesbyaddress(addr)[name], Decimal("100"))
            others = self.lock_all_but(node, addr)
            node.sendtoaddress(n2.getnewaddress(), 1)
            node.lockunspent(True, others)
            n0.generate(1)
            self.sync_all()
            left = node.listassetbalancesbyaddress(addr)
            assert_equal(node.listmyassets(name)[name], Decimal("100"))
            if label == "default":
                # the coin and the asset are swept; the owner token and the qualifier are never moved by it
                assert name not in left, left
                assert_equal(left, {name + "!": Decimal("1"), "#" + name: Decimal("1")})
                assert_equal(self.utxos_at(node, addr), [])
            else:
                assert_equal(left[name], Decimal("100"))

        self.log.info("Spending an asset from an address also sweeps that address's coins")
        addr = n0.getnewaddress()
        n0.transfer("QSWEEPA", 100, addr)
        n0.generate(1)
        n0.sendtoaddress(addr, 5)
        n0.generate(1)
        self.sync_all()
        assert_equal(len(self.utxos_at(n0, addr)), 1)
        n0.transfer("QSWEEPA", 10, n2.getnewaddress())
        n0.generate(1)
        self.sync_all()
        assert_equal(self.utxos_at(n0, addr), [])
        assert "QSWEEPA" not in n0.listassetbalancesbyaddress(addr)
        assert_equal(n0.listmyassets("QSWEEPA")["QSWEEPA"], Decimal("90"))
        assert_equal(n2.listmyassets("QSWEEPA")["QSWEEPA"], Decimal("10"))

    def test_signmessage(self):
        n0 = self.nodes[0]
        self.log.info("signmessage marks the key as exposed, also after a restart")
        addr = n0.getnewaddress()
        assert_equal(n0.validateaddress(addr)["pubkey_exposed"], False)
        sig = n0.signmessage(addr, "quantum")
        assert n0.verifymessage(addr, sig, "quantum")
        assert_equal(n0.validateaddress(addr)["pubkey_exposed"], True)
        assert addr in [e["address"] for e in n0.listexposedaddresses(True)]
        self.restart_node(0, ["-avoidpartialspends=1", "-assetindex"])
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 0, 2)
        assert_equal(n0.validateaddress(addr)["pubkey_exposed"], True)
        assert self.hash160_of(n0, addr) in n0.dumpexposedhashes()
        self.signed_addr = addr

    def test_exposed_hashes(self):
        n0, n1, n2 = self.nodes
        self.log.info("importexposedhashes: hashes exposed on the sister chain")
        addr1 = n1.getnewaddress()
        addr2 = n1.getnewaddress()
        addr3 = n1.getnewaddress()
        n0.sendtoaddress(addr1, 3)
        n0.generate(1)
        self.sync_all()
        h1 = self.hash160_of(n1, addr1)
        foreign = "00" * 20  # not in this wallet
        assert_equal(n1.validateaddress(addr1)["pubkey_exposed"], False)
        res = n1.importexposedhashes([h1, foreign])
        assert_equal(res["imported"], 2)
        assert_equal(res["known"], 0)
        assert_equal(res["matching"], 1)
        assert_equal(n1.validateaddress(addr1)["pubkey_exposed"], True)
        u = [u for u in n1.listunspent() if u["address"] == addr1]
        assert_equal(u[0]["pubkey_exposed"], True)
        exposed = {e["address"]: e for e in n1.listexposedaddresses()}
        assert_equal(exposed[addr1]["amount"], Decimal("3"))
        assert_equal(exposed[addr1]["exposed_by"], ["sister_chain"])
        assert_equal(exposed[addr1]["received"], 1)

        self.log.info("importexposedhashes from a file: hex, addresses of either chain, comments")
        path = os.path.join(self.options.tmpdir, "exposed.txt")
        with open(path, "w") as f:
            f.write("# from the sister chain\n%s\n\n%s\n %s \n" % (h1, addr2, self.hash160_of(n1, addr3)))
        res = n1.importexposedhashes(path)
        assert_equal(res["imported"], 2)
        assert_equal(res["known"], 1)
        assert_equal(res["matching"], 3)
        assert_equal(n1.validateaddress(addr2)["pubkey_exposed"], True)
        assert_equal(n1.validateaddress(addr3)["pubkey_exposed"], True)
        res = n1.importexposedhashes('["%s"]' % foreign)
        assert_equal(res["known"], 1)
        assert_raises_rpc_error(-8, "Not a hash160 or an address", n1.importexposedhashes, ["xyz"])
        assert_raises_rpc_error(-8, "Cannot open file", n1.importexposedhashes, path + ".missing")

        self.log.info("Imported hashes survive a restart; dumpexposedhashes does not repeat them")
        self.restart_node(1, ["-avoidpartialspends=0", "-assetindex"])
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 1, 2)
        assert_equal(n1.validateaddress(addr2)["pubkey_exposed"], True)
        dumped = n1.dumpexposedhashes()
        assert h1 not in dumped
        assert self.hash160_of(n1, self.exposed_addr) in dumped
        assert_equal(dumped, sorted(dumped))

        self.log.info("dumpexposedhashes to a file, then import on another wallet")
        out = os.path.join(self.options.tmpdir, "dumped.txt")
        assert_equal(n0.dumpexposedhashes(out), n0.dumpexposedhashes())
        assert_raises_rpc_error(-8, "already exists", n0.dumpexposedhashes, out)
        res = n2.importexposedhashes(out)
        assert_equal(res["imported"], len(n0.dumpexposedhashes()))
        assert_equal(res["matching"], 0)

        self.test_move_exposed()

    def test_move_exposed(self):
        n0, n1 = self.nodes[0], self.nodes[1]
        self.log.info("moveexposed: dry run gives the exact size and fee, then moves all exposed coin to one new address")
        exposed = n1.listexposedaddresses()
        total = sum(e["amount"] for e in exposed)
        assert_greater_than(total, 0)
        by = {e["address"]: e["exposed_by"] for e in exposed}
        assert_equal(by[self.exposed_addr], ["on_chain"])
        dry = n1.moveexposed()
        assert_equal(dry["dryrun"], True)
        assert_equal(dry["amount"], total)
        assert_greater_than(dry["asset_utxos"], 0)  # QREADY and the others stay: assets go with transfer
        assert "txid" not in dry
        assert_greater_than(dry["fee"], 0)
        assert_greater_than(dry["size"], 0)
        res = n1.moveexposed(False)
        assert_equal(res["amount"], dry["amount"])
        assert_equal(res["utxos"], dry["utxos"])
        tx = n1.decoderawtransaction(n1.gettransaction(res["txid"])["hex"])
        assert_equal(len(tx["vout"]), 1)
        assert_equal(tx["vout"][0]["scriptPubKey"]["addresses"], [res["to"]])
        assert_equal(tx["vout"][0]["value"], total - res["fee"])
        assert_equal(n1.validateaddress(res["to"])["pubkey_exposed"], False)
        # the dry run's size came from dummy signatures; real ones are at most a few bytes shorter
        assert abs(tx["size"] - dry["size"]) <= 2 * dry["utxos"]
        self.sync_all()
        n0.generate(1)
        self.sync_all()
        # only coinbase outputs that matured with the new block may be left (generate mines to one address)
        for e in n1.listexposedaddresses():
            for u in self.utxos_at(n1, e["address"]):
                if u["amount"] > 0:
                    assert n1.gettransaction(u["txid"]).get("generated"), (e, u)
        after = n1.moveexposed()
        assert_equal(after["asset_utxos"], dry["asset_utxos"])
        assert "QREADY" in {k for e in n1.listexposedaddresses() for k in e["assets"]}

        self.log.info("received counts reuse: a second payment to one address")
        addr = n1.getnewaddress()
        n0.sendtoaddress(addr, 1)
        n0.sendtoaddress(addr, 1)
        n0.generate(1)
        self.sync_all()
        n1.signmessage(addr, "reuse")
        exposed = {e["address"]: e for e in n1.listexposedaddresses()}
        assert_equal(exposed[addr]["received"], 2)
        assert_equal(exposed[addr]["exposed_by"], ["signed_message"])


if __name__ == '__main__':
    WalletQuantumReadinessTest().main()
