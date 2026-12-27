#!/usr/bin/env python3
"""NOCTHOT H1: compare sweep csv files (h1_run.py output) with a reference (dev) csv row by row.
usage: h1_ana.py <dev.csv> <variant.csv> [...]   prints per variant: rows, verdict changes, rows whose highest cone offset above target (over-fire; under-fire counts 0) is more than 0.5 higher than dev's, worst row.
Over-fire = highest cone offset of any node (cone_bmt) above 0, against the dev row of the same key (peakS, the highest true node temperature, is printed as the difference)."""
import csv, sys
def load(p): return {r['key']: r for r in csv.DictReader(open(p))}
def nums(s, sep='/'):
    out = []
    for x in (s or '').split(sep):
        try: out.append(float(x))
        except ValueError: pass
    return out
def over(v, d):
    pv, pd = nums(v.get('peakS')), nums(d.get('peakS')); cv, cd = nums(v.get('cone_bmt')), nums(d.get('cone_bmt'))
    return (max(pv) - max(pd) if pv and pd else 0.0), (max(0.0, max(cv)) - max(0.0, max(cd)) if cv and cd else 0.0)
dev = load(sys.argv[1])
for p in sys.argv[2:]:
    v = load(p); n = len(v); chg = 0; bad = []; st = {}
    for k, r in v.items():
        d = dev.get(k)
        if d is None: continue
        st[r['state']] = st.get(r['state'], 0) + 1
        if r['state'] != d['state']: chg += 1
        dp, dc = over(r, d)
        if dc > 0.5: bad.append((dc, dp, k, d['state'], d['end_h'], r['state'], r['end_h']))
    bad.sort(reverse=True)
    print('%s: rows %d states %s verdict differs from dev %d, over-fires more than dev %d' % (p, n, st, chg, len(bad)))
    for b in bad[:int(__import__('os').environ.get('TOP', 6))]: print('   %+.2f cone %+.0f C  %s dev %s %s h -> %s %s h' % b)
