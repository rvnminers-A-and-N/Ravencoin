#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Write the mineable asset test vectors in src/test/data (docs/proposals/mineable-assets-format.md).

Usage: gen_mineable_vectors.py OUTPUT_DIRECTORY
"""

import json
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "test", "functional"))
from test_framework.mineable import COIN, p2pkh, payload, push, registration_script, transfer_suffix  # noqa: E402

IPFS = "QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E"
TXID = "00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f"
MAX = 21000000000 * COIN


def valid():
    cases = [
        ("issue #1120 option 3", "&MYCORPCOIN", 21000000 * COIN, 1000 * COIN, 60, 0, 0, ""),
        ("with a fund share", "&MYCORPCOIN", 21000000 * COIN, 1000 * COIN, 60, 0, 50 * COIN, ""),
        ("sub-asset", "&MYCORPCOIN/GAME", 21000000 * COIN, 6000 * COIN, 60, 0, 0, ""),
        ("IPFS hash, 12-character name: 83-byte script, the default data carrier limit", "&MYCORPCOIN1", 21000000 * COIN, 1000 * COIN, 60, 0, 50 * COIN, IPFS),
        ("txid hash", "&MYCORPCOIN", 21000000 * COIN, 1000 * COIN, 60, 0, 50 * COIN, TXID),
        ("smallest", "&ABC", COIN, COIN, 1, 0, 0, ""),
        ("8 decimals, one base unit per block", "&ABC", COIN, 1, 10080, 8, 0, ""),
        ("largest: 21 billion, longest name, every field", "&ABCDEFGHIJKLMNOPQRSTUVWXYZ.123", MAX, MAX // 2, 10080, 8, MAX // 2 - 1, IPFS),
        ("longest sub-asset name, depth 3", "&ROOT/SUB.ONE/SUB_TWO/ABCDEFGHI", MAX, MAX, 10, 0, 0, TXID),
    ]
    out = []
    for comment, name, total, per_block, nth, units, fund, ipfs in cases:
        args = (name, total, per_block, nth, units, fund, ipfs)
        out.append({"comment": comment, "name": name, "total": total, "per_block": per_block, "nth_block": nth, "units": units,
                    "fund_amount": fund, "ipfs_hash": ipfs, "cost": max(500 * COIN, total // per_block * COIN),
                    "payload": payload(*args).hex(), "script": registration_script(*args).hex()})
    return out


def invalid():
    good = payload("&MYCOIN", 1000 * COIN, 100 * COIN, 5, 0, 10 * COIN)
    hashed = payload("&MYCOIN", 1000 * COIN, 100 * COIN, 5, 0, 10 * COIN, IPFS)
    malformed = "bad-mineable-payload"

    def script(data):
        return b"\x6a" + push(data)

    def patch(data, offset, new):
        return data[:offset] + new + data[offset + len(new):]

    def args(**kw):
        a = dict(name="&MYCOIN", total=1000 * COIN, per_block=100 * COIN, nth_block=5, units=0, fund_amount=10 * COIN)
        a.update(kw)
        return registration_script(**a)

    out = [
        ("magic only", script(b"MNBL"), malformed),
        ("version 0", script(patch(good, 4, b"\x00")), malformed),
        ("version 2", script(patch(good, 4, b"\x02")), malformed),
        ("unknown flag", script(patch(good, 5, b"\x02")), malformed),
        ("hash flag without a hash", script(patch(good, 5, b"\x01")), malformed),
        ("hash without the flag", script(patch(hashed, 5, b"\x00")), malformed),
        ("trailing byte", script(good + b"\x00"), malformed),
        ("truncated", script(good[:-1]), malformed),
        ("name length too long", script(patch(good, 33, b"\x08")), malformed),
        ("total above 2^63", script(patch(good, 6, struct.pack("<Q", 2**64 - 1))), malformed),
        ("total above 21 billion", script(patch(good, 6, struct.pack("<Q", MAX + 1))), malformed),
        ("units 9", script(patch(good, 32, b"\x09")), malformed),
        ("unknown hash type", script(patch(hashed, 41, b"\x55")), malformed),
        ("wrong hash length byte", script(patch(hashed, 42, b"\x1f")), malformed),
        ("push not minimal (OP_PUSHDATA1 for 41 bytes)", b"\x6a\x4c" + bytes([len(good)]) + good, malformed),
        ("push not minimal (OP_PUSHDATA2)", b"\x6a\x4d" + struct.pack("<H", len(hashed)) + hashed, malformed),
        ("second push", script(good) + b"\x01\x00", malformed),
        ("no &", args(name="MYCOIN"), "bad-mineable-name"),
        ("empty name", args(name=""), "bad-mineable-name"),
        ("owner name", args(name="&MYCOIN!"), "bad-mineable-name"),
        ("unique name", args(name="&MYCOIN#1"), "bad-mineable-name"),
        ("message channel name", args(name="&MYCOIN~CHAN"), "bad-mineable-name"),
        ("restricted name", args(name="&$MYCOIN"), "bad-mineable-name"),
        ("double &", args(name="&&MYCOIN"), "bad-mineable-name"),
        ("empty sub name", args(name="&MYCOIN/"), "bad-mineable-name"),
        ("sub name starting with punctuation", args(name="&MYCOIN/.A"), "bad-mineable-name"),
        ("lower case", args(name="&mycoin"), "bad-mineable-name"),
        ("root too short", args(name="&AB"), "bad-mineable-name"),
        ("32-character name", args(name="&" + "A" * 31), "bad-mineable-name"),
        ("reserved name", args(name="&RAVENCOIN"), "bad-mineable-name"),
        ("total 0", args(total=0), "bad-mineable-amounts"),
        ("total below 1 unit", args(total=COIN // 2, per_block=COIN // 2, units=8, fund_amount=0), "bad-mineable-amounts"),
        ("per_block 0", args(per_block=0), "bad-mineable-amounts"),
        ("per_block above total", args(per_block=2000 * COIN), "bad-mineable-amounts"),
        ("not a multiple", args(per_block=300 * COIN), "bad-mineable-total-not-multiple-of-per-block"),
        ("finer than units", args(total=COIN, per_block=COIN // 2, fund_amount=0), "bad-mineable-amount-units"),
        ("fund equal to per_block", args(fund_amount=100 * COIN), "bad-mineable-fund-amount"),
        ("nth_block 0", args(nth_block=0), "bad-mineable-interval"),
        ("nth_block 10081", args(nth_block=10081), "bad-mineable-interval"),
    ]
    return [[c, s.hex(), e] for c, s, e in out]


def coinbase(payouts_matured, payouts_claimed):
    """The first one is the example in docs/proposals/mineable-assets-pools.md"""
    height = 5000000
    pool, owner = bytes.fromhex("11" * 20), bytes.fromhex("22" * 20)
    name = "&MYCORPCOIN"
    per_block, fund = 1000 * COIN, 50 * COIN
    backlog = payouts_matured - payouts_claimed
    payouts = min(backlog, 10)
    miner_amount, fund_amount, value = payouts * (per_block - fund), payouts * fund, 1250 * COIN
    script_sig = push(struct.pack("<i", height)[:3]) + push(b"pool")
    outs = [(value, p2pkh(pool)),
            (0, p2pkh(pool) + transfer_suffix(name, miner_amount)),
            (0, p2pkh(owner) + transfer_suffix(name, fund_amount))]
    tx = struct.pack("<i", 2) + b"\x01" + b"\x00" * 32 + b"\xff" * 4 + bytes([len(script_sig)]) + script_sig + b"\xff" * 4
    tx += bytes([len(outs)]) + b"".join(struct.pack("<q", v) + bytes([len(s)]) + s for v, s in outs) + struct.pack("<I", 0)
    return {"height": height, "start_height": height - 60 * payouts_matured, "name": name, "total": 21000000 * COIN,
            "per_block": per_block, "nth_block": 60, "units": 0, "fund_amount": fund, "payouts_claimed": payouts_claimed,
            "backlog": backlog, "claim_payouts": payouts, "miner_script": outs[0][1].hex(), "owner_script": p2pkh(owner).hex(),
            "miner_script_suffix": transfer_suffix(name, miner_amount).hex(), "fund_script": outs[2][1].hex(), "coinbase": tx.hex()}


def coinbases():
    return [coinbase(1, 0), coinbase(25, 3), coinbase(21000, 20996)]


if __name__ == "__main__":
    for base, data in (("valid", valid()), ("invalid", invalid()), ("coinbase", coinbases())):
        with open(os.path.join(sys.argv[1], "mineable_%s.json" % base), "w") as f:
            f.write("[\n" + ",\n".join(json.dumps(x) for x in data) + "\n]\n")
