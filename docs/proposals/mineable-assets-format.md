# Mineable assets: registration format, version 1

The on-chain bytes of a mineable asset registration. The same format is
meant for Ravencoin and Evrmore. Design and rules:
[mineable-assets.md](mineable-assets.md). Coinbase side:
[mineable-assets-pools.md](mineable-assets-pools.md).

Implementations: `CMineableAsset::EncodePayload` / `DecodePayload`
(src/assets/mineable.cpp) and, written separately from this document,
test/functional/test_framework/mineable.py. Vectors:
src/test/data/mineable_valid.json and mineable_invalid.json, written by
contrib/testgen/gen_mineable_vectors.py and checked by
src/test/assets/mineable_tests.cpp.

## Script

The registration is one transaction output of value 0:

```
OP_RETURN <payload>
```

The payload is pushed minimally: one length byte up to 75 bytes,
`OP_PUSHDATA1` and a length byte above. Nothing follows the push.

## Payload

All integers are unsigned and little-endian. Amounts are base units
(1 unit = 100,000,000), whatever the asset's `units`.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | magic | `4d4e424c` ("MNBL") |
| 4 | 1 | version | `01` |
| 5 | 1 | flags | bit 0: a hash follows the name; bits 1-7: 0 |
| 6 | 8 | total | 100000000 (1 unit) to 2100000000000000000 (21 billion) |
| 14 | 8 | per_block | > 0, divides total |
| 22 | 8 | fund_amount | 0 to per_block - 1 |
| 30 | 2 | nth_block | 1 to 10080 |
| 32 | 1 | units | 0 to 8; the three amounts are multiples of 10^(8 - units) |
| 33 | 1 | name length n | 4 to 31 |
| 34 | n | name | ASCII, with the leading `&` |
| 34 + n | 1 | hash type | only with flag bit 0: `12` IPFS (sha2-256 multihash), `54` txid |
| 35 + n | 1 | hash length | `20` |
| 36 + n | 32 | hash | the digest; a txid in the order it is displayed |

The payload is exactly 34 + n bytes, or 68 + n with a hash. The last
three fields are the same 34 bytes other asset scripts use for a hash
(`ReadWriteAssetHash`), so tools can share that code. An IPFS hash is a
CIDv0 (`Qm...`): its 34 decoded bytes are the field.

## Parsing

1. An output is a **registration attempt** if its script is `OP_RETURN`
   followed by a complete push whose data starts with the magic. Anything
   else is ignored.
2. An attempt is **well formed** if it decodes as above and encoding the
   result gives the same script, byte for byte. There is one script per
   set of parameters.
3. Once `assets_v2` is active, a transaction with an attempt that is not
   well formed (`bad-mineable-payload`), with more than one attempt
   (`bad-mineable-multiple-registrations`) or with a non-zero value on it
   (`bad-mineable-payload-value`) is invalid. Attempts in a coinbase are
   ignored.
4. An unknown version or flag is not well formed, so it is invalid, not
   skipped. A later version needs a hard fork anyway (old nodes would
   refuse its coinbase claims), and refusing protects issuers from burning
   the cost for nothing.

Before activation attempts are plain data in blocks; the mempool refuses
them (`mineable-assets-not-active`).

## Size and standardness

- Without a hash: at most 65 bytes of payload and a 67-byte script, below
  the 83-byte default of `-datacarriersize` (80 bytes of data).
- With a hash: below that limit for names up to 12 characters (`&`
  included); up to 99 bytes of payload and a **102-byte script** for the
  longest name.

No encoding fits every case into 80 bytes: the hash (32) and the longest
name (30) leave 18 bytes for magic, version, three amounts of up to 61
bits each, interval and units. So the format is fixed-width and easy to
implement, and the policy is:

- a **well-formed registration is standard whatever the data carrier
  settings**, at most one `OP_RETURN` output per transaction as today;
- other `OP_RETURN` outputs keep their limit.

Nodes that don't know the deployment don't relay the few registrations
above 83 bytes. That costs nothing: after activation they are off the
chain at the first claim.

Alternatives considered:

| | Why not |
|---|---|
| Variable-length integers | save up to about 20 bytes, still not enough with a hash, and need canonical-encoding rules |
| Two `OP_RETURN` outputs | not standard (`multi-op-return`) |
| The hash as the owner token transfer's message | fits, but it is also a message to everyone who follows the owner channel |
| A new `OP_RVN_ASSET` output type | no size limit, but a new asset script type touches script parsing, the indexes, every wallet and explorer, and leaves an unspent output; `OP_RETURN` is prunable |
| Raising `-datacarriersize` for everything | changes unrelated policy |

## Why not "RVNM"

Upstream PR #1292 uses `RVNM` and `RVNE` as script tags for a different
layout. A separate magic, neutral between the two chains, avoids a parser
taking one for the other.

## Vectors

`hash` is the text form. Invalid scripts with the expected error are in
src/test/data/mineable_invalid.json.

**issue #1120 option 3**

- name `&MYCORPCOIN`, total 2100000000000000, per_block 100000000000, nth_block 60, units 0, fund_amount 0, hash `-`; cost 2100000000000
- script (47 bytes, payload 45):

```
6a2d4d4e424c01000040075af075070000e876481700000000000000000000003c00000b264d59434f5250434f494e
```

**with a fund share**

- name `&MYCORPCOIN`, total 2100000000000000, per_block 100000000000, nth_block 60, units 0, fund_amount 5000000000, hash `-`; cost 2100000000000
- script (47 bytes, payload 45):

```
6a2d4d4e424c01000040075af075070000e876481700000000f2052a010000003c00000b264d59434f5250434f494e
```

**sub-asset**

- name `&MYCORPCOIN/GAME`, total 2100000000000000, per_block 600000000000, nth_block 60, units 0, fund_amount 0, hash `-`; cost 350000000000
- script (52 bytes, payload 50):

```
6a324d4e424c01000040075af07507000070c9b28b00000000000000000000003c000010264d59434f5250434f494e2f47414d45
```

**IPFS hash, 12-character name: 83-byte script, the default data carrier limit**

- name `&MYCORPCOIN1`, total 2100000000000000, per_block 100000000000, nth_block 60, units 0, fund_amount 5000000000, hash `QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E`; cost 2100000000000
- script (83 bytes, payload 80):

```
6a4c504d4e424c01010040075af075070000e876481700000000f2052a010000003c00000c264d59434f5250434f494e31122051c87ba0b5f1bc07f19513007f22f4a9dd9211560d416094cd15de1e5080f311
```

**txid hash**

- name `&MYCORPCOIN`, total 2100000000000000, per_block 100000000000, nth_block 60, units 0, fund_amount 5000000000, hash `00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f`; cost 2100000000000
- script (82 bytes, payload 79):

```
6a4c4f4d4e424c01010040075af075070000e876481700000000f2052a010000003c00000b264d59434f5250434f494e542000112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f
```

**smallest**

- name `&ABC`, total 100000000, per_block 100000000, nth_block 1, units 0, fund_amount 0, hash `-`; cost 50000000000
- script (40 bytes, payload 38):

```
6a264d4e424c010000e1f5050000000000e1f5050000000000000000000000000100000426414243
```

**8 decimals, one base unit per block**

- name `&ABC`, total 100000000, per_block 1, nth_block 10080, units 8, fund_amount 0, hash `-`; cost 10000000000000000
- script (40 bytes, payload 38):

```
6a264d4e424c010000e1f50500000000010000000000000000000000000000006027080426414243
```

**largest: 21 billion, longest name, every field**

- name `&ABCDEFGHIJKLMNOPQRSTUVWXYZ.123`, total 2100000000000000000, per_block 1050000000000000000, nth_block 10080, units 8, fund_amount 1049999999999999999, hash `QmTqu3Lk3gmTsQVtjU7rYYM37EAW4xNmbuEAp2Mjr4AV7E`; cost 50000000000
- script (102 bytes, payload 99):

```
6a4c634d4e424c0101000052acdfb2241d000029d66f59920effff28d66f59920e6027081f264142434445464748494a4b4c4d4e4f505152535455565758595a2e313233122051c87ba0b5f1bc07f19513007f22f4a9dd9211560d416094cd15de1e5080f311
```

**longest sub-asset name, depth 3**

- name `&ROOT/SUB.ONE/SUB_TWO/ABCDEFGHI`, total 2100000000000000000, per_block 2100000000000000000, nth_block 10, units 0, fund_amount 0, hash `00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f`; cost 50000000000
- script (102 bytes, payload 99):

```
6a4c634d4e424c0101000052acdfb2241d000052acdfb2241d00000000000000000a00001f26524f4f542f5355422e4f4e452f5355425f54574f2f414243444546474849542000112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f
```
