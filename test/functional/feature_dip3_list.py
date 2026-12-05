#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Native masternodes: the deterministic masternode list (deployment bit 21, always active on regtest).

- register with an internal collateral (protx register_fund) and an external one (register_prepare/submit)
- refused duplicates (address, operator key) in the mempool
- protx update_service, update_registrar (new operator key), revoke
- spending the collateral removes the masternode; the wallet does not spend collaterals by itself
- reorgs (invalidateblock / reconsiderblock) undo and redo list changes
- the list survives a restart and is rebuilt the same by -reindex
"""

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi

COLLATERAL = 1000


class Dip3ListTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [['-debug=masternode'], ['-debug=masternode']]

    def new_mn(self, node, port):
        key = node.bls('generate')
        mn = {
            'key': key,
            'owner': node.getnewaddress(),
            'collateral': node.getnewaddress(),
            'payout': node.getnewaddress(),
            'service': '127.0.0.1:%d' % port,
        }
        return mn

    def register_fund(self, node, mn):
        mn['proTxHash'] = node.protx('register_fund', mn['collateral'], mn['service'], mn['owner'], mn['key']['public'],
                                     mn['key']['pop'], '', 0, mn['payout'])
        return mn['proTxHash']

    def mine(self, n=1):
        self.nodes[0].generate(n)
        self.sync_all()

    def run_test(self):
        n0, n1 = self.nodes
        # always active on regtest: getblockchaininfo reports it from the genesis block on (it used to crash here)
        for _ in range(2):
            fork = n0.getblockchaininfo()['bip9_softforks']['native_masternodes']
            assert_equal((fork['status'], fork['since']), ('active', 0))
            self.mine(65)

        self.log.info("bls generate and fromsecret")
        k = n0.bls('generate')
        assert_equal(n0.bls('fromsecret', k['secret']), k)

        self.log.info("register with an internal collateral")
        mn1 = self.new_mn(n0, 30001)
        txid = self.register_fund(n0, mn1)
        assert txid in n0.getrawmempool()
        raw = n0.getrawtransaction(txid, True)
        assert_equal(raw['type'], 1)
        self.mine()
        assert_equal(n1.protx('list'), [txid])
        info = n1.protx('info', txid)
        assert_equal(info['state']['service'], mn1['service'])
        assert_equal(info['state']['pubKeyOperator'], mn1['key']['public'])
        assert_equal(info['state']['ownerAddress'], mn1['owner'])
        assert_equal(info['state']['votingAddress'], mn1['owner'])
        assert_equal(info['collateralHash'], txid)
        assert info['validForSigning']
        collateral_vout = info['collateralIndex']
        assert_equal(n0.getrawtransaction(txid, True)['vout'][collateral_vout]['value'], COLLATERAL)

        self.log.info("duplicates are refused")
        dup = self.new_mn(n0, 30001)
        assert_raises_rpc_error(-26, 'bad-protx-dup-addr', self.register_fund, n0, dup)
        dup = self.new_mn(n0, 30002)
        dup['key'] = mn1['key']
        assert_raises_rpc_error(-26, 'bad-protx-dup-operator-key', self.register_fund, n0, dup)
        bad = self.new_mn(n0, 30003)
        other = n0.bls('generate')
        assert_raises_rpc_error(-8, 'proof of possession', n0.protx, 'register_fund', bad['collateral'], bad['service'],
                                bad['owner'], bad['key']['public'], other['pop'], '', 0, bad['payout'])

        self.log.info("two registrations of the same address in the mempool conflict")
        mn2 = self.new_mn(n0, 30002)
        self.register_fund(n0, mn2)
        clash = self.new_mn(n0, 30002)
        assert_raises_rpc_error(-26, 'protx-dup-mempool', self.register_fund, n0, clash)
        self.mine()
        assert_equal(sorted(n1.protx('list')), sorted([mn1['proTxHash'], mn2['proTxHash']]))

        self.log.info("register with an external collateral")
        mn3 = self.new_mn(n0, 30003)
        ctxid = n0.sendtoaddress(mn3['collateral'], COLLATERAL)
        self.mine()
        cvout = [o['n'] for o in n0.getrawtransaction(ctxid, True)['vout'] if o['value'] == COLLATERAL][0]
        prep = n0.protx('register_prepare', ctxid, cvout, mn3['service'], mn3['owner'], mn3['key']['public'],
                        mn3['key']['pop'], '', 5, mn3['payout'])
        assert_equal(prep['collateralAddress'], mn3['collateral'])
        sig = n0.signmessage(prep['collateralAddress'], prep['signMessage'])
        bad_sig = n0.signmessage(mn3['owner'], prep['signMessage'])
        assert_raises_rpc_error(-26, 'bad-protx-sig', n0.protx, 'register_submit', prep['tx'], bad_sig)
        mn3['proTxHash'] = n0.protx('register_submit', prep['tx'], sig)
        self.mine()
        info = n1.protx('info', mn3['proTxHash'])
        assert_equal(info['collateralHash'], ctxid)
        assert_equal(info['collateralIndex'], cvout)
        assert_equal(info['operatorReward'], 5)
        assert_equal(len(n1.protx('list')), 3)

        self.log.info("the wallet keeps collaterals out of ordinary payments")
        balance = n0.getbalance()
        assert_raises_rpc_error(-4, "Insufficient funds", n0.sendtoaddress, n1.getnewaddress(), balance - 1)

        self.log.info("update_service")
        n0.protx('update_service', mn1['proTxHash'], '127.0.0.1:30011', mn1['key']['secret'])
        assert_raises_rpc_error(-8, 'not the masternode', n0.protx, 'update_service', mn2['proTxHash'],
                                '127.0.0.1:30012', mn1['key']['secret'])
        self.mine()
        assert_equal(n1.protx('info', mn1['proTxHash'])['state']['service'], '127.0.0.1:30011')
        assert_raises_rpc_error(-26, 'bad-protx-dup-addr', n0.protx, 'update_service', mn2['proTxHash'],
                                '127.0.0.1:30011', mn2['key']['secret'])

        self.log.info("update_registrar: a new operator key waits for a service update")
        newkey = n0.bls('generate')
        voting = n0.getnewaddress()
        n0.protx('update_registrar', mn2['proTxHash'], newkey['public'], newkey['pop'], voting, '')
        self.mine()
        info = n1.protx('info', mn2['proTxHash'])
        assert_equal(info['state']['pubKeyOperator'], newkey['public'])
        assert_equal(info['state']['votingAddress'], voting)
        assert not info['validForSigning']
        n0.protx('update_service', mn2['proTxHash'], mn2['service'], newkey['secret'])
        self.mine()
        assert n1.protx('info', mn2['proTxHash'])['validForSigning']
        mn2['key'] = newkey

        self.log.info("revoke")
        n0.protx('revoke', mn3['proTxHash'], mn3['key']['secret'], 1)
        self.mine()
        info = n1.protx('info', mn3['proTxHash'])
        assert_equal(info['state']['revocationReason'], 1)
        assert info['state']['revokedHeight'] > 0
        assert not info['validForSigning']
        assert_raises_rpc_error(-26, 'bad-protx-revoked', n0.protx, 'update_service', mn3['proTxHash'], '127.0.0.1:30013',
                                mn3['key']['secret'])

        self.log.info("spending the collateral removes the masternode; a reorg brings it back")
        utxo = {'txid': mn1['proTxHash'], 'vout': collateral_vout}
        raw = n0.createrawtransaction([utxo], {n0.getnewaddress(): COLLATERAL - 1})
        signed = n0.signrawtransaction(raw)
        assert signed['complete']
        n0.sendrawtransaction(signed['hex'])
        self.mine()
        spend_block = n0.getbestblockhash()
        assert mn1['proTxHash'] not in n1.protx('list')
        assert_equal(len(n1.protx('list')), 2)
        list_after = n1.protx('list', True)
        for node in self.nodes:
            node.invalidateblock(spend_block)
        assert mn1['proTxHash'] in n1.protx('list')
        assert_equal(len(n1.protx('list')), 3)
        for node in self.nodes:
            node.reconsiderblock(spend_block)
        assert_equal(n1.protx('list', True), list_after)

        self.log.info("deeper reorg: undo the registrations of the last blocks and redo them")
        full = n1.protx('list', True)
        height = n1.getblockcount()
        reg_block = n1.getblockhash(height - 8)
        for node in self.nodes:
            node.invalidateblock(reg_block)
        assert len(n1.protx('list')) < len(full) or n1.protx('list', True) != full
        for node in self.nodes:
            node.reconsiderblock(reg_block)
        assert_equal(n1.protx('list', True), full)

        self.log.info("the list survives a restart and -reindex")
        self.stop_node(1)
        self.start_node(1, ['-debug=masternode'])
        assert_equal(n1.protx('list', True), full)
        self.stop_node(1)
        self.start_node(1, ['-debug=masternode', '-reindex'])
        self.wait_until_synced(n1, height)
        assert_equal(n1.protx('list', True), full)
        self.stop_node(1)
        self.start_node(1, ['-debug=masternode', '-reindex-chainstate'])
        self.wait_until_synced(n1, height)
        assert_equal(n1.protx('list', True), full)
        connect_nodes_bi(self.nodes, 0, 1)
        self.mine(2)
        assert_equal(n1.protx('list', True), n0.protx('list', True))

    def wait_until_synced(self, node, height):
        import time
        for _ in range(600):
            try:
                if node.getblockcount() >= height:
                    return
            except Exception:
                pass
            time.sleep(0.2)
        raise AssertionError("node did not reach height %d" % height)


if __name__ == '__main__':
    Dip3ListTest().main()
