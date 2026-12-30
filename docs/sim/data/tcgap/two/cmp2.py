#!/usr/bin/env python3
"""usage: cmp2.py <dev.csv> <new.csv> [base.csv]: per row dev against new (state, ending guard, cones), and each against the same row without a gap (base_end_s.csv)."""
import csv, sys, os
def load(f): return {r['key']: r for r in csv.DictReader(open(f))}
dev, new = load(sys.argv[1]), load(sys.argv[2])
base = {r['key']: r for r in csv.DictReader(open(sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'base_end_s.csv')))}
def cone(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return None
def desc(r): return r['state'] + ('(' + (r.get('detail') or '').split(' (')[0] + (' @' + str(round(float(r['end_s']) - float(r['inj_t'] or 0))) if r['state'] == 'FAULT' and r['inj_t'] else '') + ')' if r['state'] in ('FAULT', 'FINSHORT') else '')
def ok(r, b):   # ends as the no-gap row: same state, cones within 0.05
    if r['state'] != b['state']: return False
    c1, c2 = cone(r), cone(b)
    return c1 is not None and c2 is not None and max(abs(x - y) for x, y in zip(c1, c2)) <= 0.05
out = []
for k in dev:
    if k not in new: continue
    d, n = dev[k], new[k]
    tk = k.split('_'); ix = [i for i, t in enumerate(tk) if t in ('m300', 'm100', 'm30', 'hold')][0]
    bk = '_'.join(tk[:ix]) + '_none_oz0_0'
    b = base.get(bk)
    pl = k.split('_')[0]
    out.append((k, desc(d), desc(n), b and ok(d, b), b and ok(n, b), d['cones'], n['cones']))
for o in out: print('%-44s dev %-26s new %-26s asNoGap dev=%s new=%s' % (o[0], o[1], o[2], o[3], o[4]))
print('rows', len(out), 'differ', sum(1 for o in out if o[1] != o[2] or o[5] != o[6]), 'new=asNoGap', sum(1 for o in out if o[4]), 'dev=asNoGap', sum(1 for o in out if o[3]))
