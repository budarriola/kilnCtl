#!/usr/bin/env python3
"""HOTSTART-MODEL gate. usage: hsm_cmp.py <ref.csv> <new.csv> [--list]  (ref = the first firing on today's code, new = a variant or the second firing)"""
import sys, csv
def load(p): return {r['key']: r for r in csv.DictReader(open(p))}
def cone(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return None
def worst(r):
    c = cone(r); return max(c, key=abs) if c else None
a, b = load(sys.argv[1]), load(sys.argv[2]); lst = '--list' in sys.argv
n = 0; fa = fb = same = 0; newflt = []; newover = []; worse = []; better = []; cold_bad = []
for k, ra in a.items():
    rb = b.get(k)
    if not rb: continue
    n += 1
    fa += ra['state'] == 'FAULT'; fb += rb['state'] == 'FAULT'
    wa, wb = worst(ra), worst(rb)
    if ra['state'] == rb['state'] and ra['cones'] == rb['cones']: same += 1
    if rb['state'] == 'FAULT' and ra['state'] != 'FAULT': newflt.append(k)
    if ra['state'] != 'FAULT' and rb['state'] != 'FAULT' and wa is not None and wb is not None:
        if wb > 0.35 and not wa > 0.35: newover.append((k, wa, wb))
        if abs(wb) > abs(wa) + 0.1 and rb['state'] == 'FINISHED': worse.append((k, wa, wb))
        if abs(wb) + 0.1 < abs(wa): better.append((k, wa, wb))
        if '|cold|' in k and abs(wb - wa) > 0.05: cold_bad.append((k, wa, wb))
print('rows %d identical %d | faults %d -> %d | new faults %d | newly over +0.35: %d | worse by >0.1: %d | better by >0.1: %d | cold off >0.05: %d' % (n, same, fa, fb, len(newflt), len(newover), len(worse), len(better), len(cold_bad)))
if lst:
    for t, l in (('NEW FAULT', newflt), ('NEWOVER', newover), ('WORSE', worse), ('COLD', cold_bad)):
        for x in l: print(t, x)
