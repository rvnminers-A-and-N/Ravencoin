#!/usr/bin/env python3
"""Cross-check src/test/data/pq_vectors.json without the node's code (test only, not linked into the node).

    pq_vectors_crosscheck.py src/test/data/pq_vectors.json [--openssl /path/to/openssl]

Always (Python standard library only, written from the specifications):
  - tagged hashes PQLeaf/v1 and PQBranch/v1, the two-leaf root, the single-leaf root, OP_2 <root>,
    HASH160 of the P2SH redeem script;
  - Bech32m (BIP350) addresses for every HRP, and the refusal of each invalid address;
  - the signature context "PQSig/v1/" + genesis;
  - key derivation: BIP32 hardened paths m/25'/coin'/0'/0'/i' and m/25'/coin'/1'/0'/i', then the SHA-256
    (ML-DSA) and SHA-512 (SLH-DSA) seed steps.
With --openssl (OpenSSL 3.5 or newer: its own ML-DSA and SLH-DSA, independent of mldsa-native and slhdsa-c;
liboqs is not independent, it ships the same two libraries):
  - ML-DSA-44 and SLH-DSA-SHA2-128s keys from the vector seeds, the leaves and roots from them;
  - deterministic signatures of the vector message under each chain's context, compared by SHA-256.
Exit code 1 on any mismatch.
"""
import argparse
import hashlib
import hmac
import json
import os
import subprocess
import sys
import tempfile

BECH32M_CONST = 0x2bc830a3
CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"
N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
HARD = 0x80000000


def tagged(tag, data):
    t = hashlib.sha256(tag.encode()).digest()
    return hashlib.sha256(t + t + data).digest()


def leaf(scheme, pub):
    return tagged("PQLeaf/v1", bytes([scheme]) + pub)


def branch(a, b):
    lo, hi = sorted([a, b])
    return tagged("PQBranch/v1", lo + hi)


def polymod(values):
    gen = [0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3]
    chk = 1
    for v in values:
        top = chk >> 25
        chk = (chk & 0x1ffffff) << 5 ^ v
        for i in range(5):
            chk ^= gen[i] if ((top >> i) & 1) else 0
    return chk


def hrp_expand(hrp):
    return [ord(x) >> 5 for x in hrp] + [0] + [ord(x) & 31 for x in hrp]


def convertbits(data, frombits, tobits, pad):
    acc, bits, ret, maxv = 0, 0, [], (1 << tobits) - 1
    for v in data:
        if v < 0 or v >> frombits:
            return None
        acc = (acc << frombits) | v
        bits += frombits
        while bits >= tobits:
            bits -= tobits
            ret.append((acc >> bits) & maxv)
    if pad:
        if bits:
            ret.append((acc << (tobits - bits)) & maxv)
    elif bits >= frombits or ((acc << (tobits - bits)) & maxv):
        return None
    return ret


def encode_address(hrp, version, program):
    data = [version] + convertbits(program, 8, 5, True)
    values = hrp_expand(hrp) + data
    mod = polymod(values + [0] * 6) ^ BECH32M_CONST
    return hrp + "1" + "".join(CHARSET[d] for d in data + [(mod >> 5 * (5 - i)) & 31 for i in range(6)])


def decode_address(hrp, addr):
    """BIP350 reference decoding; returns (version, program) or None"""
    if any(ord(x) < 33 or ord(x) > 126 for x in addr) or (addr.lower() != addr and addr.upper() != addr):
        return None
    addr = addr.lower()
    pos = addr.rfind("1")
    if pos < 1 or pos + 7 > len(addr) or len(addr) > 90 or addr[:pos] != hrp:
        return None
    if not all(x in CHARSET for x in addr[pos + 1:]):
        return None
    data = [CHARSET.find(x) for x in addr[pos + 1:]]
    if polymod(hrp_expand(hrp) + data) != BECH32M_CONST:
        return None
    data = data[:-6]
    if not data or data[0] == 0:
        return None
    prog = convertbits(data[1:], 5, 8, False)
    if prog is None or len(prog) < 2 or len(prog) > 40:
        return None
    return data[0], bytes(prog)


def decode_pq_address(hrp, addr):
    """A PQ address: Bech32m, witness version 2, 32-byte program"""
    r = decode_address(hrp, addr)
    return r if r and r[0] == 2 and len(r[1]) == 32 else None


def hash160(b):
    return hashlib.new("ripemd160", hashlib.sha256(b).digest()).digest()


def bip32_hardened(seed, path):
    I = hmac.new(b"Bitcoin seed", seed, hashlib.sha512).digest()
    k, c = int.from_bytes(I[:32], "big"), I[32:]
    for i in path:
        I = hmac.new(c, b"\x00" + k.to_bytes(32, "big") + (i | HARD).to_bytes(4, "big"), hashlib.sha512).digest()
        il = int.from_bytes(I[:32], "big")
        assert il < N
        k, c = (il + k) % N, I[32:]
        assert k != 0
    return k.to_bytes(32, "big")


class OpenSSL:
    """ML-DSA-44 and SLH-DSA-SHA2-128s through an OpenSSL 3.5+ binary (raw keys from the DER encoding)"""
    ALG = {1: ("ML-DSA-44", 1312), 2: ("SLH-DSA-SHA2-128s", 32)}

    def __init__(self, binary):
        self.bin = binary
        self.dir = tempfile.mkdtemp(prefix="pqxcheck_")
        out = subprocess.run([binary, "version"], capture_output=True, text=True, check=True).stdout
        print("using", out.strip())

    def run(self, *args, data=None):
        p = subprocess.run([self.bin] + list(args), input=data, capture_output=True)
        if p.returncode:
            raise RuntimeError("openssl %s: %s" % (" ".join(args[:2]), p.stderr.decode()[-400:]))
        return p.stdout

    def key(self, scheme, seed):
        alg, publen = self.ALG[scheme]
        path = os.path.join(self.dir, "%d-%s.pem" % (scheme, seed.hex()[:16]))
        self.run("genpkey", "-algorithm", alg, "-pkeyopt", "hexseed:" + seed.hex(), "-out", path)
        der = self.run("pkey", "-in", path, "-pubout", "-outform", "DER")
        return path, der[-publen:]

    def sign(self, scheme, keypath, msg, context):
        m = os.path.join(self.dir, "msg")
        open(m, "wb").write(msg)
        return self.run("pkeyutl", "-sign", "-rawin", "-inkey", keypath, "-in", m,
                        "-pkeyopt", "deterministic:1", "-pkeyopt", "hexcontext-string:" + context.encode().hex())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("vectors")
    ap.add_argument("--openssl")
    a = ap.parse_args()
    v = json.load(open(a.vectors))
    ok, bad = 0, []

    def check(what, got, want):
        nonlocal ok
        if got == want:
            ok += 1
        else:
            bad.append("%s: got %s, want %s" % (what, got, want))

    tags = v["tags"]
    check("tags", (tags["leaf"], tags["branch"], tags["context_prefix"]), ("PQLeaf/v1", "PQBranch/v1", "PQSig/v1/"))
    contexts = {}
    for n in v["networks"]:
        check("context %s %s" % (n["chain"], n["network"]), n["context"], "PQSig/v1/" + n["genesis"])
        if n["network"] == "main":
            contexts[n["chain"]] = n["context"]
    ossl = OpenSSL(a.openssl) if a.openssl else None
    for i, o in enumerate(v["outputs"]):
        lm, ls, root = (bytes.fromhex(o[k]) for k in ("leaf_mldsa", "leaf_slhdsa", "root"))
        check("output %d leaf_slhdsa" % i, leaf(2, bytes.fromhex(o["slhdsa_pubkey"])).hex(), o["leaf_slhdsa"])
        check("output %d root" % i, branch(lm, ls).hex(), o["root"])
        check("output %d root order" % i, branch(ls, lm).hex(), o["root"])
        check("output %d single leaf" % i, o["single_leaf"]["root_mldsa_only"], o["leaf_mldsa"])
        script = bytes([0x52, 0x20]) + root
        check("output %d script" % i, script.hex(), o["script"])
        check("output %d p2sh" % i, hash160(script).hex(), o["p2sh_hash160"])
        for hrp, addr in o["addresses"].items():
            check("output %d address %s" % (i, hrp), encode_address(hrp, 2, root), addr)
            check("output %d decode %s" % (i, hrp), decode_pq_address(hrp, addr), (2, root))
            check("output %d decode upper %s" % (i, hrp), decode_address(hrp, addr.upper()), (2, root))
        if ossl:
            kml, pml = ossl.key(1, bytes.fromhex(o["mldsa_seed"]))
            ksl, psl = ossl.key(2, bytes.fromhex(o["slhdsa_seed"]))
            check("output %d openssl ML-DSA public key" % i, hashlib.sha256(pml).hexdigest(), o["mldsa_pubkey_sha256"])
            check("output %d openssl SLH-DSA public key" % i, psl.hex(), o["slhdsa_pubkey"])
            check("output %d openssl leaf_mldsa" % i, leaf(1, pml).hex(), o["leaf_mldsa"])
            msg = bytes.fromhex(o["message"])
            for chain, sigs in o["signatures"].items():
                check("output %d openssl ML-DSA signature %s" % (i, chain),
                      hashlib.sha256(ossl.sign(1, kml, msg, contexts[chain])).hexdigest(), sigs["mldsa_sig_sha256"])
                if "slhdsa_sig_sha256" in sigs:
                    check("output %d openssl SLH-DSA signature %s" % (i, chain),
                          hashlib.sha256(ossl.sign(2, ksl, msg, contexts[chain])).hexdigest(), sigs["slhdsa_sig_sha256"])
    for d in v["derivation"]:
        seed = bytes.fromhex(d["wallet_seed"])
        c, idx = d["coin_type"], d["index"]
        check("path %d/%d" % (c, idx), (d["mldsa_path"], d["slhdsa_path"]),
              ("m/25'/%d'/0'/0'/%d'" % (c, idx), "m/25'/%d'/1'/0'/%d'" % (c, idx)))
        k_ml = bip32_hardened(seed, [25, c, 0, 0, idx])
        k_sl = bip32_hardened(seed, [25, c, 1, 0, idx])
        check("derivation %d/%d ML-DSA seed" % (c, idx), hashlib.sha256(b"RVN/ML-DSA-44/keygen/v1" + k_ml).hexdigest(), d["mldsa_seed"])
        check("derivation %d/%d SLH-DSA seed" % (c, idx), hashlib.sha512(b"PQ/SLH-DSA-SHA2-128s/keygen/v1" + k_sl).digest()[:48].hex(), d["slhdsa_seed"])
        if ossl:
            _, pml = ossl.key(1, bytes.fromhex(d["mldsa_seed"]))
            _, psl = ossl.key(2, bytes.fromhex(d["slhdsa_seed"]))
            check("derivation %d/%d openssl root" % (c, idx), branch(leaf(1, pml), leaf(2, psl)).hex(), d["root"])
    for x in v["invalid_addresses"]:
        check("invalid address (%s)" % x["why"], decode_pq_address(x["hrp"], x["address"]), None)
    print("%d checks passed, %d failed%s" % (ok, len(bad), "" if ossl else " (signatures and keys not checked: no --openssl)"))
    for b in bad:
        print("  " + b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
