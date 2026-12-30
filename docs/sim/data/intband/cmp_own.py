#!/usr/bin/env python3
"""cmp_own.py dev.csv pkg.csv final.csv [more triples as dev,pkg,final ...] : owner-kiln rows (ok3_3z, ok3_1z; ib_run.py with RX_START_C), the three programs side by side"""
import csv, sys
def load(fs):
    d = {}
    for f in fs.split(','):
        for r in csv.DictReader(open(f)): d[(r['plant'], r['prof'], r['gains'], r['event'])] = r
    return d
P = [load(a) for a in sys.argv[1:4]]
keys = sorted(set(P[0]) & set(P[1]) & set(P[2]))
def cones(r): return [float(x) for x in r['cone'].split('/')] if r['cone'] else [0.0]
def fault(r): return r['flt'] == '1'
def unfin(r): return r['fin'] == '0' and r['flt'] == '0'
tests = (('rows', lambda r: True), ('ended in a fault', fault), ('not finished', unfin),
         ('more than 3 cones short', lambda r: r['fin'] == '1' and min(cones(r)) < -3), ('0.35 to 3 short', lambda r: r['fin'] == '1' and -3 <= min(cones(r)) < -0.35),
         ('over +0.35', lambda r: max(cones(r)) > 0.35))
for plant in ('both', 'ok3_3z', 'ok3_1z'):
    ks = [k for k in keys if plant == 'both' or k[0] == plant]
    print(plant, ' dev pkg final')
    for nm, fn in tests: print('  %-26s %4d %4d %4d' % (nm, *[sum(1 for k in ks if fn(X[k])) for X in P]))
print('rows where final faults or ends more than 3 cones short (dev | pkg | final):')
for k in keys:
    if any(fault(X[k]) or (X[k]['fin'] == '1' and min(cones(X[k])) < -3) for X in (P[2],)):
        print(' ', k, ' | '.join('%s %s %s' % (X[k]['end_h'], X[k]['cone'], X[k]['trip']) for X in P))
