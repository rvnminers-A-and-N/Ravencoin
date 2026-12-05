#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Native masternodes: wallet funding of ProUpServTx and ProUpRevTx templates (C-99).

A template is built outside the wallet: createrawtransaction with the payload output ("MNPL" and the payload, with a
zero inputsHash and a zero signature), the special version set by hand. fundrawtransaction adds the inputs and the
change, protx sign_operator fills inputsHash and the operator signature (the payload keeps its size),
signrawtransaction signs the inputs. The fee must cover the whole transaction, payload included, so the node accepts
it at the minimum relay fee; before the payload became an ordinary output the wallet left it out of the fee.
"""

import struct
from decimal import Decimal

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal

MAGIC = b'MNPL'
SPECIAL_TX_VERSION = 3
TYPE_UPDATE_SERVICE = 2
TYPE_UPDATE_REVOKE = 4


def ser_service(ip, port):
    return bytes(10) + b'\xff\xff' + bytes(int(x) for x in ip.split('.')) + struct.pack('>H', port)


def upserv_payload(pro_tx_hash, ip, port):
    return (struct.pack('<H', 1) + bytes.fromhex(pro_tx_hash)[::-1] + ser_service(ip, port) +
            b'\x00' +           # empty operator payout script
            bytes(32) +         # inputsHash, set by protx sign_operator
            bytes(96))          # BLS signature, set by protx sign_operator


def uprev_payload(pro_tx_hash, reason):
    return struct.pack('<H', 1) + bytes.fromhex(pro_tx_hash)[::-1] + struct.pack('<H', reason) + bytes(32) + bytes(96)


class NativeMnFundRawTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [['-debug=masternode'], ['-debug=masternode']]

    def template(self, node, special_type, payload):
        raw = node.createrawtransaction([], {'data': (MAGIC + payload).hex()})
        return struct.pack('<i', (special_type << 16) | SPECIAL_TX_VERSION).hex() + raw[8:]

    def fund_sign_send(self, node, hex_template, operator_secret, what):
        funded = node.fundrawtransaction(hex_template)
        signed_payload = node.protx('sign_operator', funded['hex'], operator_secret)
        assert_equal(len(signed_payload), len(funded['hex']))
        signed = node.signrawtransaction(signed_payload)
        assert signed['complete']
        size = len(signed['hex']) // 2
        relay = node.getnetworkinfo()['relayfee']
        fee = funded['fee']
        self.log.info("  %s: %d bytes, fee %s, minimum %s", what, size, fee, relay * size / 1000)
        assert fee >= relay * size / Decimal(1000), "%s: fee %s below the relay minimum for %d bytes" % (what, fee, size)
        txid = node.sendrawtransaction(signed['hex'])
        assert txid in node.getrawmempool()
        node.generate(1)
        self.sync_all()
        assert_equal(node.gettransaction(txid)['confirmations'], 1)
        return txid

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(130)
        self.sync_all()

        key = n0.bls('generate')
        pro_tx_hash = n0.protx('register_fund', n0.getnewaddress(), '127.0.0.1:30001', n0.getnewaddress(),
                               key['public'], key['pop'], '', 0, n0.getnewaddress())
        n0.generate(1)
        self.sync_all()
        assert_equal(n0.protx('info', pro_tx_hash)['state']['service'], '127.0.0.1:30001')

        self.log.info("ProUpServTx template funded by fundrawtransaction")
        self.fund_sign_send(n0, self.template(n0, TYPE_UPDATE_SERVICE, upserv_payload(pro_tx_hash, '127.0.0.1', 30002)),
                            key['secret'], 'ProUpServTx')
        for n in self.nodes:
            assert_equal(n.protx('info', pro_tx_hash)['state']['service'], '127.0.0.1:30002')

        self.log.info("ProUpRevTx template funded by fundrawtransaction")
        self.fund_sign_send(n0, self.template(n0, TYPE_UPDATE_REVOKE, uprev_payload(pro_tx_hash, 2)), key['secret'],
                            'ProUpRevTx')
        for n in self.nodes:
            state = n.protx('info', pro_tx_hash)['state']
            assert state['revokedHeight'] > 0
            assert_equal(state['revocationReason'], 2)


if __name__ == '__main__':
    NativeMnFundRawTest().main()
