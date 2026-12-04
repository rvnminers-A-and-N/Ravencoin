#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Writes src/test/data/asset_vote_vectors.json. The file is the same on Ravencoin and Evrmore."""

import base64
import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import assetvote as av  # noqa: E402

C = av.Chain("rvn", "regtest")
TXID = av.sha256(b"proposal").hex()
SNAP = av.sha256(b"snapshot").hex()
BLOCK = av.sha256(b"block").hex()
GENESIS = av.sha256(b"genesis").hex()
DOC = av.sha256(b"document").hex()


def key(n):
    k = int.from_bytes(av.sha256(b"key%d" % n), "big") % av.N
    q = av.ec_mul(k, av.G)
    return k, bytes([2 + (q[1] & 1)]) + q[0].to_bytes(32, "big")


def key_address(n):
    return av.b58check(b"\x6f" + av.hash160(key(n)[1]))


def sign(n, message, magic):
    k, pub = key(n)
    m, g = message.encode(), magic.encode()
    z = int.from_bytes(av.sha256(av.sha256(av.compact_size(len(g)) + g + av.compact_size(len(m)) + m)), "big")
    nonce = int.from_bytes(av.sha256(b"nonce" + bytes([n]) + message.encode() + magic.encode()), "big") % av.N
    r = av.ec_mul(nonce, av.G)
    s = pow(nonce, av.N - 2, av.N) * (z + r[0] * k) % av.N
    rec = r[1] & 1
    if s > av.N // 2:
        s, rec = av.N - s, rec ^ 1
    sig = base64.b64encode(bytes([31 + rec]) + r[0].to_bytes(32, "big") + s.to_bytes(32, "big")).decode()
    assert av.recover_key_hash(message, sig, magic) == av.hash160(pub)
    return sig


def prop(**kw):
    p = {"asset_name": "VOTECO", "options": 2, "method": "single", "ballots": "chain", "snapshot_height": 1000, "end_height": 50000,
         "quorum": 2000, "threshold": 5000, "document_hash": DOC}
    p.update(kw)
    return p


def payloads():
    out = []

    def add(name, payload, script=None):
        script = av.vote_script(payload) if script is None else script
        p, b = av.decode_proposal(av.vote_payload(script)), av.decode_ballot(av.vote_payload(script))
        out.append({"name": name, "script": script.hex(), "proposal": p, "ballot": b})

    good = av.encode_proposal(prop())
    add("proposal", good)
    add("largest proposal", av.encode_proposal(prop(asset_name="A" * 30, options=16, method="approval", ballots="signed", quorum=10000, threshold=10000)))
    add("80 bytes, restricted name", av.encode_proposal(prop(asset_name="$" + "A" * 30)))
    add("81 bytes", av.encode_proposal(prop(asset_name="$" + "A" * 31)))
    add("sub asset", av.encode_proposal(prop(asset_name="VOTECO/BOARD")))
    add("unique assets of a root", av.encode_proposal(prop(asset_name="VOTECO#")))
    add("qualifier", av.encode_proposal(prop(asset_name="#MEMBER")))
    add("version 2", av.encode_proposal(prop(version=2)))
    add("bad version", good[:2] + b"\x03" + good[3:])
    add("version 0", good[:2] + b"\x00" + good[3:])
    add("unknown type", good[:3] + b"\x03" + good[4:])
    add("flag bit 6", good[:4] + bytes([good[4] | 0x40]) + good[5:])
    add("one option", good[:4] + b"\x00" + good[5:])
    add("no name", good[:49])
    add("quorum over 10000", av.encode_proposal(prop(quorum=10001)))
    add("threshold over 10000", av.encode_proposal(prop(threshold=10001)))
    add("end at snapshot", av.encode_proposal(prop(end_height=1000)))
    add("snapshot 0", av.encode_proposal(prop(snapshot_height=0)))
    add("end over 31 bits", av.encode_proposal(prop(end_height=0x80000000)))
    add("wrong magic", b"AW" + good[2:])
    add("not minimal", good, b"\x6a\x4d" + struct.pack("<H", len(good)) + good)
    add("two pushes", good, av.vote_script(good) + b"\x01\x00")
    add("no OP_RETURN", good, av.push(good))
    ballot = av.encode_ballot(TXID, SNAP, 1)
    add("ballot", ballot)
    add("ballot abstain", av.encode_ballot(TXID, SNAP, 0xffff))
    add("ballot too long", ballot + b"\x00")
    add("ballot too short", ballot[:-1])
    add("ballot version 2", av.encode_ballot(TXID, SNAP, 1, 2))
    add("ballot version 3", ballot[:2] + b"\x03" + ballot[3:])
    return out


def scripts():
    out = {}
    p2pkh = b"\x76\xa9\x14" + bytes(range(20)) + b"\x88\xac"
    p2sh = b"\xa9\x14" + bytes(range(20, 40)) + b"\x87"
    odd = b"\x76\xa9\x14" + bytes(range(20)) + b"\x87\x77"
    for name in ("rvn", "evr"):
        chain = av.Chain(name, "regtest")
        rows = []

        def add(label, script, v2=False, version=1):
            a = chain.asset(script, v2, version)
            h = chain.script_holder(script, v2, version)
            row = {"name": label, "script": script.hex(), "holder": chain.address(h) if h else None,
                   "asset": a[1] if a else None, "amount": a[2] if a else None}
            if v2:
                row["assets_v2"] = True  # the output was made in a block with assets_v2
            if version != 1:
                row["version"] = version  # the payload version of the vote that reads it
            rows.append(row)

        def asset(base, letter, data):
            return base + b"\xc0" + av.push(chain.marker + letter + data) + b"\x75"
        t = b"\x06VOTECO" + struct.pack("<q", 12345678900)
        add("coin p2pkh", p2pkh)
        add("coin p2sh", p2sh)
        add("transfer", asset(p2pkh, b"t", t))
        add("transfer p2sh", asset(p2sh, b"t", t))
        add("transfer with message and expiry", asset(p2pkh, b"t", b"\x1e" + b"A" * 30 + struct.pack("<q", 1) + b"\x12\x20" + b"\x05" * 32 + struct.pack("<q", 99)))
        add("issue", asset(p2pkh, b"q", t + b"\x08\x01\x00"))
        add("owner", asset(p2pkh, b"o", b"\x07VOTECO!"))
        add("reissue", asset(p2pkh, b"r", t + b"\x08\x01"))
        add("other base", asset(odd, b"t", t))
        add("unknown letter", asset(p2pkh, b"x", t))
        add("cut off", asset(p2pkh, b"t", t)[:30])
        add("no amount", asset(p2pkh, b"t", b"\x06VOTECO"))
        add("negative", asset(p2pkh, b"t", b"\x06VOTECO" + struct.pack("<q", -1)))
        add("other chain", p2pkh + b"\xc0" + av.push((b"evr" if name == "rvn" else b"rvn") + b"t" + t) + b"\x75")
        # The same bytes in a block with assets_v2, and its records Q (issue) and R (update)
        q = b"\x02\x01" + t + b"\x08"
        r = b"\x02\x01\x01" + t + b"\xff"
        add("v2 coin p2sh", p2sh, True)
        add("v2 transfer", asset(p2pkh, b"t", t), True)
        add("v2 transfer p2sh", asset(p2sh, b"t", t), True)
        add("v2 issue p2sh", asset(p2sh, b"q", t + b"\x08\x01\x00"), True)
        add("v2 owner p2sh", asset(p2sh, b"o", b"\x07VOTECO!"), True)
        add("v2 reissue p2sh", asset(p2sh, b"r", t + b"\x08\x01"), True)
        add("v2 other base", asset(odd, b"t", t), True)
        add("issue Q without assets_v2", asset(p2pkh, b"Q", q))
        add("update R without assets_v2", asset(p2pkh, b"R", r))
        add("v2 issue Q", asset(p2pkh, b"Q", q), True)
        add("v2 issue Q p2sh", asset(p2sh, b"Q", q), True)
        add("v2 issue Q with hashes", asset(p2pkh, b"Q", b"\x02\x19" + t + b"\x08" + b"\x12\x20" + b"\x05" * 32 + b"\x54\x20" + b"\x06" * 32), True)
        add("v2 update R", asset(p2pkh, b"R", r), True)
        add("v2 update R p2sh", asset(p2sh, b"R", r), True)
        add("v2 update R other base", asset(odd, b"R", r), True)
        add("v2 update R, metadata only", asset(p2pkh, b"R", b"\x02\x02\x08\x06VOTECO" + struct.pack("<q", 0) + b"\xff" + b"\x12\x20" + b"\x05" * 32), True)
        add("v2 issue Q, version 3", asset(p2pkh, b"Q", b"\x03\x01" + t + b"\x08"), True)
        add("v2 update R, version 1", asset(p2pkh, b"R", b"\x01\x01\x01" + t + b"\xff"), True)
        add("v2 issue Q cut off", asset(p2pkh, b"Q", b"\x02\x01\x06VOTECO"), True)
        add("v2 issue Q negative", asset(p2pkh, b"Q", b"\x02\x01\x06VOTECO" + struct.pack("<q", -1) + b"\x08"), True)
        add("v2 unknown letter", asset(p2pkh, b"X", q), True)
        # Token-controlled (P2AH): a holder for a vote of version 2, of an output made with assets_v2
        add("p2ah coin, version 1", odd, True)
        add("p2ah coin, version 2", odd, True, 2)
        add("p2ah coin before assets_v2, version 2", odd, False, 2)
        add("p2ah transfer, version 2", asset(odd, b"t", t), True, 2)
        add("p2ah transfer before assets_v2, version 2", asset(odd, b"t", t), False, 2)
        add("p2ah issue Q, version 2", asset(odd, b"Q", q), True, 2)
        add("p2ah update R, version 2", asset(odd, b"R", r), True, 2)
        add("p2ah owner, version 2", asset(odd, b"o", b"\x07VOTECO!"), True, 2)
        add("p2ah with more behind it, version 2", odd + b"\x51", True, 2)
        add("p2pkh transfer, version 2", asset(p2pkh, b"t", t), True, 2)
        add("p2sh transfer, version 2", asset(p2sh, b"t", t), True, 2)
        out[name] = rows
    return out


def inputs():
    der = bytes.fromhex("3006020101020101")
    pub = key(1)[1]
    redeem = b"\x51" + av.push(pub) + b"\x51\xae"
    rows = [
        ("p2pkh ALL", [der + b"\x01", pub], []),
        ("p2pkh NONE", [der + b"\x02", pub], []),
        ("p2pkh SINGLE", [der + b"\x03", pub], []),
        ("p2pkh ALL|ANYONECANPAY", [der + b"\x81", pub], []),
        ("undefined type 0", [der + b"\x00", pub], []),
        ("multisig ALL", [b"", der + b"\x01", der + b"\x01", redeem], []),
        ("multisig one SINGLE|ANYONECANPAY", [b"", der + b"\x01", der + b"\x83", redeem], []),
        ("no signature", [b"secret", redeem], []),
        ("empty", [], []),
        ("witness ALL", [b"\x00\x20" + b"\x07" * 32], [b"", der + b"\x01", redeem]),
        ("witness NONE", [b"\x00\x20" + b"\x07" * 32], [b"", der + b"\x02", redeem]),
        ("bad DER is no signature", [b"\x30\x07" + der[2:] + b"\x01", pub], []),
    ]
    out = []
    for name, items, witness in rows:
        script = b"".join(av.push(i) if i else b"\x00" for i in items)
        out.append({"name": name, "scriptSig": script.hex(), "witness": [w.hex() for w in witness], "signed": av.signed_all(script, witness)})
    script = av.push(der + b"\x01") + b"\x76"
    out.append({"name": "not push only", "scriptSig": script.hex(), "witness": [], "signed": av.signed_all(script, [])})
    return out


def freezes():
    def data(name, flag):
        return av.push(bytes([len(name)]) + name.encode() + bytes([flag]))
    who = bytes(range(20))
    rows = []

    def add(label, script, v2=False):
        f = av.freeze(script, v2)
        row = {"name": label, "script": script.hex(), "asset": f[1] if f else None, "freeze": f[2] if f else None,
               "holder": C.address(f[0]) if f and f[0] is not None else None}
        if v2:
            row["assets_v2"] = True  # the output is in a block with assets_v2
        rows.append(row)
    add("freeze", b"\xc0\x14" + who + data("$VOTECO", 1))
    add("unfreeze", b"\xc0\x14" + who + data("$VOTECO", 0))
    add("longest name", b"\xc0\x14" + who + data("$" + "A" * 30, 1))
    add("global freeze", b"\xc0\x50\x50" + data("$VOTECO", 1))
    add("global unfreeze", b"\xc0\x50\x50" + data("$VOTECO", 0))
    add("tag", b"\xc0\x14" + who + data("#MEMBER", 1))
    add("bad flag", b"\xc0\x14" + who + data("$VOTECO", 2))
    add("cut off", b"\xc0\x14" + who + data("$VOTECO", 1)[:-1])
    add("verifier", b"\xc0\x50" + av.push(b"\x07#MEMBER"))
    add("typed form of assets_v2", b"\xc0\x15\x02" + who + data("$VOTECO", 1))
    add("empty", b"")
    add("v2 freeze of a key hash", b"\xc0\x14" + who + data("$VOTECO", 1), True)
    add("v2 freeze of a script hash", b"\xc0\x15\x02" + who + data("$VOTECO", 1), True)
    add("v2 unfreeze of a script hash", b"\xc0\x15\x02" + who + data("$VOTECO", 0), True)
    add("v2 freeze of a token-controlled address", b"\xc0\x15\x03" + who + data("$VOTECO", 1), True)
    add("v2 typed form, key hash type", b"\xc0\x15\x01" + who + data("$VOTECO", 1), True)
    add("v2 typed form, 32 bytes", b"\xc0\x21\x04" + bytes(range(32)) + data("$VOTECO", 1), True)
    add("v2 tag of a script hash", b"\xc0\x15\x02" + who + data("#MEMBER", 1), True)
    add("v2 global freeze", b"\xc0\x50\x50" + data("$VOTECO", 1), True)
    return rows


def freeze_history():
    """Changes per block as consensus lets them through, and the state after each block"""
    keys = [C.address((av.KEY, av.sha256(b"frozen%d" % i)[:20])) for i in range(6)] + [None]
    state, blocks, seed = {k: False for k in keys}, [], b"history"
    for _ in range(60):
        seed = av.sha256(seed)
        changes = []
        for i, k in enumerate(keys):
            if seed[i] < 80:
                changes += [[k, not state[k]]] * (1 + seed[i] % 2)
        for k, flag in changes:
            state[k] = flag
        blocks.append({"changes": changes, "frozen": sorted(k for k in keys[:-1] if state[k]), "global": state[None]})
    return blocks


def signed():
    out = {}
    redeem = b"\x52" + b"".join(av.push(key(n)[1]) for n in (1, 2, 3)) + b"\x53\xae"
    msaddr = av.b58check(b"\xc4" + av.hash160(redeem))
    for name in ("rvn", "evr"):
        chain = av.Chain(name, "regtest")
        rows = []

        def msg(addr, choice, seq, txid=TXID, snap=SNAP):
            return av.ballot_message(txid, snap, addr, choice, seq)

        def add(label, b):
            rows.append({"name": label, "ballot": b, "error": av.verify_signed(chain, b, TXID, SNAP)[1]})

        def ms(label, signers, choice=0, seq=0, addr=msaddr, script=redeem):
            add(label, {"address": addr, "choice": choice, "sequence": seq, "redeem_script": script.hex(),
                        "signatures": [sign(n, msg(addr, choice, seq), chain.magic) for n in signers]})
        a = key_address(1)
        add("key", {"address": a, "choice": 1, "sequence": 7, "signatures": [sign(1, msg(a, 1, 7), chain.magic)]})
        add("other key", {"address": a, "choice": 1, "sequence": 7, "signatures": [sign(2, msg(a, 1, 7), chain.magic)]})
        add("other choice", {"address": a, "choice": 0, "sequence": 7, "signatures": [sign(1, msg(a, 1, 7), chain.magic)]})
        add("other sequence", {"address": a, "choice": 1, "sequence": 8, "signatures": [sign(1, msg(a, 1, 7), chain.magic)]})
        add("other snapshot", {"address": a, "choice": 1, "sequence": 7, "signatures": [sign(1, msg(a, 1, 7, snap=BLOCK), chain.magic)]})
        add("other proposal", {"address": a, "choice": 1, "sequence": 7, "signatures": [sign(1, msg(a, 1, 7, txid=BLOCK), chain.magic)]})
        add("junk added", {"address": a, "choice": 1, "sequence": 7, "signatures": ["AAAA", sign(1, msg(a, 1, 7), chain.magic)]})
        add("not base64", {"address": a, "choice": 1, "sequence": 7, "signatures": ["!!"]})
        add("no signature", {"address": a, "choice": 1, "sequence": 7, "signatures": []})
        add("bad address", {"address": "nonsense", "choice": 1, "sequence": 7, "signatures": ["AAAA"]})
        ms("2 of 3", [1, 3])
        ms("3 of 3 keys", [1, 2, 3])
        ms("1 of 2 needed", [2])
        ms("same key twice", [2, 2])
        ms("foreign key", [1, 4])
        ms("wrong script", [1, 2], script=redeem[:-2] + b"\x54\xae")
        # A ballot for the key's own address must not count for the multisig
        add("key ballot reused", {"address": msaddr, "choice": 1, "sequence": 7, "redeem_script": redeem.hex(),
                                  "signatures": [sign(1, msg(a, 1, 7), chain.magic), sign(2, msg(key_address(2), 1, 7), chain.magic)]})
        twice = b"\x52" + av.push(key(1)[1]) * 2 + b"\x52\xae"
        ms("one key listed twice", [1], addr=av.b58check(b"\xc4" + av.hash160(twice)), script=twice)
        single = av.push(key(1)[1]) + b"\xac"
        ms("not multisig", [1], addr=av.b58check(b"\xc4" + av.hash160(single)), script=single)
        out[name] = rows
    return out


def tallies():
    out = []
    addr = [key_address(n) for n in range(6)]
    burn = "n1BurnXXXXXXXXXXXXXXXXXXXXXXU1qejP"

    def add(name, p, holders, votes, frozen=(), everything=False):
        h = {}
        for a, w in holders:
            h[C.holder(a) if a != "unknown" else None] = w
        vs = [[C.holder(a), c, i, None] for a, c, i in votes]
        t = av.count(C, p, h, vs, {C.holder(a) for a in frozen}, everything)
        rec = {"txid": TXID, "height": 990, "hash": BLOCK}
        text = av.tally_text(C, GENESIS, rec, p, SNAP, t)
        out.append({"name": name, "proposal": p, "height": 990, "holders": holders, "votes": votes, "frozen": list(frozen), "global_freeze": everything, "status": [v[3] for v in vs],
                    "text": text, "hash": av.sha256(text.encode()).hex()})

    five = [[addr[0], 500], [addr[1], 300], [addr[2], 200], [addr[3], 100], [addr[4], 50]]
    add("simple majority", prop(), five, [[addr[0], 0, "a"], [addr[1], 1, "b"]])
    add("changed vote", prop(), five, [[addr[0], 0, "a"], [addr[1], 1, "b"], [addr[0], 1, "c"]])
    add("tie", prop(quorum=0), [[addr[0], 5], [addr[1], 5]], [[addr[0], 0, "a"], [addr[1], 1, "b"]])
    add("no votes", prop(quorum=0), five, [])
    add("abstain only", prop(quorum=0), five, [[addr[0], 0xffff, "a"]])
    add("abstain makes the quorum", prop(quorum=5000), [[addr[0], 500], [addr[1], 1], [addr[2], 499]], [[addr[0], 0xffff, "a"], [addr[1], 0, "b"]])
    add("quorum exactly met", prop(quorum=5000), [[addr[0], 500], [addr[1], 500]], [[addr[0], 0, "a"]])
    add("quorum just missed", prop(quorum=5000), [[addr[0], 499], [addr[1], 501]], [[addr[0], 0, "a"]])
    add("threshold two thirds met", prop(threshold=6667, quorum=0), [[addr[0], 6667], [addr[1], 3333]], [[addr[0], 0, "a"], [addr[1], 1, "b"]])
    add("threshold two thirds missed", prop(threshold=6667, quorum=0), [[addr[0], 6666], [addr[1], 3334]], [[addr[0], 0, "a"], [addr[1], 1, "b"]])
    add("burned units do not vote or count", prop(quorum=10000), [[addr[0], 10], [burn, 90]], [[addr[0], 0, "a"], [burn, 1, "b"]])
    add("no known holder", prop(quorum=10000), [[addr[0], 10], ["unknown", 5]], [[addr[0], 0, "a"]])
    add("stranger", prop(quorum=0), [[addr[0], 10]], [[addr[5], 1, "a"], [addr[0], 0, "b"]])
    add("large amounts", prop(quorum=9999), [[addr[0], av.MAX_MONEY - 1], [addr[1], 1]], [[addr[0], 0, "a"], [addr[1], 1, "b"]])
    add("approval", prop(options=4, method="approval", quorum=0), five, [[addr[0], 0b0011, "a"], [addr[1], 0b0110, "b"], [addr[2], 0b1000, "c"], [addr[3], 0, "d"]])
    add("sixteen options", prop(options=16, method="approval", quorum=0), five, [[addr[0], 0xffff, "a"], [addr[1], 0x8000, "b"]])
    add("three options without majority", prop(options=3, quorum=0), [[addr[0], 40], [addr[1], 35], [addr[2], 25]], [[addr[0], 2, "a"], [addr[1], 1, "b"], [addr[2], 0, "c"]])
    add("frozen holder", prop(asset_name="$VOTECO", quorum=5000), five, [[addr[0], 1, "a"], [addr[1], 0, "b"], [addr[2], 0, "c"]], [addr[0], addr[5]])
    add("frozen units leave the quorum", prop(asset_name="$VOTECO", quorum=5000), [[addr[0], 10], [addr[1], 90]], [[addr[0], 0, "a"]], [addr[1]])
    add("frozen burn address counts once", prop(asset_name="$VOTECO"), [[addr[0], 10], [burn, 90]], [[addr[0], 0, "a"]], [burn])
    add("all frozen", prop(asset_name="$VOTECO", quorum=0), five, [[addr[0], 0, "a"]], [], True)
    # Version 2: a token-controlled address holds and votes; the first line of the text says 2
    auth = C.address((av.AUTH, bytes(range(20))))
    add("version 2, token-controlled holder", prop(version=2), [[addr[0], 500], [auth, 300], [addr[1], 100]], [[addr[0], 0, "a"], [auth, 1, "b"]])
    add("version 2, token-controlled holder frozen", prop(version=2, asset_name="$VOTECO"), [[addr[0], 500], [auth, 300]], [[addr[0], 0, "a"], [auth, 1, "b"]], [auth])
    return out


def main():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "test", "data", "asset_vote_vectors.json")
    data = {"txid": TXID, "snapshot": SNAP, "block": BLOCK, "genesis": GENESIS, "message": av.ballot_message(TXID, SNAP, key_address(1), 1, 7),
            "payloads": payloads(), "scripts": scripts(), "inputs": inputs(), "freezes": freezes(), "freeze_history": freeze_history(), "signed": signed(), "tallies": tallies()}
    with open(path, "w", encoding="utf8") as f:
        json.dump(data, f, indent=1)
        f.write("\n")
    print({k: len(v) if not isinstance(v, dict) else sum(map(len, v.values())) for k, v in data.items() if not isinstance(v, str)})


if __name__ == "__main__":
    main()
