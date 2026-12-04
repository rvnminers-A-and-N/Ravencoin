#!/bin/bash
#
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# Check that no window of the GUI gives one key combination to two actions or shortcuts.
# Run it on the merged tree of all GUI branches: each branch alone can pass.

export LC_ALL=C
cd "$(dirname "${BASH_SOURCE[0]}")/../../src/qt" || exit 1
python3 - <<'PY'
import glob, re, sys
KEY = re.compile(r'(setShortcut|new QShortcut)\s*\(\s*QKeySequence\s*\(([^()]*)\)')
fail = False
for path in sorted(glob.glob('*.cpp')):
    seen = {}
    for number, line in enumerate(open(path, encoding='utf8'), 1):
        for _, keys in KEY.findall(line):
            parts = [p.strip() for p in keys.split('+')]
            if not all(p.startswith('Qt::') for p in parts):
                continue  # a standard key or a translated string
            combo = '+'.join(sorted(p[4:] for p in parts))
            if combo in seen:
                print('%s:%d: %s is also used on line %d' % (path, number, combo, seen[combo]))
                fail = True
            seen.setdefault(combo, number)
sys.exit(1 if fail else 0)
PY
