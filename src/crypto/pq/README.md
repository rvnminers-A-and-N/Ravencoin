# Vendored post-quantum signature code

Two libraries, pinned, unchanged, compiled with the node's own flags and only
their portable C code (no assembly, no runtime CPU dispatch), so every node
computes the same verification result.

| Directory | Upstream | Pin | Licence | Used for |
|---|---|---|---|---|
| `mldsa-native/mldsa/` | https://github.com/pq-code-package/mldsa-native | tag v2.1.0, commit c9999d77599a9f0f0281ad745ad59a83f177b22c; git tree of `mldsa/` f332284ede1a3cd8da6cfdbda2e07f06cee136ba | Apache-2.0 OR ISC OR MIT (`mldsa-native/LICENSE`) | ML-DSA-44 (FIPS 204): key generation, signing, verification |
| `slhdsa-c/` | https://github.com/pq-code-package/slhdsa-c | commit dbfe42e6b0268ba31d568166550ee5bffa3be67d (2026-12-01; the project has no release yet) | Apache-2.0 OR ISC OR MIT (`slhdsa-c/LICENSE`) | SLH-DSA-SHA2-128s (FIPS 205), the backup leaf |

`slhdsa-c/` holds the files that liboqs takes from slhdsa-c (the `sources:`
list of its `integration/liboqs/META.yml`); `slhdsa-c.sha256` lists their
hashes. `mldsa-native/mldsa/` is the upstream directory as it is; git shows the
tree hash above for it (`git rev-parse HEAD:src/crypto/pq/mldsa-native/mldsa`).

Configuration lives outside the vendored trees: `mldsa_config.h` (parameter
set 44, no randomized API: the node supplies the hedged randomness itself, so
the library needs no RNG). The wrappers are `src/crypto/mldsa.{h,cpp}` and
`src/crypto/slhdsa.{h,cpp}`.

Known-answer tests: the upstream suites were run on the pinned commits
(mldsa-native: KAT hash, functional, unit, 1335 NIST ACVP cases and Wycheproof
for all three levels; slhdsa-c: 1248 NIST ACVP cases) and passed. A subset of
the NIST ACVP vectors for the two parameter sets used here is in
`src/test/data/pq_acvp_kat.json` and runs in `src/test/pq_kat_tests.cpp`.

To update: replace the directory with the new upstream tree, update the pins
and hashes above, rerun the upstream suites and the unit tests.

The slhdsa-c pin is on an unreleased commit (decision D-3 in
docs/proposals/pq-outputs.md: move it to the first release before any testnet).
`contrib/pq/check_slhdsa_release.py` lists the upstream tags and exits with 10
once a release exists; run it before each release (or from a scheduled CI job).
