#!/usr/bin/env python3
"""lb_cmp.py <baseline glob> <variant glob>...: row-by-row transitions against the baseline (same key), the over-fired and under-fired zone counts, time and relay edges."""
import sys, importlib.util, collections
spec = importlib.util.spec_from_file_location('t', __file__.replace('lb_cmp', 'lb_tab')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
def zones(r):
    c = t.cones(r)
    if not c or r['state'] not in ('FINISHED', 'FINSHORT'): return None
    sl = int(r.get('zone') or 2) if float(r.get('slip') or 0) > 0 else -1
    return [v for i, v in enumerate(c) if i != sl]
base = {r['key']: r for r in t.load(sys.argv[1])}
print('| variant | rows | fault -> not fault | not fault -> fault | new rows with a lead above +0.35 | rows with a lead above +0.35 (base) | rows with a non-slipped zone below -0.35 (base -> variant) | mean end time change h (finished both) | mean relay edges change %% |'); print('|' + '---|' * 9)
for a in sys.argv[2:]:
    name, pat = a.split('=', 1); rows = t.load(pat); f2n = n2f = 0; newov = ov = ovb = 0; ub = uv = 0; dh = []; dons = []
    for r in rows:
        b = base[r['key']]
        if b['state'] == 'FAULT' and r['state'] != 'FAULT': f2n += 1
        if b['state'] != 'FAULT' and r['state'] == 'FAULT': n2f += 1
        zb, zv = zones(b), zones(r)
        if zb and max(zb) > 0.35: ovb += 1
        if zv and max(zv) > 0.35:
            ov += 1
            if not (zb and max(zb) > 0.35): newov += 1
        if zb and min(zb) < -0.35: ub += 1
        if zv and min(zv) < -0.35: uv += 1
        if b['state'] == 'FINISHED' and r['state'] == 'FINISHED' and b['end_h'] and r['end_h']: dh.append(float(r['end_h']) - float(b['end_h']))
        if b['ons'] != '' and r['ons'] != '' and int(b['ons']) > 0 and b['state'] in ('FINISHED','FINSHORT') and r['state'] in ('FINISHED','FINSHORT'): dons.append(100.0 * (int(r['ons']) - int(b['ons'])) / int(b['ons']))
    print('| %s | %d | %d | %d | %d | %d (%d) | %d -> %d | %+.2f | %+.1f |' % (name, len(rows), f2n, n2f, newov, ov, ovb, ub, uv, sum(dh) / max(1, len(dh)), sum(dons) / max(1, len(dons))))
