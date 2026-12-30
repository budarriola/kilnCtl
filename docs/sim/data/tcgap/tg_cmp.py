#!/usr/bin/env python3
"""TCGAP row-by-row comparison of a variant against today: usage tg_cmp.py today.csv variant.csv [--all]. Prints rows whose verdict (tg_sum.verdict, against the no-dropout baseline) changed, and a better/same/worse count (worse = more severe verdict, or same verdict class with a zone cone more than 0.35 away)."""
import sys, csv
from tg_sum import load, verdict
RANK = {'ok': 0, 'slow': 1, 'worse': 2, 'short': 3, 'basefault': 0, 'unfin': 4, 'fault': 5, 'refused': 5}
a, b = load(sys.argv[1]), load(sys.argv[2]); cnt = {'better': 0, 'same': 0, 'worse': 0}; ch = []
for k, r in b.items():
    if r['phase'] == 'none' or k not in a: continue
    bb = b.get('_'.join((r['plant'], r['cone'], 'none', '0', '0', '0'))); ba = a.get('_'.join((r['plant'], r['cone'], 'none', '0', '0', '0')))
    if not bb or not ba: continue
    va, vb = verdict(a[k], ba), verdict(r, bb)
    d = RANK[vb] - RANK[va]; cnt['better' if d < 0 else 'worse' if d > 0 else 'same'] += 1
    if va != vb or '--all' in sys.argv: ch.append((k, va, vb, a[k]['end_h'], r['end_h'], a[k].get('cones'), r.get('cones')))
print(cnt)
for c in ch: print(' | '.join(str(x) for x in c))
