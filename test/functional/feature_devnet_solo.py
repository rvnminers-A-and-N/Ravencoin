#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

"""
Test solo mining on devnet with contrib/devnet/solo_stratum.py.

A small stratum client mines blocks through the server, on a lone node that
has no peers at first.
"""

import hashlib
import json
import os
import queue
import re
import socket
import struct
import subprocess
import sys
import threading

from feature_devnet import DevnetTest, from_compact, sha256d
from test_framework.util import assert_equal, assert_raises_rpc_error, connect_nodes_bi, rpc_port, sync_blocks, wait_until

SERVER = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "..", "contrib", "devnet", "solo_stratum.py")
DIFF1 = 0xffff << 208


class Client:
    """A stratum miner with the mask for version rolling that miners usually ask for"""

    def __init__(self, port):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=60)
        self.file = self.socket.makefile("r")
        self.id = 0
        self.target = self.job = None
        configure = self.call("mining.configure", [["version-rolling"], {"version-rolling.mask": "1fffe000", "version-rolling.min-bit-count": 2}])
        assert_equal(configure, ({"version-rolling": True, "version-rolling.mask": "0fffe000"}, None))
        result, error = self.call("mining.subscribe", ["test"])
        assert_equal(error, None)
        self.extranonce1, self.size = bytes.fromhex(result[1]), result[2]
        assert_equal(self.call("mining.authorize", ["test", "x"]), (True, None))
        while self.job is None:
            self.receive()

    def receive(self):
        line = self.file.readline()
        assert line, "the server closed the connection"
        message = json.loads(line)
        if message.get("method") == "mining.set_difficulty":
            self.difficulty = message["params"][0]
        elif message.get("method") == "mining.set_target":
            self.target = int(message["params"][0], 16)
        elif message.get("method") == "mining.notify":
            self.job = message["params"]
            # The difficulty says the same as the target, but for rounding
            assert abs(DIFF1 / self.difficulty / self.target - 1) < 1e-9
            assert_equal(self.target, from_compact(int(self.job[6], 16)))
        return message

    def call(self, method, params):
        self.id += 1
        self.socket.sendall((json.dumps({"id": self.id, "method": method, "params": params}) + "\n").encode())
        while True:
            message = self.receive()
            if message.get("id") == self.id:
                return message["result"], message["error"]

    def wait_for_job(self, tip, branches):
        """Wait for a job on the tip whose transactions make this many merkle branches"""
        previous = bytes.fromhex(tip)[::-1]
        swapped = b''.join(previous[i:i + 4][::-1] for i in range(0, 32, 4)).hex()
        while self.job[1] != swapped or len(self.job[4]) != branches:
            self.receive()

    def solve(self, extranonce2=0, version_bits=0, met=True):
        """Return the fields of a share that meets the target or does not"""
        job, previous, coinbase1, coinbase2, branch, version, bits, ntime, _ = self.job
        extranonce2 = struct.pack('>I', extranonce2)
        root = sha256d(bytes.fromhex(coinbase1) + self.extranonce1 + extranonce2 + bytes.fromhex(coinbase2))
        for other in branch:
            root = sha256d(root + bytes.fromhex(other))
        version = int(version, 16) & ~0x0fffe000 | version_bits
        previous = bytes.fromhex(previous)
        prefix = (struct.pack('<I', version) + b''.join(previous[i:i + 4][::-1] for i in range(0, 32, 4)) + root +
                  struct.pack('<II', int(ntime, 16), int(bits, 16)))
        start = hashlib.sha256(prefix)
        for nonce in range(1 << 32):
            state = start.copy()
            state.update(struct.pack('<I', nonce))
            digest = hashlib.sha256(state.digest()).digest()
            if (int.from_bytes(digest, 'little') <= self.target) == met:
                return ["test", job, extranonce2.hex(), ntime, "%08x" % nonce, "%08x" % version_bits], digest[::-1].hex()

    def submit(self, share):
        return self.call("mining.submit", share)


class DevnetSoloTest(DevnetTest):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.networks = ["devnet=1\n"] * 2 + ["regtest=1\n"]
        self.num_nodes = len(self.networks)
        self.extra_args = [["-bypassdownload=1"], [], []]

    def setup_network(self):
        self.setup_nodes()

    def start_server(self, node, address, *args):
        command = [sys.executable, SERVER, address, "--rpcport=%d" % rpc_port(node), "--rpcuser=devnet", "--port=0", "--poll=1", *args]
        process = subprocess.Popen(command, stderr=subprocess.PIPE, universal_newlines=True, env=dict(os.environ, DEVNET_RPCPASSWORD="devnet%d" % node))
        lines = queue.Queue()

        def read():
            for line in process.stderr:
                lines.put(line)
            lines.put(None)
        threading.Thread(target=read, daemon=True).start()
        output = []
        while True:
            line = lines.get(timeout=60)
            if line is None:
                return process, None, "".join(output)
            output.append(line)
            match = re.search(r"stratum\+tcp://127\.0\.0\.1:(\d+)", line)
            if match:
                return process, int(match.group(1)), lines

    def run_test(self):
        node, other, regtest = self.nodes
        self.log.info("The server refuses another network and an address of another network")
        process, port, output = self.start_server(2, regtest.getnewaddress())
        assert port is None and "not on devnet" in output, output
        assert process.wait(timeout=30) != 0
        process, port, output = self.start_server(0, regtest.getnewaddress())
        assert port is None and "is not an address of devnet" in output, output
        assert process.wait(timeout=30) != 0

        self.log.info("Mature coins and a transaction to mine")
        self.mine_mature()
        assert_equal(node.getpeerinfo(), [])
        assert_raises_rpc_error(None, "not connected", other.getblocktemplate)
        node.issue("SOLO_ASSET", 10)
        address = other.getnewaddress()

        self.log.info("Mine through the server")
        process, port, lines = self.start_server(0, address, "--blocks=6")
        try:
            client = Client(port)
            assert_equal(client.call("mining.nonsense", [])[1][0], 20)

            share, _ = client.solve(met=False)
            assert_equal(client.submit(share)[1][:2], [23, "low difficulty share"])
            share, block = client.solve()
            assert_equal(client.submit(share[:3] + ["%08x" % (int(share[3], 16) + 1)] + share[4:])[1][1], "ntime may not be rolled")
            assert_equal(client.submit(share[:5] + ["10000000"])[1][1], "version bits outside of the mask")
            assert_equal(client.submit(["test", "ffff"] + share[2:])[1][0], 21)
            assert_equal(client.submit(["test", share[1], "00"] + share[3:])[1][0], 20)
            assert_equal(client.submit(["test"])[1][0], 20)
            assert_equal(client.submit(share), (True, None))
            assert_equal(node.getbestblockhash(), block)
            assert_equal(len(node.getblock(block)['tx']), 2)
            assert_equal(node.getassetdata("SOLO_ASSET")["amount"], 10)
            assert client.submit(share)[1][0] in (21, 22)

            self.log.info("Version rolling, two miners, more transactions")
            second = Client(port)
            assert client.extranonce1 != second.extranonce1
            for i, miner in enumerate([client, second, client, second]):
                for _ in range(3):
                    node.sendtoaddress(address, 1)
                height = node.getblockcount()
                # a job on the tip, with the three transactions
                miner.wait_for_job(node.getbestblockhash(), 2)
                share, block = miner.solve(extranonce2=i, version_bits=(i + 1) << 13)
                assert_equal(miner.submit(share), (True, None))
                wait_until(lambda: node.getblockcount() == height + 1, err_msg="block", timeout=30)
                assert_equal(node.getbestblockhash(), block)
                header = node.getblock(block)
                assert_equal(header['version'], 0x30000000 | (i + 1) << 13)
                assert_equal(len(header['tx']), 4)

            self.log.info("A block from elsewhere makes new work, the old is stale")
            share, _ = client.solve(extranonce2=99)
            connect_nodes_bi(self.nodes, 0, 1)
            sync_blocks([node, other])
            other.generatetoaddress(1, address)
            sync_blocks([node, other])
            client.wait_for_job(node.getbestblockhash(), 0)
            assert_equal(client.submit(share)[1][0], 21)
            share, block = client.solve()
            assert_equal(client.submit(share), (True, None))
            sync_blocks([node, other])
            assert_equal(other.getbestblockhash(), block)
            assert_equal(process.wait(timeout=30), 0)  # six blocks
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=30)
        assert_equal(other.getwalletinfo()['immature_balance'] > 0, True)


if __name__ == '__main__':
    DevnetSoloTest().main()
