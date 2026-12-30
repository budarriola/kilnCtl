#!/usr/bin/env python3
"""cmp3.py new.csv dev1.csv [dev2.csv ...]: the INTBAND gate numbers (no-model rows) and the rows worse than dev, over the rows both have."""
import csv, sys, re
def load(f): return {(r['plant'], r['prof'], r['gains'], r['event']): r for r in csv.DictReader(open(f))}
N = load(sys.argv[1]); D = {}
for f in sys.argv[2:]: D.update(load(f))
def cones(r): return [float(x) for x in r['cone'].split('/')] if r['cone'] else None
def pausej(ev):
    m = re.match(r'pause(\d+)@', ev); return int(m.group(1)) / 3600.0 if m else 0.0
def fault(r): return r['flt'] == '1'
def unfin(r): return r['fin'] == '0' and r['flt'] == '0'
def short3(r): c = cones(r); return r['fin'] == '1' and c is not None and min(c) < -3.0
def over(r): c = cones(r); return c is not None and max(c) > 0.35
def usable(r): return not fault(r) and not unfin(r) and not short3(r) and r['fin'] == '1'
keys = [k for k in N if k in D and k[2] != 'model']
print('no-model rows new', len([k for k in N if k[2] != 'model']), 'with dev row', len(keys))
def cnt(f, X): return sum(1 for k in keys if f(X[k]))
for name, f in (('fault', fault), ('not finished', unfin), ('more than 3 cones short', short3), ('over +0.35 cone', over)):
    print('%-26s dev %3d  new %3d' % (name, cnt(f, D), cnt(f, N)))
und = [k for k in keys if k[3] == 'none']
print('undisturbed %d: fault or >3 cones short: dev %d new %d' % (len(und), sum(1 for k in und if fault(D[k]) or short3(D[k]) or unfin(D[k])), sum(1 for k in und if fault(N[k]) or short3(N[k]) or unfin(N[k]))))
costs = {'dev': [], 'new': []}
for nm, X in (('dev', D), ('new', N)):
    for k in keys:
        if k[3] == 'none': continue
        u = X.get((k[0], k[1], k[2], 'none'))
        r = X[k]
        if u and u['fin'] == '1' and r['fin'] == '1' and u['end_h'] and r['end_h']: costs[nm].append((float(r['end_h']) - float(u['end_h']) - pausej(k[3])) * 60)
for nm, c in costs.items():
    c.sort(); n = len(c)
    print('%s event rows with an undisturbed row: %d, cost > 15 min: %d, p90 %.0f min, worst %.0f min' % (nm, n, sum(1 for x in c if x > 15), c[int(n * 0.9)] if n else 0, c[-1] if n else 0))
print('== worse than dev (dev usable; new fault, not finished or > 3 cones short)')
for k in keys:
    if usable(D[k]) and (fault(N[k]) or unfin(N[k]) or short3(N[k])): print(' ', k, 'dev', D[k]['end_h'], D[k]['cone'], '| new', N[k]['end_h'], N[k]['cone'], N[k]['trip'])
print('== newly over +0.35 (dev not)')
for k in keys:
    if over(N[k]) and not over(D[k]): print(' ', k, 'dev', D[k]['cone'], '| new', N[k]['cone'])
