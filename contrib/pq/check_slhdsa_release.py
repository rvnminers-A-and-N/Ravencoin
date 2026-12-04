#!/usr/bin/env python3
"""Flag when slhdsa-c tags a release, so the pin in src/crypto/pq/ can move to it (decision D-3).

    contrib/pq/check_slhdsa_release.py [--repo URL] [--readme src/crypto/pq/README.md]

Reads the pinned commit from src/crypto/pq/README.md, then lists the upstream tags with `git ls-remote`
(no account, no API token). Exit codes:
  0  no release tag upstream: the pin stays (also prints whether main has moved past the pin)
  10 at least one release tag exists: move the pin to it, re-run the ACVP vectors and pq_vectors.json
  2  the check itself failed (network, README format)
Run it before each release and before any testnet; a CI job can run it on a schedule and open an issue on 10.
"""
import argparse
import re
import subprocess
import sys

REPO = "https://github.com/pq-code-package/slhdsa-c"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repo", default=REPO)
    ap.add_argument("--readme", default="src/crypto/pq/README.md")
    a = ap.parse_args()
    try:
        readme = open(a.readme).read()
    except OSError as e:
        print("cannot read %s: %s" % (a.readme, e))
        return 2
    m = re.search(r"slhdsa-c[^\n]*?commit ([0-9a-f]{40})", readme)
    if not m:
        print("no pinned slhdsa-c commit found in %s" % a.readme)
        return 2
    pin = m.group(1)
    try:
        out = subprocess.run(["git", "ls-remote", "--tags", "--heads", a.repo], capture_output=True, text=True,
                             timeout=120, check=True).stdout
    except (subprocess.SubprocessError, OSError) as e:
        print("git ls-remote failed: %s" % e)
        return 2
    refs = dict((ref, sha) for sha, ref in (line.split("\t") for line in out.splitlines() if "\t" in line))
    tags = sorted(r[len("refs/tags/"):] for r in refs if r.startswith("refs/tags/") and not r.endswith("^{}"))
    main_sha = refs.get("refs/heads/main")
    print("pinned commit: %s" % pin)
    print("upstream main: %s%s" % (main_sha, " (same as the pin)" if main_sha == pin else " (moved past the pin)"))
    if not tags:
        print("no release tag: the pin stays (decision D-3)")
        return 0
    print("release tags: %s" % ", ".join(tags))
    print("move the pin to the newest release, update src/crypto/pq/README.md and slhdsa-c.sha256, "
          "and re-run the ACVP vectors, pq_script_tests and contrib/pq/pq_vectors_crosscheck.py")
    return 10


if __name__ == "__main__":
    sys.exit(main())
