#!/usr/bin/env python
"""fs_tab.py a.csv [b.csv ...]: fixed / not fixed table of weak-kiln rows. Cone inside +-0.35 and finished = ok; faulted; over = finished with cone > +0.35; under = finished with cone < -0.35."""
import csv, sys, collections
def cls(r):
    if r.get('faulted') == '1': return 'fault'
    if r.get('finished') != '1': return 'unfinished'
    try: c = float(r['cone'])
    except: return 'unk'
    return 'ok' if abs(c) <= 0.35 else ('over' if c > 0 else 'under')
for fn in sys.argv[1:]:
    rows = list(csv.DictReader(open(fn)))
    by = collections.defaultdict(collections.Counter)
    for r in rows: by[(r['power'], r['ct'])][cls(r)] += 1
    print(fn, len(rows))
    for k in sorted(by): print('  power %s ct %s: %s' % (k[0], k[1], dict(by[k])))
    fs = sum(1 for r in rows if r.get('finshort')); print('  finshort rows', fs)
