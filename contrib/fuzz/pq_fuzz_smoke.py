#!/usr/bin/env python3
"""Run the pq_v2 targets of test_raven_fuzzy (or test_evrmore_fuzzy) on seeds and random mutations.

    pq_fuzz_smoke.py path/to/fuzz-binary path/to/src/test/data/pq_vectors.json [--runs N] [--seed S] [--keep DIR]

A smoke run for machines without AFL or libFuzzer: one process per input, so a few thousand inputs per target.
The same targets run under libFuzzer or AFL (see doc/fuzzing.md) for real coverage-guided fuzzing.
Target ids follow the TEST_ID enum: 18 PQ_WITNESS_VERIFY, 19 PQ_CONTROL_TREE, 20 PQ_BECH32M_ADDRESS.
An input that crashes the binary (a failed assert) is written to --keep (default: the current directory).
"""
import argparse
import json
import os
import random
import struct
import subprocess
import sys

PQ_WITNESS_VERIFY, PQ_CONTROL_TREE, PQ_BECH32M_ADDRESS = 18, 19, 20
MLDSA_PUB, MLDSA_SIG, SLH_PUB, SLH_SIG = 1312, 2420, 32, 7856


def compact(n):
    if n < 253:
        return bytes([n])
    if n <= 0xffff:
        return b"\xfd" + struct.pack("<H", n)
    return b"\xfe" + struct.pack("<I", n)


def stack(items):
    return compact(len(items)) + b"".join(compact(len(i)) + i for i in items)


def seeds(vectors, rnd):
    out = {PQ_WITNESS_VERIFY: [], PQ_CONTROL_TREE: [], PQ_BECH32M_ADDRESS: []}
    for o in vectors["outputs"]:
        root = bytes.fromhex(o["root"])
        for scheme, pub, sig in ((1, MLDSA_PUB, MLDSA_SIG), (2, SLH_PUB, SLH_SIG)):
            sib = bytes.fromhex(o["leaf_slhdsa"] if scheme == 1 else o["leaf_mldsa"])
            p = bytes(rnd.getrandbits(8) for _ in range(pub))
            s = bytes(rnd.getrandbits(8) for _ in range(sig))
            for mode in range(4):
                out[PQ_WITNESS_VERIFY].append(bytes([mode]) + root + stack([s, p, bytes([scheme]) + sib]))
                out[PQ_WITNESS_VERIFY].append(bytes([mode]) + root + stack([s + b"\x83", p, bytes([scheme])]))
            out[PQ_CONTROL_TREE].append(bytes([scheme]) + sib + p)
            out[PQ_CONTROL_TREE].append(bytes([scheme]) + sib + p + b"\x00")
        for hrp, addr in o["addresses"].items():
            net = {"rvn": 0, "evr": 0, "trvn": 1, "tevr": 1, "rcrt": 2, "ecrt": 2}.get(hrp, 2)
            out[PQ_BECH32M_ADDRESS].append(bytes([net]) + addr.encode())
            out[PQ_BECH32M_ADDRESS].append(bytes([net]) + addr.upper().encode())
    for a in vectors["invalid_addresses"]:
        out[PQ_BECH32M_ADDRESS].append(bytes([2]) + a["address"].encode())
    return out


def mutate(data, rnd):
    b = bytearray(data)
    for _ in range(rnd.randint(1, 4)):
        op = rnd.randrange(6)
        if op == 0 and b:
            i = rnd.randrange(len(b)); b[i] ^= 1 << rnd.randrange(8)
        elif op == 1 and b:
            b[rnd.randrange(len(b))] = rnd.getrandbits(8)
        elif op == 2 and len(b) > 1:
            del b[rnd.randrange(len(b)):][:rnd.randint(1, 64)]
        elif op == 3:
            i = rnd.randrange(len(b) + 1); b[i:i] = bytes(rnd.getrandbits(8) for _ in range(rnd.randint(1, 16)))
        elif op == 4 and len(b) > 34:
            b = b[:rnd.randrange(34, len(b))]
        elif op == 5 and b:
            i = rnd.randrange(len(b)); b[i] = rnd.choice([0, 1, 2, 3, 0x20, 0x31, 0x7a, 0x83, 0xfd, 0xff])
    return bytes(b)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("binary")
    ap.add_argument("vectors")
    ap.add_argument("--runs", type=int, default=2000, help="mutated inputs per target")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--keep", default=".")
    a = ap.parse_args()
    rnd = random.Random(a.seed)
    corpus = seeds(json.load(open(a.vectors)), rnd)
    crashes = 0
    for target, items in corpus.items():
        inputs = list(items) + [mutate(rnd.choice(items), rnd) for _ in range(a.runs)]
        bad = 0
        for i, data in enumerate(inputs):
            p = subprocess.run([a.binary], input=struct.pack("<I", target) + data, capture_output=True)
            if p.returncode != 0:
                bad += 1
                path = os.path.join(a.keep, "pq-crash-%d-%d" % (target, i))
                open(path, "wb").write(struct.pack("<I", target) + data)
                print("target %d input %d: exit %d, kept in %s\n%s" % (target, i, p.returncode, path, p.stderr.decode()[-500:]))
        print("target %d: %d inputs (%d seeds), %d failures" % (target, len(inputs), len(items), bad))
        crashes += bad
    return 1 if crashes else 0


if __name__ == "__main__":
    sys.exit(main())
