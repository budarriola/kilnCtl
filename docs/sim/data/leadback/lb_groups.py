#!/usr/bin/env python3
"""lb_groups.py name=glob ... (first = today): per variant, over all rows and over the slip rows of the healthy groups.
worst(row) = largest |cone| over the non-slipped zones of a finished or finished-short row (the slipped zone is the top when slip > 0); fault or unfinished = infinity.
A group (plant, cone, power, sensors) is healthy when today's row with slip 0 finishes with every zone within 0.35 cone.
cured = today worst > 0.35 and variant worst <= 0.35; regressed = variant worst > 0.35 and at least 0.25 above today's worst (marginal moves across 0.35 are not counted)."""
import sys, math, importlib.util, collections
spec = importlib.util.spec_from_file_location('t', __file__.replace('lb_groups', 'lb_tab')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
V = [(a.split('=', 1)[0], {r['key']: r for r in t.load(a.split('=', 1)[1])}) for a in sys.argv[1:] if '=' in a]
base = V[0][1]
def grp(r): return (r['plant'], r['cone'], r['pwr'], r['ct'])
def worst(r):
    c = t.cones(r)
    if not c or r['state'] not in ('FINISHED', 'FINSHORT'): return math.inf
    sl = int(r.get('zone') or 2) if float(r.get('slip') or 0) > 0 else -1
    return max(abs(v) for i, v in enumerate(c) if i != sl)
healthy = {grp(r) for r in base.values() if float(r['slip']) == 0 and r['state'] == 'FINISHED' and worst(r) <= 0.35}
def line(name, d, keys):
    c = collections.Counter(t.cls(d[k]) for k in keys); under = c['under'] + c['under_short']
    cur = sum(1 for k in keys if worst(base[k]) > 0.35 and worst(d[k]) <= 0.35)
    reg = sum(1 for k in keys if worst(d[k]) > 0.35 and worst(d[k]) - worst(base[k]) >= 0.25)
    nf = sum(1 for k in keys if base[k]['state'] != 'FAULT' and d[k]['state'] == 'FAULT')
    return '| %s | %d | %d | %d | %d | %d | %d | %d | %d | %d |' % (name, len(keys), c['ok'] + c['ok_short'], c['over'], under, c['fault'] + c['fault_g3'], c['unfinished'], cur, reg, nf)
H = '| variant | rows | within 0.35 | lead over | under (finished or short) | fault | unfinished | cured vs today | regressed vs today | new faults |\n|' + '---|' * 10
print('all rows (%d keys)' % len(base)); print(H)
for name, d in V: print(line(name, d, list(base)))
hk = [k for k, r in base.items() if grp(r) in healthy and float(r['slip']) > 0]
print('\nslip rows of the %d healthy groups of %d' % (len({grp(base[k]) for k in hk}), len({grp(r) for r in base.values()}))); print(H)
for name, d in V: print(line(name, d, hk))
