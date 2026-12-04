Fuzz-testing Ravencoin
==========================

A special test harness `test_raven_fuzzy` is provided to provide an easy
entry point for fuzzers and the like. In this document we'll describe how to
use it with AFL.

Building AFL
-------------

It is recommended to always use the latest version of afl:
```
wget http://lcamtuf.coredump.cx/afl/releases/afl-latest.tgz
tar -zxvf afl-latest.tgz
cd afl-<version>
make
export AFLPATH=$PWD
```

Instrumentation
----------------

To build Raven Core using AFL instrumentation (this assumes that the
`AFLPATH` was set as above):
```
./configure --disable-ccache --disable-shared --enable-tests CC=${AFLPATH}/afl-gcc CXX=${AFLPATH}/afl-g++
export AFL_HARDEN=1
cd src/
make test/test_raven_fuzzy
```
We disable ccache because we don't want to pollute the ccache with instrumented
objects, and similarly don't want to use non-instrumented cached objects linked
in.

The fuzzing can be sped up significantly (~200x) by using `afl-clang-fast` and
`afl-clang-fast++` in place of `afl-gcc` and `afl-g++` when compiling. When
compiling using `afl-clang-fast`/`afl-clang-fast++` the resulting
`test_raven_fuzzy` binary will be instrumented in such a way that the AFL
features "persistent mode" and "deferred forkserver" can be used. See
https://github.com/mcarpenter/afl/tree/master/llvm_mode for details.

Preparing fuzzing
------------------

AFL needs an input directory with examples, and an output directory where it
will place examples that it found. These can be anywhere in the file system,
we'll define environment variables to make it easy to reference them.

```
mkdir inputs
AFLIN=$PWD/inputs
mkdir outputs
AFLOUT=$PWD/outputs
```

Example inputs are available from:

- https://download.visucore.com/bitcoin/bitcoin_fuzzy_in.tar.xz
- http://strateman.ninja/fuzzing.tar.xz

Extract these (or other starting inputs) into the `inputs` directory before starting fuzzing.

Fuzzing
--------

To start the actual fuzzing use:
```
$AFLPATH/afl-fuzz -i ${AFLIN} -o ${AFLOUT} -m52 -- test/test_raven_fuzzy
```

You may have to change a few kernel parameters to test optimally - `afl-fuzz`
will print an error and suggestion if so.

Post-quantum outputs (pq_v2)
----------------------------

Three targets cover the pq_v2 code (docs/proposals/pq-outputs.md). The first four bytes of an input pick the
target (little-endian), as for the other targets:

| id | target | input after the id |
|---|---|---|
| 18 | `PQ_WITNESS_VERIFY` | mode byte (bit 0: commit to the stack's own leaf and sibling so the signature check is reached; bit 1: P2SH-wrapped), 32-byte program, serialized witness stack |
| 19 | `PQ_CONTROL_TREE` | scheme byte, 32-byte sibling, public key (an odd input length adds the sibling to the control) |
| 20 | `PQ_BECH32M_ADDRESS` | network byte (main, test, regtest), then the address string |

The asserts: no input verifies (that would be a forgery); a program built from the stack never fails as a
program mismatch; the branch hash ignores the order of its children; errors come in the interpreter's order
(scheme, public key size, signature); Bech32m strings and PQ addresses re-encode to their lower-case form.

Without AFL or libFuzzer, `contrib/fuzz/pq_fuzz_smoke.py` runs the three targets on seeds from
`src/test/data/pq_vectors.json` and random mutations, one process per input:
```
contrib/fuzz/pq_fuzz_smoke.py src/test/test_raven_fuzzy src/test/data/pq_vectors.json --runs 3000
```
For AFL, write a few of its seeds into `${AFLIN}` (the script keeps crashing inputs in `--keep`).
