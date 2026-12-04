#!/usr/bin/env python3
"""Test vectors for vault assets (vault-assets-spec.md), and an independent implementation of its arithmetic.

Writes tools/vault_assets_vectors.json (same file in both node branches, src/test/data/vault_assets_vectors.json).
Run: python3 -I gen_vault_assets_vectors.py [out.json]
Nothing here talks to a node; the unit tests of both nodes run the file and mark the vectors they checked.
"""
import hashlib
import json
import re
import struct
import sys

MAX_MONEY = 21_000_000_000 * 10**8
COIN = 10**8
RATE_SCALE = 10**9
MAX_RATE = 100_000_000
MAGIC = b"VLT"

OPS = {"mint": 1, "topup": 2, "melt": 3, "unmelt": 4, "remint": 5, "reserve": 6, "withdraw": 7, "execute": 8}
ACTIONS = {"unmelt": 1, "zero_remint": 2, "terms": 3, "withdraw": 4}
FLAG_HAS_METADATA = 0x20
STORED = 0x1f

RESERVED = {
    "rvn": {"RVN", "RAVEN", "RAVENCOIN"},
    "evr": {"RVN", "RAVEN", "RAVENCOIN", "EVR", "EVER", "EVRMORE", "EVERMORE", "EVRMORECOIN", "EVERMORECOIN",
            "EVRS", "EVERS", "EVRMORES", "EVERMORES", "EVRMORECOINS", "EVERMORECOINS"},
}


def part_ok(p, root):
    if root and not re.fullmatch(r"[A-Z0-9._]{3,}", p):
        return False
    if not root and not re.fullmatch(r"[A-Z0-9._]+", p):
        return False
    if re.search(r"[._]{2,}", p) or p[0] in "._" or p[-1] in "._":
        return False
    return True


def vault_name_ok(name, chain):
    if len(name) < 2 or name[0] != "^":
        return False
    base = name[1:]
    if len(base) > 30 or len(name) > 31:
        return False
    parts = base.split("/")
    if not part_ok(parts[0], True) or parts[0] in RESERVED[chain]:
        return False
    return all(part_ok(p, False) for p in parts[1:])


# ---------------------------------------------------------------------------------------------------------------- bytes

def s(b):
    return bytes([len(b)]) + b


def i64(x):
    return struct.pack("<q", x)


def u32(x):
    return struct.pack("<I", x)


def i32(x):
    return struct.pack("<i", x)


def u16(x):
    return struct.pack("<H", x)


def hash_field(h):
    """h: ("cidv0", 32 bytes) | ("txid", 32 bytes) | ("cidv1", 36 bytes value)"""
    kind, v = h
    if kind == "cidv0":
        return b"\x12\x20" + v
    if kind == "txid":
        return b"\x54\x20" + v
    return b"\x01\x24" + v


def terms_bytes(t):
    return u32(t["period"]) + i32(t["rate"]) + i64(t["fixed"]) + s(bytes.fromhex(t["interest_script"]))


def action_bytes(a):
    if a["type"] == "terms":
        return bytes([3]) + terms_bytes(a["terms"])
    return bytes([ACTIONS[a["type"]]]) + i64(a["amount"])


def encode(p):
    out = MAGIC + b"\x01" + bytes([OPS[p["op"]]]) + s(p["name"].encode())
    op = p["op"]
    if op == "mint":
        out += bytes([p["flags"], p["units"]]) + i64(p["amount"]) + i64(p["fund"]) + i64(p["reserve"])
        out += terms_bytes(p["terms"]) + u16(p["quorum_min"]) + u16(p["threshold_min"])
        if p["flags"] & FLAG_HAS_METADATA:
            out += hash_field(p["hash"])
    elif op in ("topup", "reserve"):
        out += i64(p["deposit"])
    elif op == "melt":
        out += i64(p["amount"]) + i64(p["payout"])
    elif op == "unmelt":
        out += i64(p["amount"]) + i64(p["deposit"])
    elif op == "remint":
        out += i64(p["amount"]) + i64(p["deposit"]) + bytes([p["flags"], p["units"]])
        if p["flags"] & FLAG_HAS_METADATA:
            out += hash_field(p["hash"])
    elif op == "withdraw":
        out += i64(p["amount"])
    elif op == "execute":
        out += bytes.fromhex(p["proposal"]) + action_bytes(p["action"]) + i64(p["deposit"])
    return out


def push_script(data):
    if len(data) <= 75:
        return b"\x6a" + bytes([len(data)]) + data
    return b"\x6a\x4c" + bytes([len(data)]) + data


def action_hash(name, a):
    pre = MAGIC + b"\x01\x08" + s(name.encode()) + action_bytes(a)
    return hashlib.sha256(pre).hexdigest()


# ---------------------------------------------------------------------------------------------------------- arithmetic

INT64_MAX = 2**63 - 1


def muldiv(a, b, c, up=False):
    r = (a * b + (c - 1 if up else 0)) // c
    return -1 if r > INT64_MAX else r


def face_down(u, fund, circ):
    if u <= 0 or circ <= 0:
        return 0
    if u >= circ:
        return fund
    return muldiv(u, fund, circ)


def face_up(u, fund, circ):
    if u <= 0 or circ <= 0:
        return 0
    return muldiv(u, fund, circ, True)


def next_change(st):
    circ = st["total"] - st["melted"]
    if circ <= 0:
        return 0
    r, f = st["rate"], st["fixed"]
    if r > 0 or f > 0:
        want = muldiv(st["fund"], r, RATE_SCALE) + f
        return min(want, st["reserve"])
    if r < 0 or f < 0:
        want = muldiv(st["fund"], -r, RATE_SCALE) - f
        return -min(want, st["fund"])
    return 0


def settle(st, h):
    st = dict(st)
    due = 0 if h <= st["start"] else (h - st["start"]) // st["period"]
    while st["settled"] < due:
        c = next_change(st)
        if c == 0:
            st["settled"] = due
            break
        st["fund"] += c
        st["reserve"] -= c
        st["settled"] += 1
    return st


def passed(yes, no, abstain, eligible, quorum, threshold):
    cast = yes + no + abstain
    if cast <= 0 or yes <= no or yes <= 0:
        return False
    if cast * 10000 < max(eligible, 0) * quorum:
        return False
    if yes * 10000 < (yes + no) * threshold:
        return False
    return True


# ------------------------------------------------------------------------------------------------------------ vectors

K = "76a914" + "11" * 20 + "88ac"
S = "a914" + "22" * 20 + "87"
A = "76a914" + "33" * 20 + "8777"
TXID = "ab" * 32


def mint(**kw):
    p = {"op": "mint", "name": "^ACME", "flags": 0x01, "units": 0, "amount": 1000 * COIN, "fund": 500 * COIN, "reserve": 0,
         "terms": {"period": 1440, "rate": 0, "fixed": 0, "interest_script": ""}, "quorum_min": 5000, "threshold_min": 5001}
    p.update(kw)
    return p


def groups():
    g = []
    n = 0

    def vid(prefix):
        nonlocal n
        n += 1
        return "%s-%03d" % (prefix, n)

    # VNAME
    vs = []
    n = 0
    names = ["^ACME", "^ACME/BONDS", "^ACME/A/B", "^A.B", "^ABC_DEF", "^" + "A" * 30, "^" + "A" * 31, "^AB", "^ACME!",
             "^ACME#T", "^ACME~C", "&^ACME", "$^ACME", "#^ACME", "^^ACME", "^ACME^X", "^.ACME", "^ACME.", "^AC..ME",
             "^acme", "^", "ACME", "^RVN", "^EVR", "^EVRMORES", "^RAVEN/X", "^ACME/", "^ACME//X", "^ACME/" + "B" * 25,
             "^ACME/" + "B" * 24, "^ACME/.B"]
    for name in names:
        for chain in ("rvn", "evr"):
            vs.append({"id": vid("VNAME"), "chain": chain, "input": {"name": name}, "expect": {"valid": vault_name_ok(name, chain)}})
    g.append({"group": "VNAME", "title": "vault names", "rules": ["VN-1", "VN-2"], "vectors": vs})

    # VPAY valid
    vs = []
    n = 0
    cid = bytes(range(32))
    valid = [
        mint(),
        mint(flags=0x1f | FLAG_HAS_METADATA, units=8, amount=1, fund=0, reserve=7, hash=("cidv0", cid),
             terms={"period": 60, "rate": 100_000_000, "fixed": 5, "interest_script": K}, quorum_min=1, threshold_min=10000),
        mint(name="^ACME/BONDS", flags=0x02, terms={"period": 525600, "rate": -100_000_000, "fixed": -MAX_MONEY, "interest_script": S}),
        mint(flags=0x00 | FLAG_HAS_METADATA, hash=("txid", bytes(range(32, 64))), terms={"period": 1440, "rate": 0, "fixed": 1, "interest_script": A}),
        mint(flags=FLAG_HAS_METADATA, hash=("cidv1", bytes([1, 0x55, 0x12, 0x20]) + cid)),
        {"op": "topup", "name": "^ACME", "deposit": 1},
        {"op": "topup", "name": "^ACME", "deposit": MAX_MONEY},
        {"op": "reserve", "name": "^ACME", "deposit": 10 * COIN},
        {"op": "melt", "name": "^ACME", "amount": 2 * COIN, "payout": COIN},
        {"op": "melt", "name": "^ACME", "amount": 1, "payout": 0},
        {"op": "unmelt", "name": "^ACME", "amount": COIN, "deposit": 50 * COIN},
        {"op": "remint", "name": "^ACME", "amount": 0, "deposit": 0, "flags": 0x00, "units": 0xff},
        {"op": "remint", "name": "^ACME", "amount": 5 * COIN, "deposit": 3 * COIN, "flags": 0x11 | FLAG_HAS_METADATA, "units": 4, "hash": ("cidv0", cid)},
        {"op": "withdraw", "name": "^ACME", "amount": 1},
        {"op": "execute", "name": "^ACME", "proposal": TXID, "action": {"type": "unmelt", "amount": COIN}, "deposit": 50 * COIN},
        {"op": "execute", "name": "^ACME", "proposal": TXID, "action": {"type": "zero_remint", "amount": 100 * COIN}, "deposit": 0},
        {"op": "execute", "name": "^ACME", "proposal": TXID, "action": {"type": "terms", "terms": {"period": 1440, "rate": -1000, "fixed": 0, "interest_script": K}}, "deposit": 0},
        {"op": "execute", "name": "^ACME", "proposal": TXID, "action": {"type": "withdraw", "amount": 7}, "deposit": 0},
    ]
    for p in valid:
        data = encode(p)
        fields = dict(p)
        if "hash" in fields:
            kind, v = fields["hash"]
            fields["hash"] = {"kind": kind, "hex": v.hex()}
        vs.append({"id": vid("VPAY"), "chain": "both", "input": {"script": push_script(data).hex(), "fields": fields},
                   "expect": {"valid": True, "deposit": deposit_of(p), "release": release_of(p), "created": created_of(p),
                              "melted": p["amount"] if p["op"] == "melt" else 0}})
    # VPAY invalid
    base = encode(mint())

    def bad(data, why, script=None):
        vs.append({"id": vid("VPAY"), "chain": "both", "comment": why,
                   "input": {"script": (script if script is not None else push_script(data)).hex()},
                   "expect": {"valid": False, "reject": "bad-vault-payload"}})

    bad(b"VLT\x02" + base[4:], "version 2")
    bad(base[:4] + b"\x09" + base[5:], "operation 9")
    bad(base[:4] + b"\x00" + base[5:], "operation 0")
    bad(base + b"\x00", "a byte after the last field")
    bad(base[:-1], "a byte short")
    bad(encode(mint(flags=0x40)), "flag bit 6")
    bad(encode(mint(flags=0x80)), "flag bit 7")
    bad(encode(mint(units=9)), "units 9")
    bad(encode(mint(amount=-1)), "negative amount")
    bad(encode(mint(fund=MAX_MONEY + 1)), "fund above MAX_MONEY")
    bad(encode(mint(terms={"period": 59, "rate": 0, "fixed": 0, "interest_script": ""})), "period 59")
    bad(encode(mint(terms={"period": 525601, "rate": 0, "fixed": 0, "interest_script": ""})), "period 525601")
    bad(encode(mint(terms={"period": 1440, "rate": 100_000_001, "fixed": 0, "interest_script": K})), "rate above 10%")
    bad(encode(mint(terms={"period": 1440, "rate": -100_000_001, "fixed": 0, "interest_script": K})), "rate below -10%")
    bad(encode(mint(terms={"period": 1440, "rate": 5, "fixed": -1, "interest_script": K})), "rate and fixed of opposite signs")
    bad(encode(mint(terms={"period": 1440, "rate": 5, "fixed": 0, "interest_script": ""})), "interest without an interest script")
    bad(encode(mint(terms={"period": 1440, "rate": 0, "fixed": 0, "interest_script": K})), "an interest script without interest")
    bad(encode(mint(terms={"period": 1440, "rate": 5, "fixed": 0, "interest_script": K + "00"})), "interest script not a base")
    bad(encode(mint(quorum_min=0)), "quorum_min 0")
    bad(encode(mint(threshold_min=5000)), "threshold_min 5000")
    bad(encode(mint(threshold_min=10001)), "threshold_min 10001")
    bad(encode(mint(name="^AB")), "name too short")
    bad(encode(mint(name="ACME")), "name without ^")
    d = encode(mint())  # the flags byte follows magic, version, op and str("^ACME"): offset 11
    bad(d[:11] + bytes([d[11] | FLAG_HAS_METADATA]) + d[12:], "hash flag without a hash")
    bad(encode(mint())[:-4] + b"\x00\x00\x00\x00", "quorum_min and threshold_min 0")
    bad(encode({"op": "remint", "name": "^ACME", "amount": 0, "deposit": 0, "flags": 0, "units": 9}), "remint units 9")
    bad(encode({"op": "execute", "name": "^ACME", "proposal": TXID, "action": {"type": "unmelt", "amount": 0}, "deposit": 0}), "action amount 0")
    bad(encode({"op": "execute", "name": "^ACME", "proposal": TXID, "action": {"type": "unmelt", "amount": 1}, "deposit": 0})[:-9] + b"\x05" + i64(1) + i64(0), "action type 5")
    d = encode({"op": "topup", "name": "^ACME", "deposit": 1})
    bad(d, "push not minimal", script=b"\x6a\x4c" + bytes([len(d)]) + d)
    bad(d, "two pushes", script=push_script(d) + b"\x00")
    g.append({"group": "VPAY", "title": "payload encoding", "rules": ["VP-1", "VP-3", "VP-4"], "vectors": vs})

    # VFACE
    vs = []
    n = 0
    cases = [(1, 500 * COIN, 1000 * COIN), (1000 * COIN, 500 * COIN, 1000 * COIN), (999 * COIN, 500 * COIN, 1000 * COIN),
             (1, 4 * COIN, 12), (5, 4 * COIN, 12), (11, 4, 12), (1, 0, 12), (12, 4, 12), (0, 4, 12), (1, 1, 3),
             (MAX_MONEY, MAX_MONEY, MAX_MONEY), (MAX_MONEY - 1, MAX_MONEY, MAX_MONEY), (1, MAX_MONEY, MAX_MONEY),
             (MAX_MONEY, MAX_MONEY, 1), (2**32, 2**32, 3), (2**40, 2**40 + 1, 7), (3, 10, 0), (MAX_MONEY // 2, MAX_MONEY, 2),
             (12345678901, 98765432109876, 3333333333333)]
    for u, fund, circ in cases:
        vs.append({"id": vid("VFACE"), "chain": "both", "input": {"units_amount": u, "fund": fund, "circulating": circ},
                   "expect": {"down": face_down(u, fund, circ), "up": face_up(u, fund, circ)}})
    g.append({"group": "VFACE", "title": "face value and rounding", "rules": ["VR-1", "VR-3"], "vectors": vs})

    # VSETTLE
    vs = []
    n = 0

    def st(**kw):
        d = {"total": 1000 * COIN, "melted": 0, "fund": 1000 * COIN, "reserve": 100 * COIN, "period": 1440, "rate": 0,
             "fixed": 0, "start": 100, "settled": 0}
        d.update(kw)
        return d

    scases = [
        (st(rate=1_000_000), 100), (st(rate=1_000_000), 1539), (st(rate=1_000_000), 1540), (st(rate=1_000_000), 100 + 1440 * 10),
        (st(rate=1_000_000, reserve=25 * COIN), 100 + 1440 * 40), (st(rate=100_000_000), 100 + 1440 * 3),
        (st(fixed=COIN), 100 + 1440 * 5), (st(fixed=COIN, reserve=3 * COIN + 1), 100 + 1440 * 5),
        (st(rate=1_000_000, fixed=COIN), 100 + 1440 * 7), (st(rate=-1_000_000), 100 + 1440 * 10),
        (st(rate=-100_000_000), 100 + 1440 * 100), (st(fixed=-7 * COIN, fund=20 * COIN), 100 + 1440 * 5),
        (st(rate=-1, fund=999), 100 + 1440 * 5), (st(rate=1, fund=999), 100 + 1440 * 5),
        (st(rate=1_000_000, melted=1000 * COIN, fund=0), 100 + 1440 * 5), (st(rate=1_000_000, reserve=0), 100 + 1440 * 5),
        (st(rate=1_000_000, settled=3), 100 + 1440 * 5), (st(period=60, rate=3_000_000), 100 + 60 * 2000),
        (st(period=60, fixed=1, reserve=10), 100 + 60 * 2000), (st(rate=50_000_000, fund=MAX_MONEY - 100 * COIN), 100 + 1440 * 2),
        (st(rate=-50_000_000, fund=MAX_MONEY - 100 * COIN), 100 + 1440 * 2), (st(), 100 + 1440 * 2),
        (st(rate=7, fixed=3, fund=1, reserve=1000), 100 + 1440 * 50), (st(period=525600, rate=1_000_000), 100 + 525600 * 2 - 1),
    ]
    for state, h in scases:
        r = settle(state, h)
        vs.append({"id": vid("VSETTLE"), "chain": "both", "input": {"state": state, "height": h},
                   "expect": {"fund": r["fund"], "reserve": r["reserve"], "settled": r["settled"]}})
    g.append({"group": "VSETTLE", "title": "interest and demurrage settlement", "rules": ["VI-1", "VI-2", "VI-3", "VR-3"], "vectors": vs})

    # VHASH
    vs = []
    n = 0
    for name, a in [("^ACME", {"type": "unmelt", "amount": COIN}), ("^ACME", {"type": "zero_remint", "amount": 100 * COIN}),
                    ("^ACME/BONDS", {"type": "withdraw", "amount": 1}),
                    ("^ACME", {"type": "terms", "terms": {"period": 1440, "rate": -1000, "fixed": 0, "interest_script": K}}),
                    ("^ACME", {"type": "terms", "terms": {"period": 60, "rate": 0, "fixed": 0, "interest_script": ""}})]:
        vs.append({"id": vid("VHASH"), "chain": "both", "input": {"name": name, "action": a}, "expect": {"hash": action_hash(name, a)}})
    g.append({"group": "VHASH", "title": "action hashes", "rules": ["VV-9"], "vectors": vs})

    # VTALLY
    vs = []
    n = 0
    for yes, no, ab, el, q, t in [(51, 49, 0, 100, 5000, 5001), (50, 50, 0, 100, 5000, 5001), (5001, 4999, 0, 10000, 5000, 5001),
                                  (5000, 4999, 1, 10000, 5000, 5001), (30, 10, 0, 100, 5000, 5001), (30, 10, 10, 100, 5000, 5001),
                                  (49, 0, 0, 100, 5000, 5001), (50, 0, 0, 100, 5000, 5001), (1, 0, 0, 0, 5000, 5001),
                                  (0, 0, 0, 100, 1, 5001), (0, 0, 5, 10, 1, 5001), (90, 10, 0, 100, 10000, 9000),
                                  (90, 10, 0, 101, 10000, 9000), (MAX_MONEY, MAX_MONEY - 1, 0, 2 * MAX_MONEY, 10000, 5001),
                                  (MAX_MONEY, 0, 0, MAX_MONEY, 10000, 10000)]:
        vs.append({"id": vid("VTALLY"), "chain": "both", "input": {"yes": yes, "no": no, "abstain": ab, "eligible": el, "quorum": q, "threshold": t},
                   "expect": {"passed": passed(yes, no, ab, el, q, t)}})
    g.append({"group": "VTALLY", "title": "binding vote count", "rules": ["VV-7"], "vectors": vs})
    return g


def deposit_of(p):
    op = p["op"]
    if op == "mint":
        return p["fund"] + p["reserve"]
    return p.get("deposit", 0) if op in ("topup", "unmelt", "remint", "reserve", "execute") else 0


def release_of(p):
    if p["op"] == "melt":
        return p["payout"]
    if p["op"] == "withdraw":
        return p["amount"]
    if p["op"] == "execute" and p["action"]["type"] == "withdraw":
        return p["action"]["amount"]
    return 0


def created_of(p):
    if p["op"] in ("mint", "unmelt", "remint"):
        return p["amount"]
    if p["op"] == "execute" and p["action"]["type"] in ("unmelt", "zero_remint"):
        return p["action"]["amount"]
    return 0


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else __file__.rsplit("/", 1)[0] + "/vault_assets_vectors.json"
    gs = groups()
    total = sum(len(x["vectors"]) for x in gs)
    doc = {"spec": "vault_assets", "layout": 1, "checked_by_node": False,
           "status": "generated by gen_vault_assets_vectors.py; the unit tests of both nodes run every vector",
           "count": total, "groups": gs}
    with open(out, "w") as f:
        json.dump(doc, f, indent=1, sort_keys=False)
        f.write("\n")
    print("wrote %d vectors to %s" % (total, out))


if __name__ == "__main__":
    main()
