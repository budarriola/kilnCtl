#!/usr/bin/env python3
"""cmp_fh.py dev.csv pkg.csv final.csv : first-hold rows (fh_run.py), the three programs side by side"""
import csv, sys
P = [{(r['plant'], r['gains'], r['hold'], r['seed']): r for r in csv.DictReader(open(f))} for f in sys.argv[1:4]]
keys = sorted(set(P[0]) & set(P[1]) & set(P[2]))
def f(x): return float(x) if x not in ('', None) else float('nan')
def cnt(X, fn): return sum(1 for k in keys if fn(X[k]))
print('rows', len(keys), '          dev  d64944f98  final')
for nm, fn in (('faulted', lambda r: r['flt'] == '1'), ('unfinished', lambda r: r['fin'] == '0' and r['flt'] == '0'),
               ('first hold > 10 C too hot', lambda r: f(r['max_over']) > 10), ('first hold > 20 C too hot', lambda r: f(r['max_over']) > 20),
               ('> 5 min over +5 C', lambda r: f(r['over5_s']) > 300)):
    print('%-28s %5d %5d %5d' % (nm, *[cnt(X, fn) for X in P]))
print('worst max_over by plant/gains/hold (dev | pkg | final), seed max')
g = {}
for k in keys:
    g.setdefault(k[:3], []).append(k)
for kk in sorted(g):
    v = [max(f(X[k]['max_over']) for k in g[kk]) for X in P]
    if max(v) > 10: print(' %-9s %-8s %4s  %6.1f %6.1f %6.1f' % (*kk, *v))
