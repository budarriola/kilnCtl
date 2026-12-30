#!/usr/bin/env python3
"""lb_ceil2.py <dir>: per row (ok3 cone 6 slip 8, cone 10 slip 0) the rule's end (hours after the window start, cone per zone) against the ceiling run at the same time, and the time the ceiling needs to reach cone -0.35 in each zone."""
import re, glob, csv
def lines(f):
    return [(int(m.group(1)), [float(m.group(i)) for i in (2, 3, 4, 5, 6, 7)]) for m in re.finditer(r'^CEIL t (\d+) s \(\+[\d.]+ h\) S (\S+) (\S+) (\S+) cone (\S+) (\S+) (\S+)', open(f).read(), re.M)]
d = 'C:/wt/leadb2_tr/ce'
for cone, sl in (('6', '8.0'), ('10', '0.0')):
    ce = lines(glob.glob('%s/ceil_ok3_%s_*.out' % (d, cone))[0]); t0 = ce[0][0]
    for n in ('rule', 'd25'):
        r = list(csv.DictReader(open('%s/%s%s.csv' % (d, n, cone))))[0]; res = re.search(r'RESULT .*', open(glob.glob('%s/%s_ok3_%s_*.out' % (d, n, cone))[0]).read()).group(0)
        endh = float(r['end_h']); te = endh * 3600
        c = min(ce, key=lambda x: abs(x[0] - te))
        print('cone %s %s: ends %.2f h (window +%.2f h), cones at end %s; ceiling at that time cones %s (S %s), true heat-work offset' % (cone, n, endh, (te - t0) / 3600, r['cones'], '/'.join('%+.2f' % v for v in c[1][3:]), '/'.join('%.0f' % v for v in c[1][:3])))
    for zi, nm in enumerate(('bottom', 'middle', 'top')):
        hit = next((x for x in ce if x[1][3 + zi] >= -0.35), None)
        print('  ceiling: %s zone reaches cone -0.35 at +%s h, S %s' % (nm, '%.2f' % ((hit[0] - t0) / 3600) if hit else 'not within the window', '%.0f' % hit[1][zi] if hit else ''))
