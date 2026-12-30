#!/usr/bin/env python3
"""lb_rows.py <today glob> <variant glob> [cured|regressed|newfault|all]: the rows that moved (worst non-slipped zone, same definition as lb_groups.py), biggest move first."""
import sys, math, importlib.util
spec = importlib.util.spec_from_file_location('t', __file__.replace('lb_rows', 'lb_tab')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
def worst(r):
    c = t.cones(r)
    if not c or r['state'] not in ('FINISHED', 'FINSHORT'): return math.inf
    sl = int(r.get('zone') or 2) if float(r.get('slip') or 0) > 0 else -1
    return max(abs(v) for i, v in enumerate(c) if i != sl)
B = {r['key']: r for r in t.load(sys.argv[1])}; V = {r['key']: r for r in t.load(sys.argv[2])}; what = sys.argv[3] if len(sys.argv) > 3 else 'regressed'
out = []
for k, b in B.items():
    v = V[k]; wb, wv = worst(b), worst(v)
    if what == 'regressed' and wv > 0.35 and wv - wb >= 0.25: out.append((wv - wb if wv < 1e9 else 99, k))
    if what == 'cured' and wb > 0.35 and wv <= 0.35: out.append((wb - wv if wb < 1e9 else 99, k))
    if what == 'newfault' and b['state'] != 'FAULT' and v['state'] == 'FAULT': out.append((99, k))
for d, k in sorted(out, reverse=True): print('%-34s %-9s %s -> %-9s %s %s' % (k, B[k]['state'], B[k]['cones'], V[k]['state'], V[k]['cones'], V[k].get('detail', '')[:40]))
print(len(out), what)
