#!/usr/bin/env python3
"""list_name_assets.py rvn|evr out.md out.json [container]

Lists the assets on main net that are names under the names rules (docs/proposals/names.md, N-1): roots LABEL.RVN (or
LABEL.EVR) whose label is A-Z, 0-9 and _ (no dot, no _ at either end, no __, at most 26 characters), and sub-assets of those
whose parts follow the same rule. Needs a synced node with its RPC; no index (listassets reads the asset database). Holders
are not listed: that needs -assetindex. Runs the node's own cli in its container (docker exec), so no credentials pass here.
"""
import json, re, subprocess, sys, collections, datetime
D, OUT_MD, OUT_JSON = sys.argv[1:4]
C = sys.argv[4] if len(sys.argv) > 4 else f'sisyphus-mainnet-{D}'
CLI = ['docker', 'exec', C, 'raven-cli' if D == 'rvn' else 'evrmore-cli', '-datadir=/data']
SUF = '.RVN' if D == 'rvn' else '.EVR'
def cli(*a):
    return json.loads(subprocess.run(CLI + [json.dumps(x) if not isinstance(x, str) else x for x in a], capture_output=True, text=True, check=True).stdout)
LABEL = re.compile(r'^[A-Z0-9](?:[A-Z0-9_]*[A-Z0-9])?$')
def label_ok(t): return bool(LABEL.match(t)) and '__' not in t
def is_name(a):
    root, _, rest = a.partition('/')
    if not root.endswith(SUF): return False
    lab = root[:-len(SUF)]
    if not label_ok(lab) or len(lab) > 30 - len(SUF): return False
    return all(label_ok(p) for p in rest.split('/')) if rest else True
def skeleton(t):
    s = ''; i = 0
    while i < len(t):
        if t[i:i+2] == 'RN': s += 'M'; i += 2; continue
        if t[i:i+2] == 'VV': s += 'W'; i += 2; continue
        s += {'0': 'O', '1': 'I', 'L': 'I', '5': 'S', '2': 'Z', '8': 'B', '6': 'G'}.get(t[i], t[i]); i += 1
    return s
height = cli('getblockcount')
names = []; start = 0; step = 50000; total = 0
while True:
    chunk = cli('listassets', '*', False, step, start)
    total += len(chunk)
    names += [a for a in chunk if is_name(a)]
    if len(chunk) < step: break
    start += step
# the "*.RVN*" pattern of listassets is a prefix match only, so everything is read and filtered here
rows = []
for n in sorted(names):
    d = cli('listassets', n, True).get(n, {})
    rows.append({'name': n, 'amount': d.get('amount'), 'units': d.get('units'), 'reissuable': d.get('reissuable'),
                 'has_ipfs': d.get('has_ipfs'), 'ipfs_hash': d.get('ipfs_hash', ''), 'block_height': d.get('block_height')})
groups = collections.defaultdict(list)
for r in rows: groups[skeleton(r['name'])].append(r['name'])
look = [g for g in groups.values() if len(g) > 1]
json.dump({'chain': D, 'height': height, 'assets_read': total, 'names': rows, 'look_alike_groups': look}, open(OUT_JSON, 'w'), indent=1)
with open(OUT_MD, 'w') as f:
    f.write(f'# Existing {SUF} assets on {"Ravencoin" if D == "rvn" else "Evrmore"} main net that are names\n\n')
    f.write(f'Read {datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d %H:%M} UTC at height {height}: {total} assets in the asset database, '
            f'{len(rows)} are names under docs/proposals/names.md (N-1). Made with tools/list_name_assets.py. Holders are not listed '
            f'(needs -assetindex); whoever holds NAME! decides where each points.\n\n')
    if look:
        f.write('Look-alike groups (same skeleton, section 5 of the proposal): ' + '; '.join(', '.join(g) for g in look) + '\n\n')
    f.write('| Name | Amount | Units | Reissuable | IPFS | Issued at height |\n|---|---|---|---|---|---|\n')
    for r in rows:
        f.write(f"| {r['name']} | {r['amount']} | {r['units']} | {'yes' if r['reissuable'] else 'no'} | {r['ipfs_hash'] if r['has_ipfs'] else '-'} | {r['block_height']} |\n")
print(D, height, total, len(rows), 'look-alike groups:', len(look))
