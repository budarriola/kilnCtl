#!/usr/bin/env python3
"""NOCTHOT H1: per variant, the rows that differ from a reference csv (the sensor kiln or dev): state, end time more than 0.5 h, any node cone more than 0.3.
usage: h1_ref.py <ref.csv> <variant.csv> [...]"""
import csv, sys
def load(p): return {r['key'].replace('_0_', '_1_', 1) if False else r['key']: r for r in csv.DictReader(open(p))}
def cones(r): return [float(x) for x in (r.get('cone_bmt') or '').split('/') if x.replace('.', '', 1).lstrip('+-').isdigit()]
ref = load(sys.argv[1])
def norm(k): return k
for p in sys.argv[2:]:
    v = load(p); diff = []; same = 0
    for k, r in v.items():
        kr = k
        d = ref.get(kr) or ref.get(k.replace('_0_', '_1_', 1)) or ref.get(k.replace('_1_', '_0_', 1))
        if d is None: continue
        cv, cd = cones(r), cones(d)
        dc = max(abs(a - b) for a, b in zip(cv, cd)) if cv and cd and len(cv) == len(cd) else 0.0
        dh = abs(float(r['end_h'] or 0) - float(d['end_h'] or 0))
        if r['state'] != d['state'] or dh > 0.5 or dc > 0.3: diff.append((k, d['state'], d['end_h'], d['cone_bmt'], r['state'], r['end_h'], r['cone_bmt']))
        else: same += 1
    print('%s: %d rows, %d as the reference, %d differ' % (p, len(v), same, len(diff)))
    for t in diff: print('   %s: ref %s %s h %s -> %s %s h %s' % t)
