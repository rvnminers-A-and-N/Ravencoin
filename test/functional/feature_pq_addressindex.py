#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Address index type 4: pq_v2 outputs in the getaddress* RPCs (docs/proposals/pq-outputs.md, decision D-12).

- receive on a PQ address: getaddressbalance, getaddressutxos, getaddresstxids, getaddressdeltas,
  getaddressmempool (before the block), with the PQ address in the results
- spend from it: the spent index names the PQ address (getrawtransaction verbose, getspentinfo)
- several addresses in one query, legacy and PQ
- reorg: invalidating the blocks removes the entries, reconsidering restores them
- restart and -reindex: entries and the address of each index hash come back
"""

from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, connect_nodes_bi, sync_mempools, wait_until

MNEMONIC = 'glass random such ginger media want pink comfort portion large ability spare'
INDEX = ["-addressindex", "-spentindex", "-txindex"]
SAT = 100000000


class PQAddressIndexTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [INDEX, INDEX + ["-mnemonic=" + MNEMONIC]]

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)

    def run_test(self):
        n0, n1 = self.nodes
        n0.generate(432)
        self.sync_all()
        assert_equal(n0.getblockchaininfo()["bip9_softforks"]["pq_v2"]["status"], "active")

        self.log.info("Receive on a PQ address: mempool, then the block")
        pq = n1.getnewaddress("", "pq")
        legacy = n1.getnewaddress()
        txid = n0.sendtoaddress(pq, 5)
        n0.sendtoaddress(legacy, 2)
        sync_mempools(self.nodes)
        mem = n0.getaddressmempool({"addresses": [pq]})
        assert_equal([(m["address"], m["txid"], m["satoshis"]) for m in mem], [(pq, txid, 5 * SAT)])
        n0.generate(1)
        self.sync_all()
        for n in self.nodes:
            assert_equal(n.getaddressmempool({"addresses": [pq]}), [])
            assert_equal(n.getaddressbalance(pq), {"balance": 5 * SAT, "received": 5 * SAT})
            utxos = n.getaddressutxos({"addresses": [pq]})
            assert_equal([(u["address"], u["txid"], u["satoshis"]) for u in utxos], [(pq, txid, 5 * SAT)])
            assert_equal(n.getaddresstxids(pq), [txid])
            deltas = n.getaddressdeltas({"addresses": [pq]})
            assert_equal([(d["address"], d["txid"], d["satoshis"]) for d in deltas], [(pq, txid, 5 * SAT)])
        both = n0.getaddressbalance({"addresses": [pq, legacy]})
        assert_equal(both["balance"], 7 * SAT)
        assert_equal(sorted(u["address"] for u in n0.getaddressutxos({"addresses": [pq, legacy]})), sorted([pq, legacy]))

        self.log.info("Spend from it: the spent index names the PQ address")
        n1.lockunspent(False, [{"txid": u["txid"], "vout": u["vout"]} for u in n1.listunspent() if u["address"] != pq])
        dest = n0.getnewaddress()
        spend = n1.sendtoaddress(dest, 1)
        n1.lockunspent(True)
        sync_mempools(self.nodes)
        n0.generate(1)
        self.sync_all()
        vin = n0.getrawtransaction(spend, 1)["vin"]
        assert_equal([(v["address"], v["valueSat"]) for v in vin], [(pq, 5 * SAT)])
        prev = vin[0]
        info = n0.getspentinfo({"txid": prev["txid"], "index": prev["vout"]})
        assert_equal(info["txid"], spend)
        assert_equal(n0.getaddressbalance(pq), {"balance": 0, "received": 5 * SAT})
        assert_equal(n0.getaddressutxos({"addresses": [pq]}), [])
        deltas = n0.getaddressdeltas({"addresses": [pq]})
        assert_equal(sorted(d["satoshis"] for d in deltas), [-5 * SAT, 5 * SAT])
        # change of the PQ spend went to a fresh PQ address (D-6), indexed too
        change = [o for o in n0.getrawtransaction(spend, 1)["vout"] if o["scriptPubKey"]["addresses"] != [dest]][0]
        caddr = change["scriptPubKey"]["addresses"][0]
        assert_equal(change["scriptPubKey"]["type"], "witness_v2_pq_keyhash")
        assert_equal(n0.getaddressbalance(caddr)["balance"], int(change["value"] * SAT))

        self.log.info("Reorg: invalidating the blocks removes the entries, reconsidering restores them")
        tip = n0.getbestblockhash()
        first = n0.getblockhash(433)
        n0.invalidateblock(first)
        assert_equal(n0.getaddressbalance(pq), {"balance": 0, "received": 0})
        assert_equal(n0.getaddressbalance(caddr)["balance"], 0)
        n0.reconsiderblock(first)
        assert_equal(n0.getbestblockhash(), tip)
        assert_equal(n0.getaddressbalance(pq), {"balance": 0, "received": 5 * SAT})
        assert_equal(n0.getaddressbalance(caddr)["balance"], int(change["value"] * SAT))

        self.log.info("Restart and -reindex: the entries and the address of each index hash come back")
        for args in (INDEX, INDEX + ["-reindex"]):
            self.restart_node(0, args)
            wait_until(lambda: n0.getbestblockhash() == tip, timeout=120, err_msg="node 0 did not reach the tip")
            # spent-index addresses come from the stored program, not from a query of the address
            vin = n0.getrawtransaction(spend, 1)["vin"]
            assert_equal(vin[0]["address"], pq)
            assert_equal(n0.getaddressbalance(pq), {"balance": 0, "received": 5 * SAT})
            assert_equal(sorted(d["satoshis"] for d in n0.getaddressdeltas({"addresses": [pq]})), [-5 * SAT, 5 * SAT])
        connect_nodes_bi(self.nodes, 0, 1)


if __name__ == '__main__':
    PQAddressIndexTest().main()
