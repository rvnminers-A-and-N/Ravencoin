#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Partially signed transactions that spend token-controlled (P2AH) addresses whose tokens different wallets hold.
docs/proposals/psbt.md

Nodes: three holders with a token each. node 3 has none, it only passes on what it gets.
"""

from decimal import Decimal

from rpc_psbt import PSBT
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

NAMES = ["TOKENA!", "TOKENB!", "TOKENC!"]


class PSBTP2AHTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 4
        self.extra_args = [["-assetindex", "-txindex", "-fallbackfee=0.01"] for _ in range(4)]

    def mine(self, blocks=1):
        self.sync_all()
        self.nodes[0].generate(blocks)
        self.sync_all()

    def token(self, node, name):
        out = node.listmyassets(name, True)[name]["outpoints"][0]
        return {"txid": out["txid"], "vout": out["vout"]}

    def send(self, psbt):
        n3 = self.nodes[3]
        final = n3.finalizepsbt(psbt)
        assert_equal(final["complete"], True)
        assert_equal(n3.verifyassetauth(final["hex"])["valid"], True)
        txid = n3.sendrawtransaction(final["hex"])
        self.mine()
        return txid

    def build(self, address, outputs, roots, options=None):
        tx = self.nodes[0].createassetauthtx(address, outputs, dict(options or {}, roots=roots))
        psbt = self.nodes[3].converttopsbt(tx["hex"], True)
        psbt = self.nodes[3].utxoupdatepsbt(psbt)
        assert_equal(self.nodes[3].decodepsbt(psbt)["summary"]["token_controlled_inputs"][0]["authorised"], False)  # names not known yet
        return self.nodes[0].walletprocesspsbt(psbt, False, "ALL", True, False)["psbt"]

    def run_test(self):
        n0, n1, n2, n3 = self.nodes
        self.log.info("Activation, tokens and token-controlled addresses")
        n0.generate(1)
        self.sync_all()
        for _ in range(23):  # in pieces, for slow machines
            n0.generate(25)
        self.sync_all()
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["assets_v2"]["status"], "active")
        for name in ("TOKENA", "TOKENB", "TOKENC", "GOLD"):
            n0.issue(name, 1000)
        self.mine()
        addresses = {"TOKENB!": n1.getnewaddress(), "TOKENC!": n2.getnewaddress()}
        for name, address in addresses.items():
            n0.transfer(name, 1, address)
        for node in (n1, n2):
            n0.sendtoaddress(node.getnewaddress(), 100)
        two = n0.addassetauthaddress(2, NAMES)["address"]
        three = n0.addassetauthaddress(3, NAMES)["address"]
        for _ in range(4):
            n0.sendtoaddress(two, 50)
        n0.sendtoaddress(three, 70)
        n0.transfer("GOLD", 500, two)
        self.mine()
        roots = {"TOKENB!": self.token(n1, "TOKENB!")}
        dest = n2.getnewaddress()

        self.log.info("2 of 3: the holders of two tokens sign")
        psbt = self.build(two, {dest: 20}, roots)
        shown = n1.decodepsbt(psbt)
        controlled = shown["summary"]["token_controlled_inputs"]
        # Ravencoin keeps the old name of the field, deprecated, for one release; Evrmore never had it
        if "Ravencoin" in n1.getnetworkinfo()["subversion"]:
            assert_equal(shown["summary"]["vaults"], controlled)
        else:
            assert "vaults" not in shown["summary"]
        assert_equal(len(controlled), 1)
        spend = controlled[0]
        assert_equal((spend["address"], spend["spends"].split()[0], spend["authorised"]), (two, "50.00", True))
        assert_equal((spend["required"], spend["names"], sorted(spend["tokens"])), (2, NAMES, ["TOKENA!", "TOKENB!"]))
        assert any("spends from a token-controlled address, which has no signature" in w for w in shown["summary"]["warnings"])
        # The preimage of the change output is there for whoever has it
        filled = n0.walletprocesspsbt(psbt, False, "ALL", True, False)["psbt"]
        outputs = [PSBT(filled).maps[i] for i in range(len(shown["inputs"]), len(PSBT(filled).maps))]
        preimages = [v.hex() for records in outputs for k, v in records if k == b"\xfc\x06ASSETS\x00"]
        assert_equal(preimages, ["0203" + "".join("07" + name.encode().hex() for name in NAMES)])

        # No consent, no signature
        assert_raises_rpc_error(-8, "TOKENA! authorises this transaction to spend: 50.00", n0.walletprocesspsbt, psbt)
        assert_raises_rpc_error(-8, "TOKENB! authorises this transaction to spend: 50.00", n1.walletprocesspsbt, psbt)
        assert_raises_rpc_error(-8, two, n1.walletprocesspsbt, psbt)
        # Updating without signing is fine
        assert_equal(n1.walletprocesspsbt(psbt, False)["complete"], False)
        # Somebody who has nothing to sign needs none
        assert_equal(n3.walletprocesspsbt(psbt)["signed"], [])
        # Only ALL
        for sighash in ("NONE", "SINGLE", "SINGLE|ANYONECANPAY", "ALL|ANYONECANPAY"):
            assert_raises_rpc_error(-8, "require SIGHASH_ALL", n1.walletprocesspsbt, psbt, True, sighash, True, True, True)

        consent = (True, "ALL", True, False, True)
        one = n0.walletprocesspsbt(psbt, *consent)
        assert_equal(one["complete"], False)
        assert_equal(n3.finalizepsbt(one["psbt"])["complete"], False)
        both = n1.walletprocesspsbt(one["psbt"], *consent)
        assert_equal(both["complete"], True)
        # side by side, any order
        other = n1.walletprocesspsbt(psbt, *consent)
        assert_equal(n3.finalizepsbt(n3.combinepsbt([other["psbt"], one["psbt"]]))["hex"], n3.finalizepsbt(both["psbt"])["hex"])
        assert_equal(n3.analyzepsbt(both["psbt"])["rules"]["valid"], True)
        assert_equal(n3.analyzepsbt(both["psbt"])["next"], "finalizer")

        self.log.info("Altered, incomplete and misleading PSBTs")
        changed = PSBT(both["psbt"])
        tx = changed.get_tx()
        tx[-4] ^= 1  # lock time
        changed.set_tx(tx)
        assert_raises_rpc_error(-8, "altered after signing", n2.walletprocesspsbt, changed.text())
        assert_raises_rpc_error(-8, "altered after signing", n3.finalizepsbt, changed.text())
        # The input without its preimage: still refused, from a wallet that doesn't know the address
        tca_index = spend["input"]
        bare = PSBT(psbt)
        bare.maps[tca_index] = [r for r in bare.maps[tca_index] if r[0][:1] != b"\x0c"]
        assert_equal(n3.analyzepsbt(bare.text())["inputs"][tca_index]["missing"]["preimage"], n0.getassetauthinfo(two)["hash"])
        assert_raises_rpc_error(-8, "Signing for TOKENB!", n1.walletprocesspsbt, bare.text())
        # ... without its transaction
        bare.maps[tca_index] = []
        assert_raises_rpc_error(-8, "Signing for TOKENB!", n1.walletprocesspsbt, bare.text())
        # ... or with a claim that it is something else
        script = bytes.fromhex(n1.validateaddress(dest)["scriptPubKey"])
        bare.maps[tca_index] = [(b"\x01", (5000000000).to_bytes(8, "little") + bytes([len(script)]) + script)]
        assert_raises_rpc_error(-8, "claims an output", n1.walletprocesspsbt, bare.text())
        # A preimage that isn't the one
        wrong = PSBT(psbt)
        wrong.maps[tca_index] = [(k, v[:-1] + b"?" if k[:1] == b"\x0c" else v) for k, v in wrong.maps[tca_index]]
        assert_raises_rpc_error(-22, "does not have the hash", n1.walletprocesspsbt, wrong.text())
        wrong = PSBT(filled)
        wrong.maps[0 + len(shown["inputs"])].append((b"\xfc\x06ASSETS\x00", b"\x01\x01\x02A!"))
        assert_raises_rpc_error(-22, "P2AH preimage", n1.decodepsbt, wrong.text())

        # A signature of another type, made where the token-controlled input wasn't visible, doesn't get through
        hidden = PSBT(n3.utxoupdatepsbt(n3.createpsbt([self.token(n1, "TOKENB!")], [{n1.getnewaddress(): {"transfer": {"TOKENB!": 1}}}])))
        offer = n1.walletprocesspsbt(hidden.text(), True, "SINGLE|ANYONECANPAY", True, False)["psbt"]
        coin = [u for u in n0.listassetauthutxos(two) if u["amount"] == 50][0]
        stolen = n3.utxoupdatepsbt(n3.joinpsbts([offer, n3.createpsbt([{"txid": coin["txid"], "vout": coin["vout"]}], [{n3.getnewaddress(): 49}])]))
        view = n3.decodepsbt(stolen)
        assert_equal(view["signatures_valid"], False)
        assert "require SIGHASH_ALL" in view["signature_error"]
        assert_raises_rpc_error(-8, "require SIGHASH_ALL", n3.finalizepsbt, stolen)

        txid = self.send(both["psbt"])
        assert_equal(n2.getreceivedbyaddress(dest), 20)
        # Replayed
        assert any("spent or unknown" in w for w in n1.walletprocesspsbt(psbt, *consent)["warnings"])

        self.log.info("Assets of a token-controlled address, fee from the wallet of a holder")
        roots = {"TOKENB!": self.token(n1, "TOKENB!")}
        for value in ("address", "vault"):  # "vault" is the old name, still accepted
            assert "hex" in n0.createassetauthtx(two, {dest: 1}, {"roots": roots, "fee_from": value})
        assert_raises_rpc_error(-8, 'fee_from must be "address" or "wallet"', n0.createassetauthtx, two, {dest: 1}, {"roots": roots, "fee_from": "miner"})
        assert 'fee_from": "address|wallet"' in n0.help("createassetauthtx")
        psbt = self.build(two, {dest: {"transfer": {"GOLD": 40}}}, roots, {"fee_from": "wallet"})
        shown = n1.decodepsbt(psbt)["summary"]
        assert_equal({t["address"]: t["amount"] for a in shown["assets"] if a["name"] == "GOLD" for t in a["to"]}, {dest: 40, two: 460})
        assert_raises_rpc_error(-8, "500.00 GOLD", n1.walletprocesspsbt, psbt)
        self.send(n3.combinepsbt([n.walletprocesspsbt(psbt, *consent)["psbt"] for n in (n1, n0)]))
        assert_equal(n2.listmyassets("GOLD")["GOLD"], 40)

        self.log.info("3 of 3: all holders, in two orders")
        roots = {"TOKENB!": self.token(n1, "TOKENB!"), "TOKENC!": self.token(n2, "TOKENC!")}
        psbt = self.build(three, {dest: 30}, roots)
        parts = {n: n.walletprocesspsbt(psbt, *consent)["psbt"] for n in (n0, n1, n2)}
        for pair in ((n0, n1), (n1, n2), (n0, n2)):
            assert_equal(n3.finalizepsbt(n3.combinepsbt([parts[n] for n in pair]))["complete"], False)
        a = n3.combinepsbt([parts[n2], parts[n0], parts[n1]])
        b = n0.walletprocesspsbt(n1.walletprocesspsbt(n2.walletprocesspsbt(psbt, *consent)["psbt"], *consent)["psbt"], *consent)["psbt"]
        assert_equal(n3.finalizepsbt(a)["hex"], n3.finalizepsbt(b)["hex"])
        self.send(a)

        self.log.info("Too few tokens: shown, and refused by the rules")
        psbt = n3.utxoupdatepsbt(n3.createpsbt([self.token(n1, "TOKENB!"), {"txid": txid, "vout": self.tca_out(txid, two)}],
                                               [{n1.getnewaddress(): {"transfer": {"TOKENB!": 1}}}, {dest: 1}]))
        psbt = n0.walletprocesspsbt(psbt, False, "ALL", True, False)["psbt"]
        assert_equal(n3.decodepsbt(psbt)["summary"]["token_controlled_inputs"][0]["authorised"], False)
        rules = n3.analyzepsbt(psbt)["rules"]
        assert_equal((rules["valid"], rules["reject-reason"]), (False, "bad-txns-assetauth-insufficient-owner-movement"))

        self.log.info("Funding leaves token-controlled addresses alone")
        assert_raises_rpc_error(-4, "createassetauthtx", n0.walletcreatefundedpsbt, [{"txid": txid, "vout": self.tca_out(txid, two)}], {dest: 1})
        balance = n0.getbalance()
        assert_raises_rpc_error(-4, "Insufficient funds", n0.walletcreatefundedpsbt, [], {dest: balance + 50}, 0, {"includeWatching": True})
        deposit = n0.walletcreatefundedpsbt([], {two: 5})
        assert_equal([o["address"] for o in n0.decodepsbt(deposit["psbt"])["summary"]["outputs"] if o["amount"] == 5], [two])
        # A token-controlled address that names an asset nobody has issued
        nowhere = n0.addassetauthaddress(1, ["NOBODY!"])["address"]
        assert_raises_rpc_error(-4, "has not been issued", n0.walletcreatefundedpsbt, [], {nowhere: 5})
        # A token that no token-controlled input of the transaction names needs no consent
        moved = n0.walletcreatefundedpsbt([], [{n0.getnewaddress(): {"transfer": {"TOKENA!": 1}}}])
        assert_equal(n0.walletprocesspsbt(moved["psbt"])["complete"], True)
        # With assets_v2 active an asset output on a script address (and a token-controlled one) is an asset in the summary too
        multi = n0.addmultisigaddress(1, [n0.getnewaddress()])
        for address in (multi, two):
            summary = n0.decodepsbt(n0.createpsbt([], [{address: {"transfer": {"GOLD": 1}}}]))["summary"]
            assert_equal([(o["type"], o["asset"]) for o in summary["outputs"]], [("transfer", "GOLD")])
            assert_equal([a["name"] for a in summary["assets"]], ["GOLD"])

    def tca_out(self, txid, address):
        for out in self.nodes[0].getrawtransaction(txid, 1)["vout"]:
            if address in out["scriptPubKey"].get("addresses", []) and out["value"] > 0:
                return out["n"]
        raise AssertionError("no output to the token-controlled address")


if __name__ == "__main__":
    PSBTP2AHTest().main()
