#!/usr/bin/env python3
"""survey table: usage cd_tab.py a.csv [b.csv]  -> per (plant,gains) worst read_a2h / node_a2h by first ramp; with b: difference b - a"""
import sys, csv, collections
def load(f): return {(r['plant'], r['gains'], r['rate'], r['start'], r['sheath']): r for r in csv.DictReader(open(f))}
a = load(sys.argv[1]); b = load(sys.argv[2]) if len(sys.argv) > 2 else None
agg = collections.defaultdict(lambda: [-999, -999, -999])
for k, r in a.items():
    if r['trip'] or (b is not None and b[k]['trip']): continue
    g = (k[0], k[1], k[2])
    for i, c in enumerate(('read_a2h', 'node_a2h', 'read_c200')):
        v = float(r[c]) if r.get(c) not in (None, '') else -999
        if b is not None:
            w = float(b[k][c]) if b[k].get(c) not in (None, '') else -999
            v = w - v
        agg[g][i] = max(agg[g][i], v)
print('plant gains rate | worst reading-plan 2h | worst node-plan 2h | worst reading-plan while reading under 200 C (rows with a trip left out)' + (' (CHANGE b-a, worst)' if b else ''))
for g in sorted(agg, key=lambda g: (g[0], g[1], int(g[2]))): print('%-9s %-11s %4s | %6.1f %6.1f %6.1f' % (g + tuple(agg[g])))
trip = collections.Counter(r['trip'].split('@')[0] for r in a.values() if r['trip']); print('trips', dict(trip))
