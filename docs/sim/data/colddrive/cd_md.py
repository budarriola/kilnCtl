#!/usr/bin/env python3
"""markdown table of the survey: usage cd_md.py <dir> ; reads v_s<sheath>_m<mode>.csv ; worst reading-over-plan (C) while the reading is under 200 C, over the rows of each plant/gains (first ramps 40..250, starts 5/20/60 as in the subset), rows with a trip left out"""
import csv, sys, collections, os
d = sys.argv[1]
def load(sh, m):
    f = os.path.join(d, 'v_s%s_m%s.csv' % (sh, m))
    return list(csv.DictReader(open(f))) if os.path.exists(f) else None
print('| plant | gains | sheath 60: base / climb x cold / + I held | sheath 0: base / climb x cold / + I held |')
print('|---|---|---|---|')
keys = []
D = {}
for sh in ('60', '0'):
    for m in ('0', '1', '9'):
        rows = load(sh, m)
        if rows is None: continue
        for r in rows:
            if r['trip'] or not r.get('read_c200'): continue
            k = (r['plant'], r['gains'])
            if k not in keys: keys.append(k)
            D[(sh, m, k)] = max(D.get((sh, m, k), -99), float(r['read_c200']))
for k in keys:
    cell = lambda sh: ' / '.join('%.0f' % D[(sh, m, k)] if (sh, m, k) in D else '-' for m in ('0', '1', '9'))
    print('| %s | %s | %s | %s |' % (k[0], k[1], cell('60'), cell('0')))
