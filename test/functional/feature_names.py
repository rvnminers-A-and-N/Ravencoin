#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Names, phase 1 (no fork): register, resolve, records, send to a name, transfer, reorganisation, confusables.

node0: wallet only (resolves the names it holds without indexes)
node1: -assetindex -addressindex (resolves every name and its record)
node2: -assetindex only (resolves every name to its holder; records need -addressindex)
Runs on today's asset rules: assets_v2 is not activated here.
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, assert_greater_than, Decimal

SUFFIX = ".RVN"


class NamesTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [[], ["-assetindex", "-addressindex"], ["-assetindex"]]

    def activate_assets(self):
        n0 = self.nodes[0]
        n0.generate(1)
        self.sync_all()
        n0.generate(431)
        self.sync_all()
        forks = n0.getblockchaininfo().get('bip9_softforks', {})
        if 'assets' in forks:   # Evrmore has assets from the start
            assert_equal("active", forks['assets']['status'])
        self.nodes[1].generate(101)
        self.sync_all()

    def mine(self, node=None, n=1):
        (node or self.nodes[0]).generate(n)
        self.sync_all()

    def run_test(self):
        n0, n1, n2 = self.nodes
        self.activate_assets()
        alice = "ALICE" + SUFFIX

        self.log.info("Register a name")
        holder0 = n0.getnewaddress()
        txid = n0.registername("alice" + SUFFIX.lower(), holder0)
        assert_equal(len(txid), 64)
        self.mine()
        assert_raises_rpc_error(-8, "already registered", n0.registername, alice)
        data = n0.getassetdata(alice)
        assert_equal(data['amount'], 1)
        assert_equal(data['units'], 0)
        assert_equal(data['reissuable'], 0)

        self.log.info("Resolve: the holder of the owner token")
        r0 = n0.resolvename(alice.lower())
        assert_equal(r0['name'], alice)
        assert_equal(r0['owner_token'], alice + "!")
        assert_equal(r0['address'], holder0)
        assert_equal(r0['holder'], holder0)
        assert_equal(r0['source'], "owner")
        assert_equal(r0['holder_is_mine'], True)
        assert_equal(r0['record_status'], "none")
        assert_equal(r0['confusable_with'], [])
        r1 = n1.resolvename(alice)
        assert_equal(r1['address'], holder0)
        assert_equal(r1['holder_is_mine'], False)
        assert_equal(r1['record_status'], "none")
        assert_equal(r1['owner_outpoint'], r0['owner_outpoint'])
        assert any("moved 1 block" in w for w in r1['warnings']), r1['warnings']
        r2 = n2.resolvename(alice)
        assert_equal(r2['address'], holder0)
        assert_equal(r2['record_status'], "unknown_needs_addressindex")

        self.log.info("Missing names and text that is no name")
        assert_raises_rpc_error(-5, "Name not registered: NOBODY" + SUFFIX, n1.resolvename, "nobody" + SUFFIX)
        assert_raises_rpc_error(-5, "Not a name", n1.resolvename, "ALICE")
        assert_raises_rpc_error(-5, "Not a name", n1.resolvename, "PAY.ALICE" + SUFFIX)
        assert_raises_rpc_error(-5, "looks like " + alice, n1.resolvename, "АLICE" + SUFFIX)
        # node0 has no asset index: names it doesn't hold can't be resolved there
        n1_only = "NOINDEX" + SUFFIX
        n1.registername(n1_only)
        self.mine(n1)
        assert_raises_rpc_error(-1, "-assetindex", n0.resolvename, n1_only)
        assert_equal(n2.resolvename(n1_only)['holder_is_mine'], False)

        self.log.info("Confusable names")
        n1.registername("AL1CE" + SUFFIX)
        self.mine(n1)
        r = n1.resolvename(alice)
        assert_equal(r['confusable_with'], ["AL1CE" + SUFFIX])
        assert any("look alike" in w for w in r['warnings'])
        assert_equal(n1.resolvename("al1ce" + SUFFIX)['confusable_with'], [alice])
        assert_raises_rpc_error(-5, "look alike: AL1CE" + SUFFIX + ", " + alice, n1.resolvename, "ALlCE" + SUFFIX)

        self.log.info("Set a record: owner token sent to the same address with an OP_RETURN")
        target = n0.getnewaddress()
        record = {"address": target, "xaddr": {"BTC": "bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq"}}
        enc = n0.encodenamerecord(record)
        assert_greater_than(81, enc['bytes'])
        assert_equal(n0.decodenamerecord(enc['script']), record)
        txid = n0.setnamerecord(alice, record)
        tx = n0.decoderawtransaction(n0.gettransaction(txid)['hex'])
        assert any(o['scriptPubKey']['hex'] == enc['script'] for o in tx['vout'])
        self.mine()
        for node in (n0, n1):
            r = node.resolvename(alice)
            assert_equal(r['address'], target)
            assert_equal(r['holder'], holder0)
            assert_equal(r['source'], "record")
            assert_equal(r['record_status'], "valid")
            assert_equal(r['record'], record)
        g = n1.getnamerecord(alice)
        assert_equal(g['record_txid'], txid)
        assert_equal(g['record'], record)
        # Without -addressindex the record can't be read: the holder is returned, with a warning
        r = n2.resolvename(alice)
        assert_equal(r['address'], holder0)
        assert_equal(r['record_status'], "unknown_needs_addressindex")
        assert_raises_rpc_error(-8, "at most", n0.encodenamerecord, {"xaddr": {"BTC": "b" * 40, "SIS": "s" * 40}})
        assert_raises_rpc_error(-8, "Unknown record key", n0.encodenamerecord, {"addr": target})
        assert_raises_rpc_error(-4, "doesn't hold " + n1_only + "!", n0.setnamerecord, n1_only, {})

        self.log.info("Send to a name: refused until the resolved address is confirmed")
        assert_raises_rpc_error(-5, "resolves to " + target, n1.sendtoaddress, alice, 1)
        assert_raises_rpc_error(-5, "not to the expected address " + holder0, n1.sendtoaddress, alice, 1, "", "", False, None, None, holder0)
        txid = n1.sendtoaddress(alice.lower(), 1, "", "", False, None, None, target)
        assert_equal(n1.gettransaction(txid)['to'], alice)
        self.mine(n1)
        assert_equal(n0.getreceivedbyaddress(target), Decimal("1"))
        # Asset transfer to a name
        n1.issue("TOKEN", 100)
        self.mine(n1)
        assert_raises_rpc_error(-5, "expected_address", n1.transfer, "TOKEN", 5, alice)
        n1.transfer("TOKEN", 5, alice, "", 0, "", "", target)
        self.mine(n1)
        assert_equal(n1.listassetbalancesbyaddress(target)["TOKEN"], 5)
        # sendtoaddress still takes conf_target and estimate_mode in their places
        n1.sendtoaddress(n0.getnewaddress(), 1, "", "", False, 6, "CONSERVATIVE")

        self.log.info("A sale: the record of the seller stops counting")
        buyer = n1.getnewaddress()
        n0.transfer(alice + "!", 1, buyer)
        self.mine()
        for node in (n1, n2):
            r = node.resolvename(alice)
            assert_equal(r['address'], buyer)
            assert_equal(r['holder'], buyer)
            assert_equal(r['source'], "owner")
        assert_equal(n1.resolvename(alice)['holder_is_mine'], True)
        assert_equal(n1.resolvename(alice)['record_status'], "none")
        assert alice in [x['name'] for x in n1.listnames()]
        assert alice not in [x['name'] for x in n0.listnames()]
        # The seller's wallet knows the sale: its output to the buyer is the owner token now, read without an index
        r = n0.resolvename(alice)
        assert_equal(r['holder'], buyer)
        assert_equal(r['holder_is_mine'], False)

        self.log.info("A seller's record that rides along with the sale is ignored")
        n1.registername("SOLD" + SUFFIX)
        self.mine(n1)
        sold = "SOLD" + SUFFIX
        out = n1.listmyassets(sold + "!", True)[sold + "!"]['outpoints'][0]
        coin = [u for u in n1.listunspent() if u['amount'] > 2][0]
        other = n0.getnewaddress()
        rec = n1.encodenamerecord({"address": n1.getnewaddress()})['script']
        raw = n1.createrawtransaction(
            [{"txid": out['txid'], "vout": out['vout']}, {"txid": coin['txid'], "vout": coin['vout']}],
            {other: {"transfer": {sold + "!": 1}}, n1.getnewaddress(): coin['amount'] - Decimal("0.01"), "data": rec[4:]})
        signed = n1.signrawtransaction(raw)
        assert_equal(signed['complete'], True)
        n1.sendrawtransaction(signed['hex'])
        self.mine(n1)
        r = n1.resolvename(sold)
        assert_equal(r['address'], other)
        assert_equal(r['record_status'], "ignored_not_set_by_holder")
        assert any("from another address" in w for w in r['warnings'])
        assert_equal(n0.resolvename(sold)['address'], other)

        self.log.info("Reorganisation: undoing the sale brings the old holder and its record back")
        blk = n1.getbestblockhash()
        bob = "BOB" + SUFFIX
        n0.registername(bob)
        self.mine()
        bob_target = n0.getnewaddress()
        n0.setnamerecord(bob, {"address": bob_target})
        self.mine()
        assert_equal(n1.resolvename(bob)['address'], bob_target)
        bob_buyer = n1.getnewaddress()
        n0.transfer(bob + "!", 1, bob_buyer)
        self.mine()
        sale_block = n1.getbestblockhash()
        assert_equal(n1.resolvename(bob)['address'], bob_buyer)
        for node in self.nodes:
            node.invalidateblock(sale_block)
        r = n1.resolvename(bob)
        assert_equal(r['address'], bob_target)
        assert_equal(r['source'], "record")
        assert_equal(r['pending_move'], True)
        assert any("unconfirmed transaction moves" in w for w in r['warnings'])
        assert_equal(n2.resolvename(bob)['address'], r['holder'])   # no -addressindex: the record can't be read, the holder
        # The seller's wallet, without -assetindex, sees its owner token spent by the unconfirmed sale: it still resolves
        r0 = n0.resolvename(bob)
        assert_equal(r0['holder'], r['holder'])
        assert_equal(r0['address'], bob_target)
        assert_equal(r0['pending_move'], True)
        for node in self.nodes:
            node.reconsiderblock(sale_block)
        self.sync_all()
        assert_equal(n1.resolvename(bob)['address'], bob_buyer)
        assert_equal(n2.resolvename(bob)['address'], bob_buyer)
        assert blk != sale_block

        self.log.info("Sub-names: need the parent's owner token")
        assert_raises_rpc_error(None, None, n0.registername, alice + "/PAY")
        parent_target = n1.getnewaddress()
        n1.setnamerecord(alice, {"address": parent_target, "xaddr": {"BTC": "bc1qparent"}})
        self.mine(n1)
        assert_equal(n1.resolvename(alice)['address'], parent_target)
        n1.registername(alice + "/pay")
        self.mine(n1)
        r = n2.resolvename(alice + "/PAY")
        assert_equal(r['name'], alice + "/PAY")
        assert_equal(r['owner_token'], alice + "/PAY!")
        assert_equal(n1.resolvename(alice + "/PAY")['holder_is_mine'], True)
        # The parent's owner token came back to the same address with the parent's record in the same transaction
        r = n1.resolvename(alice)
        assert_equal(r['holder'], buyer)
        assert_equal(r['record_status'], "valid")
        assert_equal(r['address'], parent_target)
        assert_equal(r['record'], {"address": parent_target, "xaddr": {"BTC": "bc1qparent"}})
        assert_equal(n2.resolvename(alice)['holder'], buyer)   # -assetindex only: the holder, the record unread
        assert_equal(n1.resolvename(alice + "/PAY")['source'], "owner")
        names1 = sorted(x['name'] for x in n1.listnames())
        assert_equal(names1, sorted([alice, alice + "/PAY", "AL1CE" + SUFFIX, bob, n1_only]))

        self.log.info("A name held by a 2-of-2 P2SH address: the record is signed by both holders")
        pub0 = n0.validateaddress(n0.getnewaddress())['pubkey']
        pub1 = n1.validateaddress(n1.getnewaddress())['pubkey']
        ms = n1.createmultisig(2, [pub0, pub1])
        for node in (n0, n1):
            node.addmultisigaddress(2, [pub0, pub1])
        multi = "MULTI" + SUFFIX
        n1.registername(multi, ms['address'])
        self.mine(n1)
        assert_equal(n1.resolvename(multi)['holder'], ms['address'])
        assert_raises_rpc_error(-4, "doesn't hold", n1.setnamerecord, multi, {"xaddr": {"BTC": "bc1qmulti"}})
        multi_target = n1.getnewaddress()
        assert_raises_rpc_error(-8, "is at", n1.setnamerecord, multi, {"address": multi_target}, {"from_address": n1.getnewaddress()})
        assert_raises_rpc_error(-8, "Unknown option", n1.setnamerecord, multi, {}, {"from": ms['address']})
        out = n1.setnamerecord(multi, {"address": multi_target}, {"from_address": ms['address']})
        assert_equal(out['complete'], False)
        prevtxs = [dict(p, redeemScript=ms['redeemScript']) for p in out['prevtxs']]
        part = n1.signrawtransaction(out['hex'], prevtxs)
        assert_equal(part['complete'], False)
        full = n0.signrawtransaction(part['hex'], prevtxs)
        assert_equal(full['complete'], True)
        n0.sendrawtransaction(full['hex'])
        self.mine()
        r = n1.resolvename(multi)
        assert_equal(r['record_status'], "valid")
        assert_equal(r['address'], multi_target)
        assert_equal(r['holder'], ms['address'])

        self.log.info("Clearing a record")
        n1.setnamerecord(alice, {"xaddr": {"SIS": "sis1example"}})
        self.mine(n1)
        r = n1.resolvename(alice)
        assert_equal(r['record'], {"xaddr": {"SIS": "sis1example"}})
        assert_equal(r['address'], buyer)       # no address entry: the holder
        n1.setnamerecord(alice, {})
        self.mine(n1)
        r = n1.resolvename(alice)
        assert_equal(r['record_status'], "valid")
        assert_equal(r['record'], {})
        assert_equal(r['address'], buyer)


if __name__ == '__main__':
    NamesTest().main()
