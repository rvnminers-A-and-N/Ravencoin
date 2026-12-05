#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""
Test the devnet network.

Nodes 0, 1 and 2 run devnet, nodes 3, 4 and 5 regtest, testnet and the main
network, all on loopback without outside peers. Blocks with old time stamps
are mined here, with SHA256d from the standard library, which also checks the
header and the difficulty rule with a second implementation.
"""

import hashlib
import os
import struct
import subprocess

from test_framework.test_framework import RavenTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, disconnect_nodes, p2p_port, rpc_port, sync_blocks, sync_mempools, wait_until

CONF = "raven.conf"
DATADIR = "devnet1"
GENESIS = "0000ce592b3f3c7fd11e100890a824d62a78fff03e667b1b1c6ad78b28497f76"
GENESIS_OTHERS = {
    3: ("regtest", "0b2c703dc93bb63a36c4e33b85be4855ddbca2ac951a7a0a29b8de0408200a3c"),
    4: ("test", "000000ecfc5e6324a079542221d00e10362bdc894d56500c414060eea8a3ad5a"),
    5: ("main", "0000006b444bc2f2ffe627be9d9e7e7a0730000870ef6eb6da46c8eae389df90"),
}
ADDRESS_PREFIX, SECRET_PREFIX = "d", "a"
REWARD = 5000
FORKS, RULES = 9, 10  # in getblockchaininfo (assets_v2, tolls and assets_v3 included), and with the test dummy in getblocktemplate

COIN = 100000000
LIMIT_BITS = 0x1f00ffff
SPACING = 60
WINDOW = 24
EASING_DELAY = 300


def sha256d(data):
    return hashlib.sha256(hashlib.sha256(data).digest()).digest()


def from_compact(bits):
    size, word = bits >> 24, bits & 0x7fffff
    return word >> (8 * (3 - size)) if size <= 3 else word << (8 * (size - 3))


def to_compact(value):
    size = (value.bit_length() + 7) // 8
    word = value << (8 * (3 - size)) if size <= 3 else value >> (8 * (size - 3))
    if word & 0x800000:
        word >>= 8
        size += 1
    return word | size << 24


LIMIT = 0xffff << (8 * 28) | (1 << (8 * 28)) - 1


def next_bits(headers, block_time):
    """headers: (time, bits) of all blocks from genesis on"""
    if len(headers) - 1 < WINDOW:
        return to_compact(LIMIT)
    average = None
    for count, (_, bits) in enumerate(reversed(headers[-WINDOW:]), 1):
        target = from_compact(bits)
        average = target if average is None else (average * count + target) // (count + 1)
    timespan = headers[-1][0] - headers[-WINDOW][0]
    wanted = WINDOW * SPACING
    timespan = min(max(timespan, wanted // 3), wanted * 3)
    target = average * timespan // wanted
    late = block_time - headers[-1][0] - EASING_DELAY
    while late > 0 and target < LIMIT:
        target *= 2
        late -= SPACING
    return to_compact(min(target, LIMIT))


def script_number(height):
    if height <= 16:
        return bytes([0x50 + height])
    data = height.to_bytes((height.bit_length() + 8) // 8, 'little')
    return bytes([len(data)]) + data


def coinbase(height, script, value):
    script_sig = script_number(height) + b'\x00\x00'
    return (struct.pack('<i', 1) + b'\x01' + b'\x00' * 32 + b'\xff' * 4 + bytes([len(script_sig)]) + script_sig + b'\xff' * 4 +
            b'\x01' + struct.pack('<q', value) + bytes([len(script)]) + script + b'\x00' * 4)


def solve(version, previous, root, block_time, bits):
    """Return the 80 byte header with a nonce that meets the target"""
    prefix = struct.pack('<i', version) + bytes.fromhex(previous)[::-1] + root + struct.pack('<II', block_time, bits)
    target = from_compact(bits)
    start = hashlib.sha256(prefix)
    for nonce in range(1 << 32):
        state = start.copy()
        state.update(struct.pack('<I', nonce))
        if int.from_bytes(hashlib.sha256(state.digest()).digest(), 'little') <= target:
            return prefix + struct.pack('<I', nonce)


class DevnetTest(RavenTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.networks = ["devnet=1\n"] * 3 + ["regtest=1\n", "testnet=1\n", ""]
        self.num_nodes = len(self.networks)

    def setup_chain(self):
        for i, network in enumerate(self.networks):
            datadir = os.path.join(self.options.tmpdir, "node%d" % i)
            os.makedirs(datadir)
            # On devnet, the ports come from the section for devnet
            ports = "port=%d\nrpcport=%d\n" % (p2p_port(i), rpc_port(i))
            with open(os.path.join(datadir, CONF), 'w', encoding='utf8') as f:
                f.write(network + "rpcuser=devnet\nrpcpassword=devnet%d\n" % i)
                f.write("connect=0\nlisten=1\nbind=127.0.0.1\ndnsseed=0\nupnp=0\nlistenonion=0\n")
                f.write("port=1\nrpcport=1\n[devnet]\nmaxtipage=1000000000\n" + ports if network.startswith("devnet") else ports)

    def setup_network(self):
        self.setup_nodes()
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 1, 2)

    def mine(self, spacing, node=0, bits=None, version=0x30000000):
        """Mine a block on the tip of this test, spacing seconds after it, and submit it"""
        block_time = self.headers[-1][0] + spacing
        if bits is None:
            bits = next_bits(self.headers, block_time)
        tx = coinbase(len(self.headers), self.script, REWARD * COIN)
        header = solve(version, self.tip, sha256d(tx), block_time, bits)
        result = self.nodes[node].submitblock((header + b'\x01' + tx).hex())
        if result is None:
            self.headers.append((block_time, bits))
            self.tip = sha256d(header)[::-1].hex()
            assert_equal(self.nodes[node].getbestblockhash(), self.tip)
        return result

    def devnet(self):
        return self.nodes[:3]

    def test_identity(self):
        self.log.info("Network name, genesis block, deployments, addresses")
        for node in self.devnet():
            info = node.getblockchaininfo()
            assert_equal(info['chain'], "devnet")
            assert_equal(info['bestblockhash'], GENESIS)
            assert_equal(len(info['bip9_softforks']), FORKS)
            for fork in info['bip9_softforks'].values():
                assert_equal(fork['status'], "active")
                assert_equal(fork['since'], 0)
            assert_equal(node.getmininginfo()['chain'], "devnet")
            assert os.path.isfile(os.path.join(node.datadir, DATADIR, "debug.log"))
        assert_equal(self.nodes[0].cli.getblockchaininfo()['chain'], "devnet")
        genesis = self.nodes[0].getblock(GENESIS, 0)
        assert_equal(sha256d(bytes.fromhex(genesis)[:80])[::-1].hex(), GENESIS)

        address = self.nodes[0].getnewaddress()
        assert_equal(address[0], ADDRESS_PREFIX)
        assert_equal(self.nodes[0].dumpprivkey(address)[0], SECRET_PREFIX)
        for i, (chain, genesis) in GENESIS_OTHERS.items():
            assert_equal(self.nodes[i].getblockchaininfo()['chain'], chain)
            assert_equal(self.nodes[i].getblockhash(0), genesis)
            assert not self.nodes[i].validateaddress(address)['isvalid']
            assert not self.nodes[0].validateaddress(self.nodes[i].getnewaddress())['isvalid']

        self.log.info("Only one network at a time")
        for option in ["-regtest", "-testnet"]:
            process = subprocess.run([self.nodes[0].binary, "-datadir=" + self.nodes[0].datadir, option], stderr=subprocess.PIPE, universal_newlines=True, timeout=60)
            assert process.returncode != 0
            assert "Invalid combination of -devnet with -regtest or -testnet" in process.stderr, process.stderr

    def test_refusal(self):
        self.log.info("Nodes of other networks and devnet nodes refuse each other")
        for i, (chain, _) in GENESIS_OTHERS.items():
            for a, b in [(0, i), (i, 0)]:
                peers = [len(self.nodes[n].getpeerinfo()) for n in (0, i)]
                log = os.path.join(self.nodes[b].datadir, {"devnet": DATADIR, "regtest": "regtest", "test": self.testnet_dir(), "main": ""}["devnet" if b == 0 else chain], "debug.log")
                with open(log, encoding='utf8') as f:
                    before = f.read().count("INVALID MESSAGESTART")
                self.nodes[a].addnode("127.0.0.1:%d" % p2p_port(b), "onetry")

                def refused():
                    with open(log, encoding='utf8') as f:
                        return f.read().count("INVALID MESSAGESTART") > before
                wait_until(refused, err_msg="refused by %s" % chain, timeout=30)
                wait_until(lambda: [len(self.nodes[n].getpeerinfo()) for n in (0, i)] == peers, err_msg="disconnected", timeout=30)
            assert_equal(self.nodes[i].getblockcount(), 0)
            assert_equal(self.nodes[i].getpeerinfo(), [])

    def testnet_dir(self):
        return next(d for d in os.listdir(self.nodes[4].datadir) if d.startswith("testnet"))

    def mine_mature(self):
        """Mine 110 blocks 90 seconds apart, all of the lowest difficulty, to node 0"""
        self.script = bytes.fromhex(self.nodes[0].validateaddress(self.nodes[0].getnewaddress())['scriptPubKey'])
        genesis = self.nodes[0].getblock(GENESIS)
        self.headers = [(genesis['time'], int(genesis['bits'], 16))]
        self.tip = GENESIS
        for _ in range(110):
            assert_equal(self.mine(90), None)

    def test_mining(self):
        self.log.info("Mine 110 blocks 90 seconds apart, sync")
        self.mine_mature()
        assert_equal(self.headers[-1][1], LIMIT_BITS)
        sync_blocks(self.devnet())

        self.log.info("The difficulty goes up with fast blocks")
        for _ in range(34):
            assert_equal(self.mine(2), None)
        assert from_compact(self.headers[-1][1]) < LIMIT // 5
        sync_blocks(self.devnet())
        block = self.nodes[2].getblock(self.tip)
        assert_equal(int(block['bits'], 16), self.headers[-1][1])

        self.log.info("Blocks that break the rules are refused")
        now = next_bits(self.headers, self.headers[-1][0] + 60)
        assert_equal(self.mine(60, bits=LIMIT_BITS), "bad-diffbits")
        assert_equal(self.mine(60, version=0x20000000), "bad-version(0x20000000)")
        tx = coinbase(len(self.headers), self.script, REWARD * COIN)
        header = solve(0x30000000, self.tip, sha256d(tx), self.headers[-1][0] + 60, LIMIT_BITS)
        header = header[:72] + struct.pack('<I', now) + header[76:]
        if int.from_bytes(sha256d(header), 'little') > from_compact(now):
            assert_equal(self.nodes[0].submitblock((header + b'\x01' + tx).hex()), "high-hash")

        self.log.info("A late block has an easier target, a very late one the easiest")
        late = EASING_DELAY + 2 * SPACING + 1
        eased = next_bits(self.headers, self.headers[-1][0] + late)
        assert eased != now and eased != LIMIT_BITS
        assert_equal(next_bits(self.headers, self.headers[-1][0] + EASING_DELAY), now)
        assert_equal(self.mine(late, bits=now), "bad-diffbits")
        assert_equal(self.mine(EASING_DELAY, bits=eased), "bad-diffbits")
        assert_equal(self.mine(late, bits=eased), None)
        assert_equal(self.mine(2 * 60 * 60), None)
        assert_equal(self.headers[-1][1], LIMIT_BITS)
        for _ in range(3):
            assert_equal(self.mine(60), None)
        sync_blocks(self.devnet())

    def test_template(self):
        self.log.info("getblocktemplate and submitblock, as a stratum server uses them")
        node = self.nodes[1]
        template = node.getblocktemplate()
        assert "time" not in template['mutable']
        assert "pprpcheader" not in template
        assert_equal(int(template['bits'], 16), next_bits(self.headers, template['curtime']))
        assert_equal(int(template['target'], 16), from_compact(int(template['bits'], 16)))
        assert_equal(template['noncerange'], "00000000ffffffff")
        assert_equal(template['version'], 0x30000000)
        assert_equal(len(template['rules']), RULES)
        assert_equal(template['height'], len(self.headers))
        assert_equal(template['coinbasevalue'], REWARD * COIN)
        tx = coinbase(template['height'], self.script, template['coinbasevalue'])
        header = solve(template['version'], template['previousblockhash'], sha256d(tx), template['curtime'], int(template['bits'], 16))
        block = (header + b'\x01' + tx).hex()
        assert_equal(node.getblocktemplate({"mode": "proposal", "data": block}), None)
        assert_equal(node.submitblock(block), None)
        assert_equal(node.submitblock(block), "duplicate")
        assert_equal(node.getbestblockhash(), sha256d(header)[::-1].hex())
        assert_raises_rpc_error(None, "Block header hash not found", node.pprpcsb, "00" * 32, "00" * 32, "0")
        sync_blocks(self.devnet())

    def test_assets(self):
        self.log.info("Issue and transfer assets")
        n0, n1, n2 = self.devnet()
        n0.issue("DEVNET_ASSET", 1000)
        n0.issuequalifierasset("#DEVNET_TAG", 5)
        sync_mempools(self.devnet())
        n1.generatetoaddress(1, n1.getnewaddress())
        sync_blocks(self.devnet())
        assert_equal(n0.listmyassets("DEVNET_ASSET")["DEVNET_ASSET"], 1000)
        assert_equal(n0.listmyassets("#DEVNET_TAG")["#DEVNET_TAG"], 5)
        assert_equal(n2.getassetdata("DEVNET_ASSET")["amount"], 1000)
        n0.transfer("DEVNET_ASSET", 250, n1.getnewaddress())
        sync_mempools(self.devnet())
        n0.generatetoaddress(1, n0.getnewaddress())
        sync_blocks(self.devnet())
        assert_equal(n0.listmyassets("DEVNET_ASSET")["DEVNET_ASSET"], 750)
        assert_equal(n1.listmyassets("DEVNET_ASSET")["DEVNET_ASSET"], 250)

    def test_restart(self):
        self.log.info("Restart and reindex")
        tip = self.nodes[0].getbestblockhash()
        state = self.nodes[0].gettxoutsetinfo()['hash_serialized_2']
        for args in [None, ["-reindex"], ["-reindex-chainstate"]]:
            self.restart_node(1, args)
            wait_until(lambda: self.nodes[1].getbestblockhash() == tip, err_msg="tip after restart", timeout=60)
            assert_equal(self.nodes[1].gettxoutsetinfo()['hash_serialized_2'], state)
            assert_equal(self.nodes[1].listmyassets("DEVNET_ASSET")["DEVNET_ASSET"], 250)
        connect_nodes_bi(self.nodes, 0, 1)
        connect_nodes_bi(self.nodes, 1, 2)
        self.nodes[1].generatetoaddress(1, self.nodes[1].getnewaddress())
        sync_blocks(self.devnet())

    def test_reorg(self):
        self.log.info("Reorganization with an asset issued on the branch that loses")
        n0, n1, n2 = self.devnet()
        disconnect_nodes(n1, 2)
        disconnect_nodes(n2, 1)
        fork = n0.getblockcount()
        n0.issue("DEVNET_REORG", 7)
        n0.generatetoaddress(3, n0.getnewaddress())
        sync_blocks([n0, n1])
        assert_equal(n1.getassetdata("DEVNET_REORG")["amount"], 7)
        n2.generatetoaddress(5, n2.getnewaddress())
        assert_equal(n2.getblockcount(), fork + 5)
        connect_nodes_bi(self.nodes, 1, 2)
        sync_blocks(self.devnet())
        assert_equal(n0.getbestblockhash(), n2.getbestblockhash())
        assert_equal(n0.getblockcount(), fork + 5)
        assert "DEVNET_REORG" not in n0.listassets("DEVNET_REORG")
        # The issuance went back to the mempool
        assert_equal(len(n0.getrawmempool()), 1)
        n0.generatetoaddress(1, n0.getnewaddress())
        sync_blocks(self.devnet())
        assert_equal(n2.getassetdata("DEVNET_REORG")["amount"], 7)
        states = {node.gettxoutsetinfo()['hash_serialized_2'] for node in self.devnet()}
        assert_equal(len(states), 1)

    def run_test(self):
        self.test_identity()
        self.test_refusal()
        self.test_mining()
        self.test_template()
        self.test_assets()
        self.test_restart()
        self.test_reorg()


if __name__ == '__main__':
    DevnetTest().main()
