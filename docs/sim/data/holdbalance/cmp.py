#!/usr/bin/env python3
"""cmp.py base.csv new.csv [out.md]: per row largest absolute zone cone error (working zones), base vs new; gate lines. Host simulation only."""
import csv, sys
def load(f):
    d = {}
    for r in csv.DictReader(open(f)):
        k = (r['plant'], r['cone'], r['hold'], r['pwr'], r['event'])
        try: z = [float(r['cone_' + c]) for c in 'bmt']
        except ValueError: z = None
        d[k] = (z, r['flt'], r['fin'], r['end_h'], r['refused'], r['zones'])
    return d
a, b = load(sys.argv[1]), load(sys.argv[2]); out = []
st = dict(n=0, better=0, worse=0, w05=0, newout=0, newflt=0, longer=0, maxb=0, maxn=0, same=0)
def mx(z, nz): return max(abs(x) for x in (z if nz > 1 else z[1:2])) if z else None
for k in sorted(a):
    if k not in b: continue
    za, fa, _, ha, ra, nz = a[k]; zb, fb, _, hb, rb, _ = b[k]; nz = int(nz)
    if za is None or zb is None: continue
    ma, mb = mx(za, nz), mx(zb, nz); st['n'] += 1
    if abs(ma - mb) < 1e-9 and za == zb: st['same'] += 1
    if mb < ma - 0.005: st['better'] += 1
    if mb > ma + 0.005: st['worse'] += 1
    if mb > ma + 0.05: st['w05'] += 1; out.append('| %s | %.2f | %.2f | %s | %s |' % ('/'.join(k), ma, mb, za, zb))
    if fb == '1' and fa != '1': st['newflt'] += 1; out.append('| NEWFAULT %s |' % '/'.join(k))
    try:
        if float(hb) > float(ha) + 1e-6 and (mb > ma + .005): st['longer'] += 1
    except ValueError: pass
    st['maxb'] = max(st['maxb'], ma); st['maxn'] = max(st['maxn'], mb)
    if (max(zb) > 0.35 and not max(za) > 0.35 and min(za) >= -0.35 and False) : pass
    def side(z): return (max(z) > 0.35, min(z) < -0.35)
    for sa, sb, sg in zip(side(za), side(zb), (max(za), -min(za))): pass
    oa, ub = side(za), side(zb)
    if (ub[0] and not oa[0] and not (max(za) < -min(za))) or (ub[1] and not oa[1] and not (-min(za) < max(za))): st['newout'] += 1
print(st); print('| row | base max abs | new max abs | base zones | new zones |'); print('|---|---|---|---|---|'); print('\n'.join(out))
