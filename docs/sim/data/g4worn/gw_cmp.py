#!/usr/bin/env python3
"""G4WORN: compare two result csvs row by row (same tag). usage: gw_cmp.py base.csv new.csv  -> prints only the rows that differ (state, guard, trip second > 60 s, peak > 1 C) and a summary."""
import csv, sys
a = {r['tag']: r for r in csv.DictReader(open(sys.argv[1]))}; b = {r['tag']: r for r in csv.DictReader(open(sys.argv[2]))}
n = same = 0
for t, r in a.items():
    if t not in b: continue
    n += 1; q = b[t]
    pk = lambda x: [float(v) for v in x['peakS'].split('/')] if x['peakS'] else [0, 0, 0]
    d = r['state'] != q['state'] or r['guard'] != q['guard'] or r['finshort'] != q['finshort'] or abs(float(r['trip_s'] or 0) - float(q['trip_s'] or 0)) > 60 or max(abs(x - y) for x, y in zip(pk(r), pk(q))) > 1.0
    if d: print('%-46s base %-8s %-8s %6s %5sh %-22s | new %-8s %-8s %6s %5sh %-22s' % (t, r['state'], r['guard'], r['trip_s'], r['hours'], r['peakS'], q['state'], q['guard'], q['trip_s'], q['hours'], q['peakS']))
    else: same += 1
print('rows compared', n, 'identical', same, 'different', n - same)
