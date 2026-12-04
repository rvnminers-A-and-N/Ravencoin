#!/usr/bin/env python3
# Copyright (c) 2017-2021 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test vectors for vote tokens (doc/vote-tokens.md), written without any code of the node.

Writes src/test/data/vote_token_vectors.json, the same file on Ravencoin and Evrmore:
  python3 contrib/assetvote/gen_vote_token_vectors.py > src/test/data/vote_token_vectors.json
"""

import hashlib
import json
import struct

MAX_MONEY = 21000000000 * 10**8
COIN = 10**8


def hash160(b):
    return hashlib.new("ripemd160", hashlib.sha256(b).digest()).digest()


def p2pkh(h):
    return b"\x76\xa9\x14" + h + b"\x88\xac"


def sstr(s):
    b = s.encode()
    return bytes([len(b)]) + b


def payload(name, source, options, units=0, num=1, den=1, snapshot=0, end=50000, quorum=1000, threshold=5000,
            ipfs=None, txid=None, link=None, version=1, flags=None):
    f = 0
    tail = b""
    if ipfs is not None:
        f |= 1
        tail += b"\x12\x20" + ipfs
    elif txid is not None:
        f |= 1
        tail += b"\x54\x20" + txid
    if link is not None:
        f |= 2
    if flags is not None:
        f = flags
    d = b"VTKN" + bytes([version, f, options, units]) + struct.pack("<IIIIHH", num, den, snapshot, end, quorum, threshold)
    d += sstr(name) + sstr(source) + tail
    if link is not None:
        d += link
    return d


def script(p):
    if len(p) <= 75:
        return b"\x6a" + bytes([len(p)]) + p
    return b"\x6a\x4c" + bytes([len(p)]) + p


def tally(name, option):
    return p2pkh(hash160(b"VOTETALLY" + sstr(name) + bytes([option])))


def rights_value(credited, num, den, units):
    if credited <= 0:
        return 0
    v = min(credited * num // den, MAX_MONEY)
    step = 10 ** (8 - units)
    return v - v % step


H32 = bytes(range(32))
L32 = bytes(range(100, 132))

valid = []


def V(comment, **kw):
    p = payload(**kw)
    fields = {k: (v.hex() if isinstance(v, bytes) else v) for k, v in kw.items()}
    valid.append({"comment": comment, "fields": fields, "payload": p.hex(), "script": script(p).hex()})


V("example of the spec: ACME^BOARD on ACME, 3 options", name="ACME^BOARD", source="ACME", options=3)
V("one option, units 8, ratio 3:2, snapshot given", name="ACME^YES", source="ACME", options=1, units=8, num=3, den=2, snapshot=1000, end=2000)
V("restricted source", name="BANK^AGM2027", source="$BANK", options=2, end=60000)
V("every unique of ART", name="ART^CURATOR", source="ART#", options=15, quorum=0, threshold=10000)
V("mineable source", name="GOLD^FEE", source="&GOLD", options=2)
V("sub-asset source", name="ACME/EU^VOTE", source="ACME/EU", options=4)
V("with an IPFS document", name="ACME^IPFS", source="ACME", options=2, ipfs=H32)
V("with a txid document", name="ACME^TXID", source="ACME", options=2, txid=H32)
V("with a phase-1 link", name="ACME^LINK", source="ACME", options=2, link=L32)
V("longest: 31-byte name and source, hash and link (OP_PUSHDATA1)", name="ABCDEFGHIJKLMNOPQRSTUVWXYZ^1234", source="ABCDEFGHIJKLMNOPQRSTUVWXYZ",
  options=15, ipfs=H32, link=L32)
V("part with dots and underscores", name="ACME^A.B_C", source="ACME", options=2)
V("largest ratio fields", name="ACME^R", source="ACME", options=2, num=0xffffffff, den=0xffffffff)
V("end height at 2^31 - 1", name="ACME^END", source="ACME", options=2, end=0x7fffffff)

invalid = []


def I(comment, reason, p):
    invalid.append({"comment": comment, "payload": p.hex(), "reject": reason})


ok = payload("ACME^BOARD", "ACME", 3)
I("version 2", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, version=2))
I("unknown flag bit 2", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, flags=4))
I("flag says hash, none there", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, flags=1))
I("zero options", "bad-vote-payload", payload("ACME^BOARD", "ACME", 0))
I("16 options", "bad-vote-payload", payload("ACME^BOARD", "ACME", 16))
I("units 9", "bad-vote-units", payload("ACME^BOARD", "ACME", 3, units=9))
I("numerator 0", "bad-vote-ratio", payload("ACME^BOARD", "ACME", 3, num=0))
I("denominator 0", "bad-vote-ratio", payload("ACME^BOARD", "ACME", 3, den=0))
I("quorum above 10000", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, quorum=10001))
I("threshold above 10000", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, threshold=10001))
I("end 0", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, end=0))
I("end 2^31", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, end=0x80000000))
I("one byte missing", "bad-vote-payload", ok[:-1])
I("one byte more", "bad-vote-payload", ok + b"\x00")
I("wrong magic", "bad-vote-payload", b"VTKM" + ok[4:])
I("name is not a vote name", "bad-vote-name", payload("ACME", "ACME", 3))
I("name base differs from the source", "bad-vote-name", payload("ACMF^BOARD", "ACME", 3))
I("source is a vote name", "bad-vote-source", payload("ACME^BOARD", "ACME^X", 3))
I("source is an owner token", "bad-vote-source", payload("ACME^BOARD", "ACME!", 3))
I("source is a qualifier", "bad-vote-source", payload("KYC^BOARD", "#KYC", 3))
I("source is a vault asset (reserved)", "bad-vote-source", payload("ACME^BOARD", "^ACME", 3))
I("restricted source on a sub-asset", "bad-vote-source", payload("ACME/EU^X", "$ACME/EU", 3))
I("reserved root", "bad-vote-name", payload("RVN^BOARD", "RVN", 3))
I("lower case part", "bad-vote-name", payload("ACME^board", "ACME", 3))
I("name longer than 31 bytes", "bad-vote-name", payload("ABCDEFGHIJKLMNOPQRSTUVWXYZ^12345", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", 3))
I("link of zeros", "bad-vote-payload", payload("ACME^BOARD", "ACME", 3, link=bytes(32)))
I("hash field with another type byte", "bad-vote-payload",
  payload("ACME^BOARD", "ACME", 3, flags=1)[:] + b"\x13\x20" + H32)

tallies = []
for name, opts in (("ACME^BOARD", 3), ("ART^CURATOR", 2), ("ABCDEFGHIJKLMNOPQRSTUVWXYZ^1234", 1)):
    for i in range(opts):
        t = tally(name, i)
        tallies.append({"name": name, "option": i, "hash160": t[3:23].hex(), "script": t.hex()})

rights = []
for c, n, d, u in ((5 * COIN, 1, 1, 0), (5 * COIN + 1, 1, 1, 0), (5 * COIN + 1, 1, 1, 8), (7 * COIN, 3, 2, 0), (7 * COIN, 3, 2, 8),
                   (1, 1, 2, 8), (MAX_MONEY, 0xffffffff, 1, 8), (MAX_MONEY, 1, 0xffffffff, 8), (123456789, 2, 3, 4), (0, 1, 1, 8),
                   (COIN, 100, 1, 2), (MAX_MONEY, 1, 1, 0)):
    rights.append({"credited": c, "num": n, "den": d, "units": u, "value": rights_value(c, n, d, u)})

# Claim allocation: holders in input order take min(available, remaining)
claims = []


def C(comment, num, den, units, rows, inputs, minted, expect=None, reject=None):
    left = minted
    after = {h: dict(r) for h, r in rows.items()}
    for h in inputs:
        if left <= 0:
            break
        r = after.get(h)
        if r is None:
            continue
        avail = rights_value(r["credited"], num, den, units) - r["claimed"]
        if avail <= 0:
            continue
        take = min(avail, left)
        r["claimed"] += take
        left -= take
    step = 10 ** (8 - units)
    if reject is None:
        if minted % step:
            reject = "bad-vote-claim-amount"
        elif left > 0:
            reject = "bad-vote-claim-exceeds-rights"
    entry = {"comment": comment, "num": num, "den": den, "units": units, "rights": rows, "inputs": inputs, "minted": minted}
    if reject:
        entry["reject"] = reject
    else:
        entry["after"] = after
    claims.append(entry)


A, B, Cc = "a", "b", "c"
C("one holder, all of it", 1, 1, 0, {A: {"credited": 5 * COIN, "claimed": 0}}, [A], 5 * COIN)
C("one holder, part", 1, 1, 0, {A: {"credited": 5 * COIN, "claimed": 0}}, [A], 2 * COIN)
C("one holder, too much", 1, 1, 0, {A: {"credited": 5 * COIN, "claimed": 0}}, [A], 6 * COIN)
C("two holders, first one first", 1, 1, 0, {A: {"credited": 2 * COIN, "claimed": 0}, B: {"credited": 3 * COIN, "claimed": 0}}, [A, B], 4 * COIN)
C("two holders, other order", 1, 1, 0, {A: {"credited": 2 * COIN, "claimed": 0}, B: {"credited": 3 * COIN, "claimed": 0}}, [B, A], 4 * COIN)
C("a stranger in the inputs adds nothing", 1, 1, 0, {A: {"credited": 2 * COIN, "claimed": 0}}, [Cc, A], 2 * COIN)
C("already claimed in part", 1, 1, 0, {A: {"credited": 5 * COIN, "claimed": 4 * COIN}}, [A], 2 * COIN)
C("ratio 3:2, units 8", 3, 2, 8, {A: {"credited": 5 * COIN + 1, "claimed": 0}}, [A], 750000001)
C("ratio 3:2, units 8, one more", 3, 2, 8, {A: {"credited": 5 * COIN + 1, "claimed": 0}}, [A], 750000002)
C("units 0: amount not whole", 1, 1, 0, {A: {"credited": 5 * COIN, "claimed": 0}}, [A], COIN + 1)
C("no rights at all", 1, 1, 0, {}, [A], COIN)

out = {
    "spec": "vote_tokens", "layout": 1,
    "comment": "doc/vote-tokens.md; written by contrib/assetvote/gen_vote_token_vectors.py",
    "burn_addresses": {"rvn": "RXissueVoteTokenXXXXXXXXXXXXU53xFL", "evr": "EXissueVoteTokenXXXXXXXXXXXXVythgd",
                       "test": "n1issueVoteTokenXXXXXXXXXXXXXYLbuR"},
    "payload_valid": valid, "payload_invalid": invalid, "tally": tallies, "rights": rights, "claims": claims,
}
print(json.dumps(out, indent=1))
