#!/usr/bin/env python3
# Copyright (c) 2019 The Bitcoin Core developers
# Copyright (c) 2017-2020 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""Test RPC misc output."""

import xml.etree.ElementTree as ElementTree
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_raises_rpc_error, assert_equal, assert_greater_than, assert_greater_than_or_equal
from test_framework.authproxy import JSONRPCException


class RpcMiscTest(RavenTestFramework):
    def set_test_params(self):
        self.num_nodes = 2

    def run_test(self):
        node = self.nodes[0]

        #self.log.info("test CHECK_NONFATAL")
        #assert_raises_rpc_error(-1, "Internal bug detected: 'request.params.size() != 100'", lambda: node.echo(*[0] * 100),)

        self.log.info("test getmemoryinfo")
        memory = node.getmemoryinfo()['locked']
        assert_greater_than(memory['used'], 0)
        assert_greater_than(memory['free'], 0)
        assert_greater_than(memory['total'], 0)
        # assert_greater_than_or_equal() for locked in case locking pages failed at some point
        assert_greater_than_or_equal(memory['locked'], 0)
        assert_greater_than(memory['chunks_used'], 0)
        assert_greater_than(memory['chunks_free'], 0)
        assert_equal(memory['used'] + memory['free'], memory['total'])

        self.log.info("test mallocinfo")
        try:
            mallocinfo = node.getmemoryinfo(mode="mallocinfo")
            self.log.info('getmemoryinfo(mode="mallocinfo") call succeeded')
            tree = ElementTree.fromstring(mallocinfo)
            assert_equal(tree.tag, 'malloc')
        except JSONRPCException:
            self.log.info('getmemoryinfo(mode="mallocinfo") not available')
            assert_raises_rpc_error(-8, 'mallocinfo is only available when compiled with glibc 2.10+', node.getmemoryinfo, mode="mallocinfo")

        assert_raises_rpc_error(-8, "unknown mode foobar", node.getmemoryinfo, mode="foobar")

        self.log.info("test logging")
        assert_equal(node.logging()['qt'], True)
        node.logging(exclude=['qt'])
        assert_equal(node.logging()['qt'], False)
        node.logging(include=['qt'])
        assert_equal(node.logging()['qt'], True)

        self.log.info("test echo and echojson: the cli converts the arguments of echojson only")
        assert_equal(node.echo("a", 1), ["a", 1])
        assert_equal(node.cli.echojson('{"a":[1,2]}', 1), [{"a": [1, 2]}, 1])
        assert_equal(node.cli.echo('{"a":[1,2]}', 1), ['{"a":[1,2]}', "1"])

        self.log.info("test abortrescan without a rescan")
        assert_equal(node.abortrescan(), False)

        self.log.info("test getgenerate and setgenerate: regtest mines with generate only")
        assert_equal(node.getgenerate(), False)
        assert_raises_rpc_error(-32601, "Use the generate method instead of setgenerate on this network", node.setgenerate, False, 0)

        self.log.info("test decodeblock")
        best = node.getbestblockhash()
        block = node.getblock(best)
        decoded = node.decodeblock(node.getblock(best, False))
        for key in ("hash", "size", "version", "merkleroot", "time", "bits"):
            assert_equal(decoded[key], block[key])
        assert_equal([tx["txid"] for tx in decoded["tx"]], block["tx"])
        assert_raises_rpc_error(-22, "Block decode failed", node.decodeblock, "00")

        self.log.info("test estimaterawfee: no data on a new chain, but every horizon answers")
        fees = node.estimaterawfee(6)
        assert_equal(sorted(fees), ["long", "medium", "short"])
        assert_raises_rpc_error(-8, "Invalid conf_target", node.estimaterawfee, 0)

        self.log.info("test getcacheinfo")
        node.generate(500)  # the asset rules are active from here on regtest
        info = node.getcacheinfo()
        assert isinstance(info, list) and info

        self.log.info("test getmasterkeyinfo")
        keys = node.getmasterkeyinfo()
        for key in ("bip32_root_private", "bip32_root_public", "account_derivation_path", "account_extended_private_key", "account_extended_public_key"):
            assert key in keys, key

        self.log.info("test stop: it answers, then the node stops")
        assert_equal(self.nodes[1].stop(), "Raven server stopping")
        self.nodes[1].wait_until_stopped()


if __name__ == '__main__':
    RpcMiscTest().main()
