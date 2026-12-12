#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""getblocktemplate's "chainlock" field: the coinbase ChainLock output for pools that build their own coinbase.

- the field is the CLSIG output of the template's own coinbase: the block the node mines itself on the same tip
  carries the same script, and a newer lock makes a new template at once
- a block built only from getblocktemplate fields (coinbasevalue, height, bits, curtime, transactions,
  default_witness_commitment, chainlock.script) by an outside builder is accepted and carries the lock
- the output is optional: a block without it is accepted, and the next template offers the lock again
- a lock the chain already carries, a second copy, or a damaged one makes the block invalid
- with OLD_NODE_BINARY (Raven Core 4.8.0) a released node follows all of these blocks
"""

import os

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CTransaction, CTxInWitness, CTxOut, from_hex, ser_uint256
from test_framework.native_mn import register_masternodes, mine_until_signing, wait_for_lock_on, connect_all, PERIOD
from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, bytes_to_hex_str, disconnect_nodes, hex_str_to_bytes, sync_blocks

MN = [1, 2, 3, 4, 5]
MAGIC = '636c7367'  # "clsg"


def old_binary():
    for var in ('OLD_NODE_BINARY', 'NATIVE_MN_OLD_BINARY', 'RVN_OLD_RAVEND', 'EVR_OLD_EVRMORED'):
        if os.environ.get(var):
            return os.environ[var]
    return None


def coinbase_lock_scripts(node, blockhash):
    """The coinbase ChainLock output scripts of a block."""
    block = node.getblock(blockhash, 2)
    return [o['scriptPubKey']['hex'] for o in block['tx'][0]['vout']
            if o['scriptPubKey']['hex'].startswith('6a') and 0 <= o['scriptPubKey']['hex'].find(MAGIC) <= 8]


def build_from_template(tmpl, chainlock_scripts=None):
    """An outside pool's block: everything comes from the template; chainlock_scripts defaults to the template's
    chainlock.script (if any)."""
    if chainlock_scripts is None:
        chainlock_scripts = [tmpl['chainlock']['script']] if tmpl['chainlock']['script'] else []
    cb = create_coinbase(tmpl['height'])
    cb.vout[0].nValue = tmpl['coinbasevalue']
    for script in chainlock_scripts:
        cb.vout.append(CTxOut(0, hex_str_to_bytes(script)))
    if 'default_witness_commitment' in tmpl:
        cb.vout.append(CTxOut(0, hex_str_to_bytes(tmpl['default_witness_commitment'])))
        cb.wit.vtxinwit = [CTxInWitness()]
        cb.wit.vtxinwit[0].scriptWitness.stack = [ser_uint256(0)]
    cb.rehash()
    block = create_block(int(tmpl['previousblockhash'], 16), cb, tmpl['curtime'])
    block.nVersion = tmpl['version']
    block.nBits = int(tmpl['bits'], 16)
    for t in tmpl['transactions']:
        block.vtx.append(from_hex(CTransaction(), t['data']))
    block.hashMerkleRoot = block.calc_merkle_root()
    block.solve()
    return block


class GbtChainLockTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.old = old_binary()
        self.num_nodes = 7 if self.old else 6
        self.extra_args = [['-debug=chainlocks']] * 6 + ([[]] if self.old else [])

    def setup_network(self):
        self.add_nodes(self.num_nodes, self.extra_args, binary=[None] * 6 + ([self.old] if self.old else []))
        self.start_nodes()
        connect_all(self.nodes, range(self.num_nodes))
        self.sync_all()

    def restart(self, i):
        self.stop_node(i)
        args = list(self.extra_args[i])
        if i in MN:
            args.append('-masternodeblsprivkey=%s' % self.mns[i]['key']['secret'])
        self.start_node(i, args)

    def submit(self, block):
        return self.nodes[0].submitblock(bytes_to_hex_str(block.serialize(True)))

    def next_lock(self):
        """Mine into the next period and wait until node0 has a ChainLock that its next coinbase may carry."""
        n0 = self.nodes[0]
        h = n0.getblockcount()
        n0.generate((h // PERIOD + 1) * PERIOD + 2 - h)
        sync_blocks(self.nodes[:6])
        locked = n0.getblockhash(n0.getblockcount() - 2)
        wait_for_lock_on(self.nodes[:1], locked)
        return n0.getblockcount() - 2, locked

    def run_test(self):
        n0 = self.nodes[0]
        n0.generate(110)
        self.sync_all()
        tmpl = n0.getblocktemplate()
        assert_equal(tmpl['chainlock'], {'script': '', 'height': -1, 'blockhash': ''})

        self.mns = register_masternodes(self, n0, MN)
        n0.generate(1)
        self.sync_all()
        for i in MN:
            self.restart(i)
        connect_all(self.nodes, range(self.num_nodes))
        sync_blocks(self.nodes)
        mine_until_signing(self, n0, self.nodes)

        self.log.info("the field is the template's own CLSIG output, and a new lock refreshes the template")
        n0.generate(1)
        sync_blocks(self.nodes)
        n0.getblocktemplate()  # a cached template, most likely made before the lock
        locked_h = n0.getblockcount() - 2
        locked = n0.getblockhash(locked_h)
        wait_for_lock_on(self.nodes[:6], locked)
        tmpl = n0.getblocktemplate()
        cl = tmpl['chainlock']
        assert_equal(cl['height'], locked_h)
        assert_equal(cl['blockhash'], locked)
        assert cl['script'].startswith('6a') and cl['script'].find(MAGIC) in (4, 6, 8), cl
        # node0's own block on the same tip carries the same script (no newer lock can form before the tip moves)
        own = n0.generate(1)[0]
        assert_equal(coinbase_lock_scripts(n0, own), [cl['script']])
        sync_blocks(self.nodes)

        self.log.info("a block built from the template fields alone is accepted with the CLSIG output")
        locked_h = n0.getblockcount() - 2
        wait_for_lock_on(self.nodes[:1], n0.getblockhash(locked_h))
        tmpl = n0.getblocktemplate()
        cl = tmpl['chainlock']
        assert_equal(cl['height'], locked_h)
        block = build_from_template(tmpl)
        assert_equal(self.submit(block), None)
        assert_equal(n0.getbestblockhash(), block.hash)
        assert_equal(coinbase_lock_scripts(n0, block.hash), [cl['script']])
        # the carried lock is never offered again (the next one, if any, is newer)
        assert n0.getblocktemplate()['chainlock']['height'] != locked_h
        sync_blocks(self.nodes)

        # The refused blocks pass the header and PoW checks, so node0 announces them (compact blocks) before it finds
        # the bad coinbase. A released node does not know bit 21's rules and would follow one until the chain outgrows
        # it, and relay it to the others; it watches from the side until the end.
        if self.old:
            for i in range(6):
                disconnect_nodes(self.nodes[i], 6)
        new = self.nodes[:6]

        self.log.info("the same lock again is refused (bad-cbclsig-height)")
        tmpl = n0.getblocktemplate()
        assert_equal(self.submit(build_from_template(tmpl, [cl['script']])), 'bad-cbclsig-height')

        self.log.info("the output is optional: a block without it is accepted and a lock stays on offer")
        locked_h, locked = self.next_lock()
        tmpl = n0.getblocktemplate()
        cl = tmpl['chainlock']
        assert_equal((cl['height'], cl['blockhash']), (locked_h, locked))
        block = build_from_template(tmpl, [])
        assert_equal(self.submit(block), None)
        assert_equal(n0.getbestblockhash(), block.hash)
        assert_equal(coinbase_lock_scripts(n0, block.hash), [])
        sync_blocks(new)
        tmpl = n0.getblocktemplate()
        cl = tmpl['chainlock']
        assert cl['script'] and cl['height'] >= locked_h, cl

        self.log.info("two copies or a damaged lock are refused")
        assert_equal(self.submit(build_from_template(tmpl, [cl['script']] * 2)), 'bad-cbclsig-encoding')
        # one signer bit flipped (the bitmap byte is right before the 96-byte signature)
        raw = bytearray(hex_str_to_bytes(cl['script']))
        raw[-97] ^= 1
        damaged = bytes_to_hex_str(raw)
        assert_equal(self.submit(build_from_template(tmpl, [damaged])), 'bad-cbclsig-sig')
        block = build_from_template(tmpl)
        assert_equal(self.submit(block), None)
        assert_equal(coinbase_lock_scripts(n0, block.hash), [cl['script']])
        sync_blocks(new)

        self.log.info("every node, the released one too, has the same tip")
        if self.old:
            connect_all(self.nodes, range(self.num_nodes))
        n0.generate(2)
        sync_blocks(self.nodes, timeout=120)
        for node in self.nodes:
            assert_equal(node.getbestblockhash(), n0.getbestblockhash())
            assert_equal(node.listbanned(), [])


if __name__ == '__main__':
    GbtChainLockTest().main()
