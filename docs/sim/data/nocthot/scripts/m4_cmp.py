#!/usr/bin/env python3
"""NOCTHOT M4: compare the rule variants row by row. usage: m4_cmp.py <set> <base.csv> <before.csv> <after.csv>   (base = the code before the package, before = mean-of-peers 0.85, after = highest peer 0.90)
For the restart set also the sensor rows are read from the same csv (ct = 1). Over-fire = a row whose hottest node (cone offset of the true section temperature) is more than 0.35 cone ABOVE THE TARGET and more than 0.35 cone hotter than the same row of the base code; 'worst' is that row's cone offset."""
import csv, sys
def load(p): return {r['key'].rstrip('_'): r for r in csv.DictReader(open(p))}
def cones(r):
    try: return [float(x) for x in (r.get('cone_bmt') or '').split('/')]
    except ValueError: return []
def top(r):
    c = cones(r); return max(c) if c else None
def same_end(a, b):   # as the reference: state, end within 0.5 h, every node cone within 0.3
    if a['state'] != b['state']: return False
    try: dh = abs(float(a['end_h'] or 0) - float(b['end_h'] or 0))
    except ValueError: return False
    ca, cb = cones(a), cones(b)
    dc = max(abs(x - y) for x, y in zip(ca, cb)) if ca and cb and len(ca) == len(cb) else 0.0
    return dh <= 0.5 and dc <= 0.3
def counts(rows): 
    from collections import Counter; c = Counter(r['state'] for r in rows); return ' '.join('%s %d' % (k, c[k]) for k in sorted(c))
def overfire(v, base, thr=0.35):
    n, worst, wk = 0, 0.0, ''
    for k, r in v.items():
        b = base.get(k)
        if not b: continue
        tv, tb = top(r), top(b)
        if tv is None or tb is None: continue
        if tv > thr and tv - tb > thr:   # over target by more than the owner band AND hotter than the base row
            n += 1
            if tv > worst: worst, wk = tv, k
    return n, worst, wk
if __name__ == '__main__':
    st = sys.argv[1]; base, bef, aft = (load(p) for p in sys.argv[2:5])
    print('set %s: rows base %d before %d after %d' % (st, len(base), len(bef), len(aft)))
    for nm, v in (('base', base), ('before (mean 0.85)', bef), ('after (highest 0.90)', aft)):
        n, w, wk = overfire(v, base)
        ab = sum(1 for r in v.values() if top(r) is not None and top(r) > 0.35)
        print('  %-22s %s | over-fire rows (above +0.35 cone and hotter than base): %d (worst %+.2f %s); any row above +0.35: %d' % (nm, counts(v.values()), n, w, wk, ab))
    diff = [(k, bef[k], aft[k]) for k in aft if k in bef and not same_end(bef[k], aft[k])]
    print('  rows that differ after vs before: %d' % len(diff))
    for k, b, a in diff: print('    %s: before %s %s h %s -> after %s %s h %s (base %s %s h %s)' % (k, b['state'], b['end_h'], b['cone_bmt'], a['state'], a['end_h'], a['cone_bmt'], base.get(k, {}).get('state'), base.get(k, {}).get('end_h'), base.get(k, {}).get('cone_bmt')))
    if st == 'restart':
        rep = lost = elig = 0
        for k, r in aft.items():
            if r['ct'] != '0': continue
            ref = aft.get(k.replace('_0_', '_1_', 1))   # key: plant_cone_ct_...
            if not ref or ref['state'] != 'DONE': continue
            elig += 1
            b = bef[k]; a = r
            if same_end(b, ref) and not same_end(a, ref): lost += 1
            if not same_end(b, ref) and same_end(a, ref): rep += 1
        print('  restart rows where the sensor kiln completes: %d; repaired (ends as the sensor kiln after, not before): %d; lost: %d' % (elig, rep, lost))
