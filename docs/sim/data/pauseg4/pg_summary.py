#!/usr/bin/env python3
"""Counts of paused rows that ended in a fault, production (prod_*.csv) against the prototype fix (fix_*.csv). usage: python pg_summary.py   (run in this folder)"""
import csv, collections
def summ(f):
    R = list(csv.DictReader(open(f))); base = {r['plant']: r for r in R if r['level'] == 'none'}; S = collections.OrderedDict()
    for r in R:
        if r['level'] == 'none' or r['pause_ok'] != '1': continue
        v = S.setdefault(r['plant'], [0, 0, 0]); v[0] += 1
        if r['flt'] == '1': v[1] += 1
        if r['flt'] == '1' and r['trip_guard'] == 'guard 4': v[2] += 1
    return S, base
for tag in ('cone6', 'cone04'):
    s0, b0 = summ('prod_%s.csv' % tag); s3, _ = summ('fix_%s.csv' % tag); print(tag)
    for k in s0: print('  %-18s paused %3d | production faulted %3d (guard 4 %3d) | fix faulted %3d (guard 4 %3d) | no-pause row: faulted %s cone %s' % (k, s0[k][0], s0[k][1], s0[k][2], s3[k][1], s3[k][2], b0[k]['flt'], b0[k]['cone']))
