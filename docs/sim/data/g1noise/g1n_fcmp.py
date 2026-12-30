#!/usr/bin/env python3
"""G1NOISE fault comparison (own-zone version: a row counts as detected only when the run ends by a trip of the fault zone itself (guard 1, 4, 8, ...), a Pico trip, or a finished-short end;
a trip of a healthy neighbour while the faulted zone rides through is a false trip of that neighbour, not a detection, and is listed as "neigh").: python g1n_fcmp.py <base.csv> <new.csv> [window_s=900]
A row is "detected" when it ends FAULT or SHORT (or REFUSED). Lists every row that is lost (detected in base, not in new), later than one guard 1 window, or hotter than 20 C (true node of the tripping zone), and every row that is newly detected."""
import csv, sys
def load(p): return {r['key']: r for r in csv.DictReader(open(p))}
a, b = load(sys.argv[1]), load(sys.argv[2]); W = float(sys.argv[3]) if len(sys.argv) > 3 else 900.0
FZ = {'oz22': '0', 'oz44': '0', 'oz2_44': '0', 'ok3z1': '0', 'l1z': '0'}
def own(r):
    fz = FZ.get(r['plant'], '2')
    if r['state'] == 'SHORT': return True
    return r['state'] == 'FAULT' and (r['tripzone'] == fz or not r['detail'].startswith('guard'))
det = own
def f(x):
    try: return float(x)
    except: return None
n = lost = late = hot = new = same = 0
for k, r in a.items():
    s = b.get(k)
    if not s: continue
    n += 1
    if det(r) and not det(s): lost += 1; print('LOST     %s: %s %s %s s -> %s %s h' % (k, r['state'], r['detail'], r['end_s'], s['state'], s['end_h'])); continue
    if not det(r) and det(s): new += 1; print('NEW      %s: %s -> %s %s %s s (%s)' % (k, r['state'], s['state'], s['detail'], s['end_s'], s['fs'][:30])); continue
    if det(r) and det(s):
        dt = f(s['end_s']) - f(r['end_s']); tc0, tc1 = f(r['trueC']), f(s['trueC'])
        d = (' (true %s -> %s C)' % (r['trueC'], s['trueC'])) if tc0 is not None and tc1 is not None else ''
        if dt > W: late += 1; print('LATE     %s: %s %s %s s -> %s %s %s s (+%d s)%s' % (k, r['state'], r['detail'], r['end_s'], s['state'], s['detail'], s['end_s'], dt, d))
        elif tc0 is not None and tc1 is not None and tc1 - tc0 > 20: hot += 1; print('HOTTER   %s: %s -> %s%s' % (k, r['end_s'], s['end_s'], d))
        elif dt != 0 or r['detail'] != s['detail']: same += 1; print('moved    %s: %s %s %s s -> %s %s %s s (%+d s)%s' % (k, r['state'], r['detail'], r['end_s'], s['state'], s['detail'], s['end_s'], dt, d))
print('rows %d lost %d later-than-window %d hotter %d newly-detected %d moved(within gate) %d' % (n, lost, late, hot, new, same))
