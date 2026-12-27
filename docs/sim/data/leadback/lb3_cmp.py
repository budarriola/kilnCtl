#!/usr/bin/env python3
"""lb3_cmp.py <base csv glob> <new csv glob> [--list]: LEADBACK round 3 gate. Per row (same key): state change, new faults, rows within 0.35 cone that got worse by more than 0.1 cone,
zones over +0.35 cone that were not before, rows that changed at all, the time added. Slipped zone excluded from the cone tests (its own error carries the slip)."""
import sys, importlib.util, collections
spec = importlib.util.spec_from_file_location('t', __file__.replace('lb3_cmp', 'lb_tab')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
B = {r['key']: r for r in t.load(sys.argv[1])}; V = {r['key']: r for r in t.load(sys.argv[2])}; LIST = '--list' in sys.argv
def zs(r):
    c = t.cones(r)
    if not c or r['state'] not in ('FINISHED', 'FINSHORT'): return None
    sl = int(r.get('zone') or 2) if float(r.get('slip') or 0) > 0 else -1
    return [v for i, v in enumerate(c) if i != sl]
def worst(z): return max(abs(v) for v in z)
cnt = collections.Counter(); out = collections.defaultdict(list)
for k, b in B.items():
    v = V.get(k)
    if v is None: continue
    cnt['rows'] += 1
    same = (b['state'], b['cones'], b['end_h'], b['detail']) == (v['state'], v['cones'], v['end_h'], v['detail'])
    if same: cnt['identical'] += 1; continue
    cnt['changed'] += 1
    zb, zv = zs(b), zs(v)
    line = '%-40s %-9s %-26s %6s h | %-9s %-26s %6s h %s %s' % (k, b['state'], b['cones'], b['end_h'], v['state'], v['cones'], v['end_h'], v['detail'][:30], ('trip %s h' % v['trip_h']) if v['trip_h'] else '')
    if v['state'] == 'FAULT' and b['state'] != 'FAULT': cnt['NEW_FAULT'] += 1; out['new fault'].append(line)
    if b['state'] == 'FAULT' and v['state'] != 'FAULT': cnt['fault_cured'] += 1; out['fault removed'].append(line)
    if b['state'] == 'FAULT' and v['state'] == 'FAULT' and b['detail'] != v['detail']: out['fault changed'].append(line)
    if zb and zv and worst(zb) <= 0.35 and worst(zv) - worst(zb) > 0.1: cnt['WORSE_IN_BAND'] += 1; out['within 0.35 worse >0.1'].append(line)
    if zv and max(zv) > 0.35 and not (zb and max(zb) > 0.35): cnt['NEW_OVER'] += 1; out['new over +0.35'].append(line)
    if zb and zv and worst(zb) > 0.35 and worst(zv) <= 0.35: cnt['cured_to_band'] += 1; out['cured to band'].append(line)
    if (zb is None) and zv and worst(zv) <= 0.35: cnt['cured_to_band'] += 1; out['cured to band'].append(line)
    if zb and zv and worst(zb) <= 0.35 and worst(zv) > 0.35 and worst(zv) - worst(zb) <= 0.1: out['into band edge'].append(line)
    if b['state'] in ('FINISHED', 'FINSHORT') and v['state'] in ('FINISHED', 'FINSHORT') and b['end_h'] and v['end_h']: out['dt'].append((float(v['end_h']) - float(b['end_h']), line))
    if b['state'] == 'FINSHORT' and v['state'] != 'FINSHORT': out['finshort -> other'].append(line)
    if b['state'] != 'FINSHORT' and v['state'] == 'FINSHORT': out['other -> finshort'].append(line)
print(dict(cnt))
for k, l in out.items():
    if k == 'dt':
        d = sorted(x[0] for x in l); print('end time change over changed rows finishing both: n %d, max %+.2f h, min %+.2f h' % (len(d), d[-1], d[0]) if d else 'none'); 
        if LIST: [print('  ', x[1]) for x in sorted(l, reverse=True)[:8]]
        continue
    print('== %s: %d' % (k, len(l)))
    if LIST or len(l) <= 12: [print('  ', x) for x in l]
