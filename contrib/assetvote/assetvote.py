#!/usr/bin/env python3
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Independent count of an asset holder vote, as doc/asset-voting.md describes it.

It shares no code with the node. It asks a node for blocks only, replays the
asset from its first block on, and prints the text whose SHA256 is the tally
hash. No index is needed if the replay starts before every coin that a ballot
spends; otherwise the node needs -txindex.

  assetvote.py --url http://user:password@127.0.0.1:8766 --first 435456 TXID HEIGHT [BALLOTS.json]

HEIGHT is the height of the block with the proposal. BALLOTS.json is a list of
signed ballots. --chain evr reads Evrmore's scripts. --assets-v2-height is the
height of the first block with assets_v2, once the chain has one: outputs made
from there on are read with its forms (doc/asset-voting.md, section 3.1).
"""

import argparse
import base64
import hashlib
import json
import struct
import sys
import urllib.parse
import urllib.request

MAX_VOTE_SPAN = 525600
MATURITY = 60
ABSTAIN = 0xffff
COIN = 100000000
MAX_MONEY = 21000000000 * COIN
KEY, SCRIPT, AUTH = 1, 2, 3  # AUTH: token-controlled (P2AH), holders of version 2 votes only

NETWORKS = {
    # chain, network: marker, assets on P2SH without assets_v2, key, script and P2AH address versions, first asset height, message magic
    ("rvn", "main"): (b"rvn", False, 60, 122, 40, 435456, "Raven Signed Message:\n"),
    ("rvn", "test"): (b"rvn", False, 111, 196, 43, 6048, "Raven Signed Message:\n"),
    ("rvn", "regtest"): (b"rvn", False, 111, 196, 43, 0, "Raven Signed Message:\n"),
    ("evr", "main"): (b"evr", True, 33, 92, 23, 0, "Evrmore Signed Message:\n"),
    ("evr", "test"): (b"evr", True, 111, 196, 43, 0, "Evrmore Signed Message:\n"),
    ("evr", "regtest"): (b"evr", True, 111, 196, 43, 0, "Evrmore Signed Message:\n"),
}

TEST_BURN = [
    "n1issueAssetXXXXXXXXXXXXXXXXWdnemQ", "n1ReissueAssetXXXXXXXXXXXXXXWG9NLd", "n1issueSubAssetXXXXXXXXXXXXXbNiH6v",
    "n1issueUniqueAssetXXXXXXXXXXS4695i", "n1issueMsgChanneLAssetXXXXXXT2PBdD", "n1issueQuaLifierXXXXXXXXXXXXUysLTj",
    "n1issueSubQuaLifierXXXXXXXXXYffPLh", "n1issueRestrictedXXXXXXXXXXXXZVT9V", "n1addTagBurnXXXXXXXXXXXXXXXXX5oLMH",
    "n1BurnXXXXXXXXXXXXXXXXXXXXXXU1qejP"]
BURN = {
    ("rvn", "main"): [
        "RXissueAssetXXXXXXXXXXXXXXXXXhhZGt", "RXReissueAssetXXXXXXXXXXXXXXVEFAWu", "RXissueSubAssetXXXXXXXXXXXXXWcwhwL",
        "RXissueUniqueAssetXXXXXXXXXXWEAe58", "RXissueMsgChanneLAssetXXXXXXSjHvAY", "RXissueQuaLifierXXXXXXXXXXXXUgEDbC",
        "RXissueSubQuaLifierXXXXXXXXXVTzvv5", "RXissueRestrictedXXXXXXXXXXXXzJZ1q", "RXaddTagBurnXXXXXXXXXXXXXXXXZQm5ya",
        "RXBurnXXXXXXXXXXXXXXXXXXXXXXWUo9FV"],
    ("rvn", "test"): TEST_BURN, ("rvn", "regtest"): TEST_BURN,
    ("evr", "main"): [
        "EXissueAssetXXXXXXXXXXXXXXXXYiYRBD", "EXReissueAssetXXXXXXXXXXXXXXY1ANQH", "EXissueSubAssetXXXXXXXXXXXXXWW1ASo",
        "EXissueUniqueAssetXXXXXXXXXXTZjZJ5", "EXissueMsgChanneLAssetXXXXXXXD3mRa", "EXissueQuaLifierXXXXXXXXXXXXW5Zxyf",
        "EXissueSubQuaLifierXXXXXXXXXUgTjtu", "EXissueRestrictedXXXXXXXXXXXZZMynb", "EXaddTagBurnXXXXXXXXXXXXXXXXb5HLXh",
        "EXBurnXXXXXXXXXXXXXXXXXXXXXXZ8ZjfN"],
    ("evr", "test"): TEST_BURN, ("evr", "regtest"): TEST_BURN,
}


class VoteError(Exception):
    pass


# ----- hashes, addresses, keys

def sha256(data):
    return hashlib.sha256(data).digest()


def ripemd160(data):
    """OpenSSL 3 hides ripemd160, so it is written out here."""
    rho = [7, 4, 13, 1, 10, 6, 15, 3, 12, 0, 9, 5, 2, 14, 11, 8]
    r1, r2 = [list(range(16))], [[(9 * i + 5) % 16 for i in range(16)]]
    for _ in range(4):
        r1.append([rho[x] for x in r1[-1]])
        r2.append([rho[x] for x in r2[-1]])
    s = [[11, 14, 15, 12, 5, 8, 7, 9, 11, 13, 14, 15, 6, 7, 9, 8], [12, 13, 11, 15, 6, 9, 9, 7, 12, 15, 11, 13, 7, 8, 7, 7],
         [13, 15, 14, 11, 7, 7, 6, 8, 13, 14, 13, 12, 5, 5, 6, 9], [14, 11, 12, 14, 8, 6, 5, 5, 15, 12, 15, 14, 9, 9, 8, 6],
         [15, 12, 13, 13, 9, 5, 8, 6, 14, 11, 12, 11, 8, 6, 5, 5]]
    k1 = [0, 0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xa953fd4e]
    k2 = [0x50a28be6, 0x5c4dd124, 0x6d703ef3, 0x7a6d76e9, 0]
    m32 = 0xffffffff

    def f(j, x, y, z):
        return [x ^ y ^ z, (x & y) | (~x & z), (x | (~y & m32)) ^ z, (x & z) | (y & ~z), x ^ (y | (~z & m32))][j] & m32

    def rol(x, n):
        return ((x << n) | (x >> (32 - n))) & m32

    h = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0]
    data += b"\x80" + b"\0" * ((55 - len(data)) % 64) + struct.pack("<Q", 8 * len(data))
    for off in range(0, len(data), 64):
        x = struct.unpack("<16I", data[off:off + 64])
        results = []
        for left in (True, False):
            a, b, c, d, e = h
            for j in range(5):
                rr, kk = (r1[j], k1[j]) if left else (r2[j], k2[j])
                for i in range(16):
                    t = (rol((a + f(j if left else 4 - j, b, c, d) + x[rr[i]] + kk) & m32, s[j][rr[i]]) + e) & m32
                    a, e, d, c, b = e, d, rol(c, 10), b, t
            results.append((a, b, c, d, e))
        (a1, b1, c1, d1, e1), (a2, b2, c2, d2, e2) = results
        h = [(h[1] + c1 + d2) & m32, (h[2] + d1 + e2) & m32, (h[3] + e1 + a2) & m32, (h[4] + a1 + b2) & m32, (h[0] + b1 + c2) & m32]
    return struct.pack("<5I", *h)


def hash160(data):
    return ripemd160(sha256(data))


B58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"


def b58check(data):
    data += sha256(sha256(data))[:4]
    n, text = int.from_bytes(data, "big"), ""
    while n:
        n, r = divmod(n, 58)
        text = B58[r] + text
    return "1" * (len(data) - len(data.lstrip(b"\0"))) + text


def b58decode(text):
    n = 0
    for c in text:
        if c not in B58:
            return None
        n = n * 58 + B58.index(c)
    data = n.to_bytes((n.bit_length() + 7) // 8, "big")
    data = b"\0" * (len(text) - len(text.lstrip("1"))) + data
    if len(data) < 5 or sha256(sha256(data[:-4]))[:4] != data[-4:]:
        return None
    return data[:-4]


P = 2**256 - 2**32 - 977
N = 0xfffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141
G = (0x79be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798,
     0x483ada7726a3c4655da4fbfc0e1108a8fd17b448a68554199c47d08ffb10d4b8)


def ec_add(a, b):
    if a is None:
        return b
    if b is None:
        return a
    if a[0] == b[0]:
        if (a[1] + b[1]) % P == 0:
            return None
        m = 3 * a[0] * a[0] * pow(2 * a[1], P - 2, P)
    else:
        m = (b[1] - a[1]) * pow(b[0] - a[0], P - 2, P)
    x = (m * m - a[0] - b[0]) % P
    return x, (m * (a[0] - x) - a[1]) % P


def ec_mul(k, pt):
    out = None
    while k:
        if k & 1:
            out = ec_add(out, pt)
        pt = ec_add(pt, pt)
        k >>= 1
    return out


def compact_size(n):
    return bytes([n]) if n < 253 else b"\xfd" + struct.pack("<H", n)


def recover_key_hash(message, signature, magic):
    """HASH160 of the key that made a signmessage signature, or None."""
    try:
        sig = base64.b64decode(signature, validate=True)
    except Exception:
        return None
    if len(sig) != 65 or not 27 <= sig[0] <= 34:
        return None
    rec, compressed = (sig[0] - 27) & 3, (sig[0] - 27) & 4
    r, s = int.from_bytes(sig[1:33], "big"), int.from_bytes(sig[33:], "big")
    if not 0 < r < N or not 0 < s < N:
        return None
    m, g = message.encode(), magic.encode()
    z = int.from_bytes(sha256(sha256(compact_size(len(g)) + g + compact_size(len(m)) + m)), "big")
    x = r + (N if rec & 2 else 0)
    if x >= P:
        return None
    y2 = (pow(x, 3, P) + 7) % P
    y = pow(y2, (P + 1) // 4, P)
    if y * y % P != y2:
        return None
    if (y & 1) != (rec & 1):
        y = P - y
    ri = pow(r, N - 2, N)
    q = ec_add(ec_mul(s * ri % N, (x, y)), ec_mul((-z * ri) % N, G))
    if q is None:
        return None
    if compressed:
        pub = bytes([2 + (q[1] & 1)]) + q[0].to_bytes(32, "big")
    else:
        pub = b"\x04" + q[0].to_bytes(32, "big") + q[1].to_bytes(32, "big")
    return hash160(pub)


# ----- scripts

def pushes(script):
    """The pushed data of a push-only script, or None."""
    out, i = [], 0
    while i < len(script):
        op = script[i]
        i += 1
        if op > 0x60:
            return None
        if op == 0 or op > 0x4e:
            out.append(b"")
            continue
        if op < 0x4c:
            n = op
        else:
            size = 1 << (op - 0x4c)
            if i + size > len(script):
                return None
            n = int.from_bytes(script[i:i + size], "little")
            i += size
        if i + n > len(script):
            return None
        out.append(script[i:i + n])
        i += n
    return out


def push(data):
    return (bytes([len(data)]) if len(data) < 0x4c else bytes([0x4c, len(data)])) + data


def vote_script(payload):
    return b"\x6a" + push(payload)


def vote_payload(script):
    """The data of OP_RETURN and one minimal push that starts with AV, or None."""
    if not script or script[0] != 0x6a:
        return None
    items = pushes(script[1:])
    if items is None or len(items) != 1 or not 4 <= len(items[0]) <= 80 or items[0][:2] != b"AV":
        return None
    return items[0] if vote_script(items[0]) == script else None


def looks_like_signature(d):
    if not 9 <= len(d) <= 73 or d[0] != 0x30 or d[1] != len(d) - 3:
        return False
    lr = d[3]
    if 5 + lr >= len(d):
        return False
    ls = d[5 + lr]
    if lr + ls + 7 != len(d) or d[2] != 2 or lr == 0 or d[4] & 0x80:
        return False
    if lr > 1 and d[4] == 0 and not d[5] & 0x80:
        return False
    if d[lr + 4] != 2 or ls == 0 or d[lr + 6] & 0x80:
        return False
    return not (ls > 1 and d[lr + 6] == 0 and not d[lr + 7] & 0x80)


def signed_all(script_sig, witness):
    items = pushes(script_sig)
    if items is None:
        return False
    sigs = [d for d in items + witness if looks_like_signature(d)]
    return bool(sigs) and all(d[-1] == 1 for d in sigs)


class Chain:
    def __init__(self, chain="rvn", network="main"):
        self.id = (chain, network)
        self.marker, self.p2sh, self.key_version, self.script_version, self.auth_version, self.first, self.magic = NETWORKS[self.id]
        self.burn = set(BURN[self.id])

    def address(self, holder):
        if holder is None:
            return "unknown"
        return b58check(bytes([{KEY: self.key_version, SCRIPT: self.script_version, AUTH: self.auth_version}[holder[0]]]) + holder[1])

    def holder(self, address):
        data = b58decode(address)
        kinds = {self.key_version: KEY, self.script_version: SCRIPT, self.auth_version: AUTH}
        if data is None or len(data) != 21 or data[0] not in kinds:
            return None
        return kinds[data[0]], data[1:]

    def eligible(self, holder):
        return holder is not None and self.address(holder) not in self.burn

    def marker_at(self, script, base):
        if len(script) < base + 7 or script[base] != 0xc0:
            return 0
        for start in (base + 2, base + 3):
            if script[start:start + 3] == self.marker:
                return start
        return 0

    def script_holder(self, script, v2=False, version=1):
        """v2: the output was made in a block with assets_v2. version: the payload version of the vote."""
        if (version >= 2 and v2 and script[:3] == b"\x76\xa9\x14" and script[23:25] == b"\x87\x77" and
                (len(script) == 25 or self.marker_at(script, 25))):
            return AUTH, script[3:23]
        if script[:3] == b"\x76\xa9\x14" and script[23:25] == b"\x88\xac" and (len(script) == 25 or self.marker_at(script, 25)):
            return KEY, script[3:23]
        if script[:2] == b"\xa9\x14" and script[22:23] == b"\x87" and (len(script) == 23 or ((self.p2sh or v2) and self.marker_at(script, 23))):
            return SCRIPT, script[2:22]
        return None

    def asset(self, script, v2=False, version=1):
        """(holder, name, amount) of an asset output, or None. v2: the output was made in a block with assets_v2."""
        at = 0
        if (self.p2sh or v2) and script[:2] == b"\xa9\x14" and script[22:23] == b"\x87":
            at = self.marker_at(script, 23)
        at = at or self.marker_at(script, 25)
        if not at or len(script) <= at + 4:
            return None
        letter = script[at + 3:at + 4]
        data = script[at + 4:]
        if v2 and letter in (b"Q", b"R"):
            # version, the operation of an update, flags; then name and amount as in the other records
            header = 2 if letter == b"Q" else 3
            if len(data) <= header or data[0] != 2:
                return None
            data = data[header:]
        elif letter not in (b"q", b"t", b"r", b"o"):
            return None
        n = data[0]
        if n >= 253 or len(data) < 1 + n:
            return None
        name = data[1:1 + n].decode("latin-1")
        if letter == b"o":
            amount = COIN
        else:
            if len(data) < 9 + n:
                return None
            amount = struct.unpack("<q", data[1 + n:9 + n])[0]
        if not 0 <= amount <= MAX_MONEY:
            return None
        return self.script_holder(script, v2, version), name, amount


def freeze(script, v2=False):
    """(holder or None for global, name, flag) of a freeze output of a restricted asset, or None.
    v2: the output is in a block with assets_v2, which has typed forms for script hashes and P2AH."""
    if len(script) > 23 and script[:2] == b"\xc0\x14":
        who, data = (KEY, script[2:22]), script[23:]
    elif v2 and len(script) > 24 and script[:2] == b"\xc0\x15" and script[2] in (2, 3):
        who, data = (SCRIPT if script[2] == 2 else AUTH, script[3:23]), script[24:]
    elif len(script) > 6 and script[:3] == b"\xc0\x50\x50":
        who, data = None, script[4:]
    else:
        return None
    n = data[0]
    if n >= 253 or len(data) < n + 2 or data[n + 1] > 1 or data[1:2] != b"$" or n < 1:
        return None
    return who, data[1:1 + n].decode("latin-1"), data[n + 1] == 1


# ----- payloads

def version(p):
    """The payload version of a proposal. The key is left out for version 1."""
    return p.get("version", 1)


def encode_proposal(p):
    flags = (p["options"] - 1) | (0x10 if p["method"] == "approval" else 0) | (0x20 if p["ballots"] == "signed" else 0)
    return (b"AV" + bytes([version(p)]) + b"\x01" + bytes([flags]) + struct.pack("<IIHH", p["snapshot_height"], p["end_height"], p["quorum"], p["threshold"]) +
            bytes.fromhex(p["document_hash"]) + p["asset_name"].encode())


def decode_proposal(d):
    """None for anything but a well formed proposal. The asset name is checked by the caller's node, not here."""
    if d is None or d[:2] != b"AV" or d[2] not in (1, 2) or d[3] != 1 or not 50 <= len(d) <= 80 or d[4] & 0xc0:
        return None
    snapshot, end, quorum, threshold = struct.unpack("<IIHH", d[5:17])
    p = {"options": (d[4] & 15) + 1, "method": "approval" if d[4] & 0x10 else "single", "ballots": "signed" if d[4] & 0x20 else "chain",
         "snapshot_height": snapshot, "end_height": end, "quorum": quorum, "threshold": threshold,
         "document_hash": d[17:49].hex(), "asset_name": d[49:].decode("latin-1")}
    if p["options"] < 2 or not 1 <= snapshot < end <= 0x7fffffff or quorum > 10000 or threshold > 10000:
        return None
    if d[2] != 1:
        p["version"] = d[2]
    return p


def encode_ballot(proposal, snapshot_hash, choice, version=1):
    return b"AV" + bytes([version]) + b"\x02" + bytes.fromhex(proposal)[::-1] + bytes.fromhex(snapshot_hash)[::-1][:8] + struct.pack("<H", choice)


def decode_ballot(d):
    if d is None or d[:2] != b"AV" or d[2] not in (1, 2) or d[3] != 2 or len(d) != 46:
        return None
    b = {"proposal": d[4:36][::-1].hex(), "snapshot_tag": d[36:44].hex(), "choice": struct.unpack("<H", d[44:])[0]}
    if d[2] != 1:
        b["version"] = d[2]
    return b


def is_abstain(p, choice):
    return choice == (0 if p["method"] == "approval" else ABSTAIN)


def choice_valid(p, choice):
    if is_abstain(p, choice):
        return True
    return choice >> p["options"] == 0 if p["method"] == "approval" else choice < p["options"]


def approves(p, choice, option):
    if is_abstain(p, choice):
        return False
    return bool(choice >> option & 1) if p["method"] == "approval" else choice == option


def matches(vote_asset, name):
    if vote_asset.endswith("#"):
        return len(name) > len(vote_asset) and name.startswith(vote_asset)
    return vote_asset == name


def owner_name(asset):
    if asset.startswith("#"):
        return None
    return asset.rstrip("#").lstrip("$") + "!"


def ballot_message(proposal, snapshot_hash, address, choice, sequence):
    return "AssetVote1 %s %s %s %d %d" % (proposal, snapshot_hash, address, choice, sequence)


def multisig(script):
    """(m, keys) of a standard multisig script, or None."""
    if len(script) < 3 or script[-1] != 0xae:
        return None
    ops, i = [], 0
    while i < len(script) - 1:
        op = script[i]
        i += 1
        if 0x51 <= op <= 0x60:
            ops.append(op - 0x50)
        elif 33 <= op <= 65 and i + op < len(script):
            ops.append(script[i:i + op])
            i += op
        else:
            return None
    if len(ops) < 3 or not isinstance(ops[0], int) or not isinstance(ops[-1], int):
        return None
    keys = ops[1:-1]
    if any(isinstance(k, int) for k in keys) or len(keys) != ops[-1] or ops[0] > len(keys):
        return None
    return ops[0], keys


def verify_signed(chain, b, proposal, snapshot_hash):
    """(holder, error)"""
    holder = chain.holder(b["address"])
    if holder is None or holder[0] == AUTH:  # a token-controlled address has no key
        return None, "bad-address"
    if not 1 <= len(b["signatures"]) <= 64:
        return holder, "bad-signature-count"
    message = ballot_message(proposal, snapshot_hash, b["address"], b["choice"], b["sequence"])
    signers = {recover_key_hash(message, s, chain.magic) for s in b["signatures"]} - {None}
    if holder[0] == KEY:
        return holder, None if holder[1] in signers else "bad-signature"
    script = bytes.fromhex(b.get("redeem_script", ""))
    if not script or hash160(script) != holder[1]:
        return holder, "bad-redeem-script"
    ms = multisig(script)
    if ms is None:
        return holder, "redeem-script-not-multisig"
    if len({hash160(k) for k in ms[1]} & signers) < ms[0]:
        return holder, "not-enough-signatures"
    return holder, None


def collect_signed(chain, p, proposal, snapshot_hash, ballots):
    merged = {}
    for b in ballots:
        m = merged.setdefault((b["address"].encode(), b["sequence"], b["choice"]), dict(b, signatures=[]))
        m["signatures"] += [s for s in b["signatures"] if s not in m["signatures"]]
        holder = chain.holder(b["address"])
        if holder and hash160(bytes.fromhex(b.get("redeem_script", ""))) == holder[1]:
            m["redeem_script"] = b["redeem_script"]
    votes, best = [], {}
    for key in sorted(merged):
        b = merged[key]
        holder, status = None, None
        if not choice_valid(p, b["choice"]):
            status = "bad-choice"
        else:
            holder, status = verify_signed(chain, b, proposal, snapshot_hash)
        votes.append([holder, b["choice"], str(b["sequence"]), status])
        if status is None:
            seq, choices = best.get(holder, (-1, set()))
            if b["sequence"] > seq:
                seq, choices = b["sequence"], set()
            if b["sequence"] == seq:
                choices.add(b["choice"])
            best[holder] = (seq, choices)
    for v in votes:
        if v[3] is None:
            seq, choices = best[v[0]]
            v[3] = "superseded" if int(v[2]) != seq else "conflict" if len(choices) > 1 else None
    return votes


# ----- counting

def count(chain, p, holders, votes, frozen=(), global_freeze=False):
    """votes: [holder, choice, id, status or None], in order. Returns the tally and fills in the statuses."""
    weight = {h: a for h, a in holders.items() if a and chain.eligible(h)}
    stopped = {h for h in weight if global_freeze or h in frozen}
    frozen_total = sum(weight.pop(h) for h in stopped)
    last = {}
    for v in votes:
        if v[3] is not None:
            continue
        if v[0] not in weight:
            v[3] = "frozen" if v[0] in stopped else "no-weight"
            continue
        if v[0] in last:
            last[v[0]][3] = "superseded"
        v[3] = "counted"
        last[v[0]] = v
    options, abstain, cast = [0] * p["options"], 0, 0
    for h, v in last.items():
        cast += weight[h]
        if is_abstain(p, v[1]):
            abstain += weight[h]
        for i in range(p["options"]):
            if approves(p, v[1], i):
                options[i] += weight[h]
    eligible = sum(weight.values())
    quorum = cast > 0 and cast * 10000 >= eligible * p["quorum"]
    passed = [quorum and o > 0 and o * 10000 >= (cast - abstain) * p["threshold"] for o in options]
    best = max(options)
    winner = options.index(best) if best > 0 and options.count(best) == 1 else None
    return {"weight": weight, "eligible": eligible, "total": sum(holders.values()), "frozen": frozen_total, "votes": last, "options": options, "abstain": abstain,
            "cast": cast, "quorum": quorum, "passed": passed, "winner": winner, "result": winner is not None and passed[winner]}


def snapshot_hash(chain, weight):
    lines = sorted((chain.address(h), a) for h, a in weight.items())
    return sha256("".join("%s %d\n" % x for x in lines).encode()).hex()


def tally_text(chain, genesis, rec, p, snapshot_block, t):
    out = ["assetvote-tally %d" % version(p), "genesis " + genesis, "proposal %s %d %s" % (rec["txid"], rec["height"], rec["hash"]),
           "asset " + p["asset_name"], "snapshot %d %s" % (p["snapshot_height"], snapshot_block),
           "window %d %d" % (max(rec["height"], p["snapshot_height"]) + MATURITY, p["end_height"]),
           "supply %d %d %d" % (t["total"], t["eligible"], t["frozen"]), "holders %d %s" % (len(t["weight"]), snapshot_hash(chain, t["weight"]))]
    for address, h in sorted((chain.address(h), h) for h in t["votes"]):
        v = t["votes"][h]
        out.append("vote %s %d %d %s" % (address, t["weight"][h], v[1], v[2]))
    for i, o in enumerate(t["options"]):
        out.append("option %d %d %s" % (i, o, "passed" if t["passed"][i] else "not-passed"))
    out += ["abstain %d" % t["abstain"], "cast %d %d" % (t["cast"], len(t["votes"])), "quorum " + ("yes" if t["quorum"] else "no"),
            "winner " + ("none" if t["winner"] is None else str(t["winner"])), "result " + ("passed" if t["result"] else "not-passed")]
    return "\n".join(out) + "\n"


# ----- chain access

def rpc_client(url):
    u = urllib.parse.urlparse(url)
    auth = base64.b64encode(("%s:%s" % (urllib.parse.unquote(u.username), urllib.parse.unquote(u.password))).encode()).decode()

    def call(method, *params):
        body = json.dumps({"method": method, "params": params, "id": 1}).encode()
        req = urllib.request.Request("http://%s:%d/" % (u.hostname, u.port), body, {"Authorization": "Basic " + auth, "Content-Type": "application/json"})
        reply = json.loads(urllib.request.urlopen(req, timeout=600).read())
        if reply["error"]:
            raise VoteError(reply["error"])
        return reply["result"]
    return call


class Replay:
    """Goes through the blocks once, and stops at the last block that matters."""

    def __init__(self, chain, rpc, first=0, assets_v2=None):
        """assets_v2: height of the first block with assets_v2, None if the chain has none."""
        self.chain, self.rpc, self.first, self.assets_v2 = chain, rpc, first, assets_v2

    def v2(self, height):
        return self.assets_v2 is not None and height >= self.assets_v2

    def prevout(self, vin, seen):
        """(script, made with assets_v2) of the output an input spends"""
        key = (vin["txid"], vin["vout"])
        if key in seen:
            return seen[key]
        tx = self.rpc("getrawtransaction", vin["txid"], 1)
        height = self.rpc("getblockheader", tx["blockhash"])["height"]
        return bytes.fromhex(tx["vout"][vin["vout"]]["scriptPubKey"]["hex"]), self.v2(height)

    def run(self, txid, height, signed_ballots=None):
        chain, rpc = self.chain, self.rpc
        block = rpc("getblock", rpc("getblockhash", height), 2)
        p = None
        for tx in block["tx"][1:]:
            if tx["txid"] == txid:
                found = [decode_proposal(vote_payload(bytes.fromhex(o["scriptPubKey"]["hex"]))) for o in tx["vout"]]
                # Version 2 is a proposal only in a block with assets_v2
                p = next((f for f in found if f and (version(f) == 1 or self.v2(height))), None)
        if p is None:
            raise VoteError("no proposal there")
        first_vote = max(height, p["snapshot_height"]) + MATURITY
        if abs(height - p["snapshot_height"]) > MAX_VOTE_SPAN or not 0 <= p["end_height"] - first_vote <= MAX_VOTE_SPAN:
            raise VoteError("invalid proposal window")
        tip = rpc("getblockcount")
        if tip < p["snapshot_height"]:
            raise VoteError("no snapshot block yet")
        snapshot_block = rpc("getblockhash", p["snapshot_height"])
        tag = bytes.fromhex(snapshot_block)[::-1][:8].hex()
        rec = {"txid": txid, "height": height, "hash": block["hash"], "official": False}

        coins, holders, scripts, votes, freezes = {}, {}, {}, [], {}
        last = max(min(tip, p["end_height"]), height)
        for h in range(self.first, last + 1):
            block = rpc("getblock", rpc("getblockhash", h), 2)
            for n, tx in enumerate(block["tx"]):
                spent = []
                if n:
                    need = h == height and tx["txid"] == txid
                    ballot = None
                    if first_vote <= h <= p["end_height"] and p["ballots"] == "chain":
                        decoded = (decode_ballot(vote_payload(bytes.fromhex(o["scriptPubKey"]["hex"]))) for o in tx["vout"])
                        ballot = next((b for b in decoded if b and b["proposal"] == txid and version(b) == version(p)), None)
                    for vin in tx["vin"]:
                        key = (vin["txid"], vin["vout"])
                        spent.append(self.prevout(vin, scripts) if need or ballot else None)
                        if key in coins and h <= p["snapshot_height"]:
                            holder, amount = coins.pop(key)
                            holders[holder] -= amount
                        scripts.pop(key, None)
                    # A token-controlled input has no signature: its tokens moved, or it would not be in a block
                    inputs = [(s, (chain.script_holder(s[0], s[1], version(p)) or (0,))[0] == AUTH or
                               signed_all(bytes.fromhex(v["scriptSig"]["hex"]), [bytes.fromhex(w) for w in v.get("txinwitness", [])]))
                              for s, v in zip(spent, tx["vin"]) if s is not None]
                    if need:
                        for (script, v2), ok in inputs:
                            a = chain.asset(script, v2, version(p))
                            rec["official"] |= bool(ok and a and a[1] == owner_name(p["asset_name"]))
                    if ballot:
                        status = "wrong-snapshot" if ballot["snapshot_tag"] != tag else None if choice_valid(p, ballot["choice"]) else "bad-choice"
                        who = sorted({chain.script_holder(s[0], s[1], version(p)) for s, ok in inputs if ok} - {None}) if status is None else []
                        if status is None and not who:
                            status = "not-signed"
                        for holder in who or [None]:
                            votes.append([holder, ballot["choice"], tx["txid"], status])
                for i, o in enumerate(tx["vout"]):
                    script = bytes.fromhex(o["scriptPubKey"]["hex"])
                    scripts[(tx["txid"], i)] = (script, self.v2(h))
                    if h > p["snapshot_height"] or h < chain.first:
                        continue
                    f = freeze(script, self.v2(h))
                    if f and f[1] == p["asset_name"]:
                        freezes[f[0]] = f[2]
                    a = chain.asset(script, self.v2(h), version(p))
                    if a and matches(p["asset_name"], a[1]):
                        coins[(tx["txid"], i)] = (a[0], a[2])
                        holders[a[0]] = holders.get(a[0], 0) + a[2]
        if p["ballots"] == "signed":
            votes = collect_signed(chain, p, txid, snapshot_block, signed_ballots or [])
        frozen = {k for k, flag in freezes.items() if flag and k is not None}
        t = count(chain, p, holders, votes, frozen, freezes.get(None, False))
        return rec, p, votes, tally_text(chain, rpc("getblockhash", 0), rec, p, snapshot_block, t)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--url", required=True)
    parser.add_argument("--chain", choices=["rvn", "evr"], default="rvn")
    parser.add_argument("--network", choices=["main", "test", "regtest"], default="main")
    parser.add_argument("--first", type=int, default=0, help="first block to replay, at or before the issuance of the asset")
    parser.add_argument("--assets-v2-height", type=int, default=None, help="first block with assets_v2 (default: the chain has none)")
    parser.add_argument("txid")
    parser.add_argument("height", type=int)
    parser.add_argument("ballots", nargs="?")
    args = parser.parse_args()
    ballots = json.load(open(args.ballots, encoding="utf8")) if args.ballots else None
    rec, _, _, text = Replay(Chain(args.chain, args.network), rpc_client(args.url), args.first, args.assets_v2_height).run(args.txid, args.height, ballots)
    sys.stdout.write(text)
    print("official", "yes" if rec["official"] else "no")
    print("tally_hash", sha256(text.encode()).hex())


if __name__ == "__main__":
    main()
