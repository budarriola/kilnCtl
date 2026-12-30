#!/usr/bin/env python3
"""TCGAP side-by-side tables: usage tg_tables.py today.csv variant.csv by1 [by2 ...] (by = plant cone phase dur zone rep). Cells are 'ok+slow / worse / short / fault+unfin' counts (today -> variant); ok = within 0.35 cone and 0.5 h of the no-dropout run, slow = time +0.5 h or more, worse = a zone more than 0.35 cone away, short = finished short, fault = guard trip."""
import sys, collections
from tg_sum import load, verdict
a, b = load(sys.argv[1]), load(sys.argv[2]); bys = sys.argv[3:]
def cell(d, rows):
    c = collections.Counter(verdict(d[k], d['_'.join((d[k]['plant'], d[k]['cone'], 'none', '0', '0', '0'))]) for k in rows)
    return '%d/%d/%d/%d' % (c['ok'], c['slow'] + c['worse'], c['short'], c['fault'] + c['unfin'] + c['refused'])
for by in bys:
    g = collections.defaultdict(list)
    for k, r in a.items():
        if r['phase'] != 'none' and k in b and ('_'.join((r['plant'], r['cone'], 'none', '0', '0', '0')) in a): g[r[by]].append(k)
    print('\n| %s | rows | today ok/slow+worse/short/fault | variant |\n|---|---|---|---|' % by)
    for v in sorted(g): print('| %s | %d | %s | %s |' % (v, len(g[v]), cell(a, g[v]), cell(b, g[v])))
