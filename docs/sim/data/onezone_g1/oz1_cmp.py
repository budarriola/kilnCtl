#!/usr/bin/env python3
"""ONEZONE-G1 comparison of two oz1_run.py CSVs (base, new): rows whose label (state) changes, true cone change over 0.1 (healthy gate: never higher than base by more than 0.1),
and for fault rows the heat-cut time (end_s: the run ends on the same tick the heat is cut) later than the base.
usage: oz1_cmp.py base.csv new.csv [--fault] [--list]"""
import csv, sys, collections
b = {r['key']: r for r in csv.DictReader(open(sys.argv[1]))}; n = {r['key']: r for r in csv.DictReader(open(sys.argv[2]))}
FAULT = '--fault' in sys.argv; LIST = '--list' in sys.argv
def f(x):
    try: return float(x)
    except: return None
lab = collections.Counter(); late = []; early = []; cone_up = []; fl_new = []
for k in sorted(set(b) & set(n)):
    x, y = b[k], n[k]
    lab[(x['state'], y['state'])] += 1
    if x['state'] != y['state'] and LIST: print('LABEL', k, x['state'], x.get('detail', ''), '->', y['state'], y.get('detail', ''), x['end_s'], y['end_s'], x['cone_err'], y['cone_err'])
    xe, ye = f(x['end_s']), f(y['end_s'])
    if xe is not None and ye is not None:
        if ye > xe + 0.5: late.append((k, x['state'], y['state'], xe, ye))
        elif ye < xe - 0.5: early.append((k, x['state'], y['state'], xe, ye))
    xc, yc = f(x['cone_err']), f(y['cone_err'])
    if xc is not None and yc is not None and yc > xc + 0.1: cone_up.append((k, xc, yc, x['state'], y['state']))
    if y['state'] == 'FAULT' and x['state'] != 'FAULT': fl_new.append(k)
print('rows compared', len(set(b) & set(n)), 'only in one:', len(set(b) ^ set(n)))
print('label changes:'); [print('  %-8s -> %-8s %d' % (a, c, v)) for (a, c), v in sorted(lab.items()) if a != c]
print('unchanged labels:', sum(v for (a, c), v in lab.items() if a == c))
print('heat cut LATER than base: %d' % len(late)); [print('  ', t) for t in late[:60]]
print('heat cut earlier than base: %d' % len(early))
if LIST: [print('  early', t) for t in early[:60]]
print('true cone HIGHER than base by more than 0.1: %d' % len(cone_up)); [print('  ', t) for t in cone_up[:60]]
print('new FAULT (base not FAULT): %d' % len(fl_new)); [print('  ', t) for t in fl_new[:30]]
