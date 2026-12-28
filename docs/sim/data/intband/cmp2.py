#!/usr/bin/env python3
"""cmp2.py dev.csv new.csv: gate summary for the INTBAND matrix"""
import csv, sys, re, collections
def load(f): return {(r['plant'], r['prof'], r['gains'], r['event']): r for r in csv.DictReader(open(f))}
def cones(r): return [float(x) for x in r['cone'].split('/')] if r['cone'] else [0.0, 0.0, 0.0]
def hrs(r): return float(r['end_h']) if r['end_h'] else 99.0
def pausej(ev):
    m = re.match(r'pause(\d+)@', ev); return int(m.group(1)) / 3600.0 if m else 0.0
def worst(r): c = cones(r); return max(abs(x) for x in c)
def over(r): return max(cones(r))
B, N = load(sys.argv[1]), load(sys.argv[2]); keys = [k for k in N if k in B]
cat = collections.Counter(); bad = collections.defaultdict(list)
for k in keys:
    b, n = B[k], N[k]; plant, prof, g, ev = k
    if g == 'model':
        cat['model rows'] += 1
        if (b['end_h'], b['cone'], b['flt'], b['trip']) != (n['end_h'], n['cone'], n['flt'], n['trip']): bad['model row differs'].append((k, b['end_h'], n['end_h'], b['cone'], n['cone']))
        continue
    cat['no-model rows'] += 1
    if int(n['flt'] or 0) and not int(b['flt'] or 0): bad['new fault'].append((k, b['end_h'], n['end_h'], b['trip'], n['trip']))
    if int(b['flt'] or 0) and not int(n['flt'] or 0): cat['fault removed'] += 1
    if over(n) > 0.35 and not over(b) > 0.35: bad['newly over +0.35'].append((k, b['cone'], n['cone']))
    if ev == 'none':
        cat['undisturbed rows'] += 1
        if hrs(n) > hrs(b) + 0.05: bad['undisturbed slower'].append((k, b['end_h'], n['end_h']))
        if worst(n) > worst(b) + 0.10 and worst(n) > 0.35: bad['undisturbed cone worse'].append((k, b['cone'], n['cone']))
        if hrs(n) < hrs(b) - 0.3: cat['undisturbed >0.3 h faster'] += 1
    else:
        nb = N.get((plant, prof, g, 'none')); bb = B.get((plant, prof, g, 'none'))
        if nb and nb['fin'] == '1' and n['fin'] == '1':
            cost = hrs(n) - hrs(nb) - pausej(ev); cat['event rows (finished both)'] += 1
            if cost > 0.25: bad['event cost >15 min over undisturbed + pause'].append((k, round(cost, 2), n['end_h'], nb['end_h']))
            if bb and bb['fin'] == '1' and b['fin'] == '1':
                bc = hrs(b) - hrs(bb) - pausej(ev)
                if bc > 0.25: cat['dev event cost >15 min'] += 1
        if hrs(n) < hrs(b) - 0.3: cat['event rows >0.3 h faster'] += 1
        if hrs(n) > hrs(b) + 0.3: bad['event row >0.3 h slower than dev'].append((k, b['end_h'], n['end_h']))
print(dict(cat)); 
for t, l in bad.items():
    print('==', t, len(l))
    for x in l[:int(sys.argv[3]) if len(sys.argv) > 3 else 12]: print('  ', x)
