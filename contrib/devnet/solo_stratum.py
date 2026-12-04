#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Solo mining on devnet: a small stratum v1 server over getblocktemplate.

It asks one devnet node for block templates, hands them to SHA256d miners as
stratum jobs, and submits the blocks they find. All rewards go to one address.
It keeps no accounts and is no pool: every share it takes is a block. See
docs/devnet.md. Python 3 standard library only.
"""

import argparse
import asyncio
import base64
import binascii
import hashlib
import http.client
import itertools
import json
import logging
import os
import struct
import time

CHAIN = "devnet"
RPC_PORT = 28766
DATADIR = os.path.join(os.path.expanduser("~"), ".raven", "devnet1")
DIFF1 = 0xffff << 208
# The version bits miners may roll (BIP310). Those of BIP320 without bit 28,
# which all blocks of this chain must have set.
VERSION_MASK = 0x0fffe000
MAX_LINE = 16 * 1024
MAX_MINERS = 64
EXTRANONCE2_SIZE = 4
JOBS_KEPT = 8

log = logging.getLogger("solo")


def sha256d(data):
    return hashlib.sha256(hashlib.sha256(data).digest()).digest()


def compact_size(n):
    if n < 0xfd:
        return bytes([n])
    if n <= 0xffff:
        return b'\xfd' + struct.pack('<H', n)
    return b'\xfe' + struct.pack('<I', n)


def script_number(n):
    """A push of a block height, as BIP34 wants it"""
    if n == 0:
        return b'\x00'
    if n <= 16:
        return bytes([0x50 + n])
    data = n.to_bytes((n.bit_length() + 8) // 8, 'little')
    return bytes([len(data)]) + data


class RPCError(Exception):
    pass


class Node:
    """JSON-RPC to the node"""

    def __init__(self, host, port, user, password, cookie):
        self.host, self.port, self.user, self.password, self.cookie = host, port, user, password, cookie

    def call(self, method, *params):
        auth = "%s:%s" % (self.user, self.password)
        if self.user is None:
            try:
                with open(self.cookie, encoding='ascii') as f:  # read each time, a restart makes a new one
                    auth = f.read().strip()
            except OSError as e:
                raise RPCError("no RPC cookie: %s" % e)
        headers = {"Authorization": "Basic " + base64.b64encode(auth.encode()).decode(), "Content-Type": "application/json"}
        connection = http.client.HTTPConnection(self.host, self.port, timeout=30)
        try:
            connection.request("POST", "/", json.dumps({"id": 0, "method": method, "params": params}), headers)
            response = connection.getresponse()
            body = response.read()
            if response.status == 401:
                raise RPCError("the node refused the RPC user or password")
            reply = json.loads(body.decode())
        except (OSError, ValueError, http.client.HTTPException) as e:
            raise RPCError("%s: %s" % (method, e))
        finally:
            connection.close()
        if reply.get("error"):
            raise RPCError("%s: %s" % (method, reply["error"].get("message")))
        return reply["result"]


class Job:
    """A block template as a stratum job"""

    def __init__(self, number, template, script):
        self.id = "%x" % number
        self.template = template
        self.target = int(template["target"], 16)
        self.seen = set()
        commitment = template.get("default_witness_commitment")
        script_sig_start = script_number(template["height"])
        tag = b"/devnet solo/"
        size = len(script_sig_start) + 1 + 4 + EXTRANONCE2_SIZE + 1 + len(tag)
        outputs = [struct.pack('<q', template["coinbasevalue"]) + compact_size(len(script)) + script]
        if commitment:
            commitment = bytes.fromhex(commitment)
            outputs.append(struct.pack('<q', 0) + compact_size(len(commitment)) + commitment)
        # Coinbase without witness, around the extranonces: what its txid is made of
        self.coinbase1 = (struct.pack('<i', 2) + b'\x01' + b'\x00' * 32 + b'\xff' * 4 + compact_size(size) + script_sig_start +
                          bytes([4 + EXTRANONCE2_SIZE]))
        self.coinbase2 = bytes([len(tag)]) + tag + b'\xff' * 4 + compact_size(len(outputs)) + b''.join(outputs) + b'\x00' * 4
        self.witness = bool(commitment)
        # Merkle branch of the coinbase
        level = [None] + [bytes.fromhex(tx["txid"])[::-1] for tx in template["transactions"]]
        self.branch = []
        while len(level) > 1:
            self.branch.append(level[1])
            if len(level) % 2:
                level.append(level[-1])
            level = [None] + [sha256d(level[i] + level[i + 1]) for i in range(2, len(level), 2)]

    def notify(self, clean):
        previous = bytes.fromhex(self.template["previousblockhash"])[::-1]
        swapped = b''.join(previous[i:i + 4][::-1] for i in range(0, 32, 4))
        return [self.id, swapped.hex(), self.coinbase1.hex(), self.coinbase2.hex(), [b.hex() for b in self.branch],
                "%08x" % self.template["version"], self.template["bits"], "%08x" % self.template["curtime"], clean]

    def header(self, extranonce, ntime, nonce, version):
        coinbase = self.coinbase1 + extranonce + self.coinbase2
        root = sha256d(coinbase)
        for other in self.branch:
            root = sha256d(root + other)
        header = (struct.pack('<I', version) + bytes.fromhex(self.template["previousblockhash"])[::-1] + root +
                  struct.pack('<III', ntime, int(self.template["bits"], 16), nonce))
        return coinbase, header

    def block(self, coinbase, header):
        if self.witness:
            coinbase = coinbase[:4] + b'\x00\x01' + coinbase[4:-4] + b'\x01\x20' + b'\x00' * 32 + coinbase[-4:]
        transactions = [coinbase] + [bytes.fromhex(tx["data"]) for tx in self.template["transactions"]]
        return header + compact_size(len(transactions)) + b''.join(transactions)


class Miner:
    """A connection of a miner"""

    def __init__(self, server, reader, writer, extranonce1):
        self.server, self.reader, self.writer, self.extranonce1 = server, reader, writer, extranonce1
        self.mask = 0
        self.subscribed = False
        self.jobs = {}
        self.shares = 0
        self.name = "%s:%s" % writer.get_extra_info("peername")[:2]

    def send(self, message):
        self.writer.write(json.dumps(message).encode() + b"\n")

    def send_job(self, job, clean):
        if clean:
            self.jobs.clear()
        self.jobs[job.id] = job
        while len(self.jobs) > JOBS_KEPT:
            del self.jobs[next(iter(self.jobs))]
        # Every share is a block. The number is the difficulty as text, which is
        # rounded; miners that know mining.set_target get the exact value.
        self.send({"id": None, "method": "mining.set_difficulty", "params": [DIFF1 / job.target]})
        self.send({"id": None, "method": "mining.set_target", "params": ["%064x" % job.target]})
        self.send({"id": None, "method": "mining.notify", "params": job.notify(clean)})

    def handle(self, method, params):
        """Return the result, or raise ValueError((code, message))"""
        if method == "mining.configure":
            result = {}
            if isinstance(params, list) and params and "version-rolling" in params[0]:
                wanted = params[1].get("version-rolling.mask", "ffffffff") if len(params) > 1 else "ffffffff"
                self.mask = int(wanted, 16) & VERSION_MASK
                result = {"version-rolling": True, "version-rolling.mask": "%08x" % self.mask}
            return result
        if method == "mining.subscribe":
            self.subscribed = True
            return [[["mining.set_difficulty", "1"], ["mining.notify", "1"]], self.extranonce1.hex(), EXTRANONCE2_SIZE]
        if method == "mining.authorize":
            return True
        if method == "mining.submit":
            return self.submit(params)
        if method == "mining.extranonce.subscribe":
            return False
        raise ValueError((20, "unknown method"))

    def submit(self, params):
        if not self.subscribed:
            raise ValueError((25, "not subscribed"))
        job = self.jobs.get(params[1])
        if job is None:
            raise ValueError((21, "job not found"))
        extranonce2 = bytes.fromhex(params[2])
        if len(extranonce2) != EXTRANONCE2_SIZE or len(params[3]) != 8 or len(params[4]) != 8:
            raise ValueError((20, "wrong length"))
        ntime, nonce = int(params[3], 16), int(params[4], 16)
        if ntime != job.template["curtime"]:
            # The target depends on the time on this chain
            raise ValueError((20, "ntime may not be rolled"))
        rolled = int(params[5], 16) if len(params) > 5 else 0
        if rolled & ~self.mask:
            raise ValueError((20, "version bits outside of the mask"))
        version = job.template["version"] & ~self.mask | rolled if len(params) > 5 else job.template["version"]
        key = (extranonce2, nonce, version)
        if key in job.seen:
            raise ValueError((22, "duplicate share"))
        coinbase, header = job.header(self.extranonce1 + extranonce2, ntime, nonce, version)
        digest = sha256d(header)
        if int.from_bytes(digest, 'little') > job.target:
            raise ValueError((23, "low difficulty share"))
        job.seen.add(key)
        if self.server.job is None or self.server.job.template["previousblockhash"] != job.template["previousblockhash"]:
            raise ValueError((21, "stale"))
        self.server.found(self, job, job.block(coinbase, header), digest[::-1].hex())
        self.shares += 1
        return True

    async def run(self):
        while True:
            line = await self.reader.readline()
            if not line:
                return
            if not line.strip():
                continue
            message = json.loads(line.decode())
            method = message.get("method")
            result, error = None, None
            try:
                result = self.handle(method, message.get("params") or [])
            except ValueError as e:
                error = [*e.args[0], None] if e.args and isinstance(e.args[0], tuple) else [20, "malformed", None]
            except (IndexError, KeyError, TypeError, AttributeError):
                error = [20, "malformed", None]
            except RPCError as e:
                error = [20, str(e), None]
            if method == "mining.submit":
                log.info("%s: share %s", self.name, "is a block" if error is None else "refused: %s" % error[1])
            self.send({"id": message.get("id"), "result": result, "error": error})
            if method == "mining.subscribe" and self.server.job is not None:
                self.send_job(self.server.job, True)
            await self.writer.drain()


class Server:
    def __init__(self, node, script, poll, blocks):
        self.node, self.script, self.poll, self.blocks_wanted = node, script, poll, blocks
        self.job = None
        self.miners = set()
        self.numbers = itertools.count(1)
        self.extranonces = itertools.count(int(time.time()) & 0xffff0000)
        self.refresh = asyncio.Event()
        self.done = asyncio.Event()
        self.blocks = 0

    def found(self, miner, job, block, block_hash):
        result = self.node.call("submitblock", block.hex())
        if result is not None:
            raise ValueError((20, "the node refused the block: %s" % result))
        self.blocks += 1
        log.info("block %d %s by %s", job.template["height"], block_hash, miner.name)
        self.refresh.set()
        if self.blocks_wanted and self.blocks >= self.blocks_wanted:
            self.done.set()

    async def templates(self):
        """Ask the node for work, and tell the miners when it changed"""
        while True:
            self.refresh.clear()
            try:
                template = self.node.call("getblocktemplate")
                old = self.job.template if self.job else {}
                keys = ("previousblockhash", "bits", "version", "coinbasevalue", "default_witness_commitment")
                clean = old.get("previousblockhash") != template["previousblockhash"]
                # The time too: an old one keeps its target, a new one may have an easier one
                if clean or any(old.get(k) != template.get(k) for k in keys) or template["curtime"] - old["curtime"] >= 30:
                    self.job = Job(next(self.numbers), template, self.script)
                    log.info("job %s: height %d, bits %s, %d transactions", self.job.id, template["height"], template["bits"], len(template["transactions"]))
                    for miner in list(self.miners):
                        if miner.subscribed:
                            miner.send_job(self.job, clean)
            except RPCError as e:
                log.warning("%s", e)
            try:
                await asyncio.wait_for(self.refresh.wait(), self.poll)
            except asyncio.TimeoutError:
                pass

    async def connected(self, reader, writer):
        if len(self.miners) >= MAX_MINERS:
            writer.close()
            return
        miner = Miner(self, reader, writer, struct.pack('>I', next(self.extranonces) & 0xffffffff))
        self.miners.add(miner)
        log.info("%s: connected", miner.name)
        try:
            await miner.run()
        except (ValueError, OSError, AttributeError, asyncio.LimitOverrunError, binascii.Error) as e:
            log.info("%s: %s", miner.name, e)
        finally:
            self.miners.discard(miner)
            log.info("%s: disconnected after %d blocks", miner.name, miner.shares)
            writer.close()


async def serve(args, node, script):
    server = Server(node, script, args.poll, args.blocks)
    listener = await asyncio.start_server(server.connected, args.listen, args.port, limit=MAX_LINE)
    log.info("stratum+tcp://%s:%d", args.listen, listener.sockets[0].getsockname()[1])
    templates = asyncio.ensure_future(server.templates())
    done = asyncio.ensure_future(server.done.wait())
    await asyncio.wait([templates, done], return_when=asyncio.FIRST_COMPLETED)
    if templates.done():
        templates.result()  # it never ends but with an error
    # Let the last answer go out
    await asyncio.sleep(0.5)
    templates.cancel()
    listener.close()


def main():
    parser = argparse.ArgumentParser(description="Solo mining on devnet: stratum v1 over getblocktemplate. See docs/devnet.md.")
    parser.add_argument("address", help="devnet address that gets the rewards")
    parser.add_argument("--rpchost", default="127.0.0.1")
    parser.add_argument("--rpcport", type=int, default=RPC_PORT)
    parser.add_argument("--rpcuser", help="instead of the cookie; the password comes from the environment, DEVNET_RPCPASSWORD")
    parser.add_argument("--cookie", default=os.path.join(DATADIR, ".cookie"), help="RPC cookie file of the node (default: %(default)s)")
    parser.add_argument("--listen", default="127.0.0.1", help="address to listen on (default: %(default)s)")
    parser.add_argument("--port", type=int, default=3333, help="stratum port, 0 for any (default: %(default)s)")
    parser.add_argument("--poll", type=float, default=3, help="seconds between two templates (default: %(default)s)")
    parser.add_argument("--blocks", type=int, default=0, help="stop after this many blocks (default: never)")
    args = parser.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")

    node = Node(args.rpchost, args.rpcport, args.rpcuser, os.environ.get("DEVNET_RPCPASSWORD", ""), args.cookie)
    try:
        chain = node.call("getblockchaininfo")["chain"]
        if chain != CHAIN:
            raise SystemExit("the node is on %s, not on %s" % (chain, CHAIN))
        address = node.call("validateaddress", args.address)
        if not address["isvalid"]:
            raise SystemExit("%s is not an address of %s" % (args.address, CHAIN))
    except RPCError as e:
        raise SystemExit(str(e))
    loop = asyncio.new_event_loop()
    try:
        asyncio.set_event_loop(loop)
        loop.run_until_complete(serve(args, node, bytes.fromhex(address["scriptPubKey"])))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
