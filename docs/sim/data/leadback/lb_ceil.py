#!/usr/bin/env python3
"""lb_ceil.py <cone> <dir>: table of the CEIL lines (true sensor node C and heat-work cone offset per zone, bottom/mid/top) at chosen hours after the start of the window, for the files rule_*, d25_*, ceil_* in <dir>."""
import re, sys, glob
cone, d = sys.argv[1], sys.argv[2]
HS = [0, 1, 2, 3, 4, 6, 8, 11]
def load(n):
    f = glob.glob('%s/%s_ok3_%s_*.out' % (d, n, cone))[0]; L = {}
    for m in re.finditer(r'^CEIL t (\d+) s \(\+([\d.]+) h\) S (\S+) (\S+) (\S+) cone (\S+) (\S+) (\S+)', open(f).read(), re.M): L[round(float(m.group(2)))] = m.groups() if abs(float(m.group(2)) - round(float(m.group(2)))) < 0.01 else L.get(round(float(m.group(2))))
    return L
print('| +h | ' + ' | '.join(n for n in ('rule on today', 'rule + floor 25', 'ceiling (full power, no rule, no guard)')) + ' |'); print('|---|---|---|---|')
D = {n: load(n) for n in ('rule', 'd25', 'ceil')}
for h in HS:
    cells = []
    for n in ('rule', 'd25', 'ceil'):
        g = D[n].get(h)
        cells.append('%s / %s / %s C, cone %s / %s / %s' % (g[2], g[3], g[4], g[5], g[6], g[7]) if g else '(run ended)')
    print('| %d | %s |' % (h, ' | '.join(cells)))
