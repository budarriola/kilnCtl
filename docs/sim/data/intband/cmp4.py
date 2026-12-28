#!/usr/bin/env python3
"""cmp4.py dev1.csv dev2.csv ... -- round1.csv final.csv : one table over the no-model rows all three designs have (dev | round 1 | final)"""
import csv, sys, re
a = sys.argv[1:]; i = a.index('--'); devf, r1f, finf = a[:i], a[i + 1], a[i + 2]
def load(*fs):
    d = {}
    for f in fs:
        for r in csv.DictReader(open(f)): d[(r['plant'], r['prof'], r['gains'], r['event'])] = r
    return d
D, R, F = load(*devf), load(r1f), load(finf)
keys = [k for k in F if k in D and k in R and k[2] != 'model']
def cones(r): return [float(x) for x in r['cone'].split('/')] if r['cone'] else [0.0]
def fault(r): return r['flt'] == '1'
def unfin(r): return r['fin'] == '0' and r['flt'] == '0'
def short3(r): return r['fin'] == '1' and min(cones(r)) < -3.0
def over(r): return max(cones(r)) > 0.35
def pausej(ev):
    m = re.match(r'pause(\d+)@', ev); return int(m.group(1)) / 3600.0 if m else 0.0
print('rows', len(keys))
for nm, f in (('ended in a fault', fault), ('not finished in 40 h', unfin), ('more than 3 cones short', short3), ('over +0.35 cone', over)):
    print('%-28s %4d %4d %4d' % (nm, *[sum(1 for k in keys if f(X[k])) for X in (D, R, F)]))
und = [k for k in keys if k[3] == 'none']
print('%-28s %4d %4d %4d' % ('undisturbed %d: fault/unfin/>3 short' % len(und), *[sum(1 for k in und if fault(X[k]) or unfin(X[k]) or short3(X[k])) for X in (D, R, F)]))
for cls, evs in (('short events (30 s pause, glitch, open contact)', ('pause30', 'glitch10', 'open60')), ('long pauses (10 min, 1 h; the pause itself is subtracted)', ('pause600', 'pause3600'))):
    for nm, X in (('dev', D), ('r1', R), ('final', F)):
        c = []
        for k in keys:
            if k[3].split('@')[0] not in evs: continue
            u = X.get(k[:3] + ('none',)); r = X[k]
            if u and u['fin'] == '1' and r['fin'] == '1' and u['end_h'] and r['end_h']: c.append((float(r['end_h']) - float(u['end_h']) - pausej(k[3])) * 60)
        c.sort(); n = len(c)
        print('%s %-5s rows %d, cost > 15 min %d, p90 %.0f min, worst %.0f min' % (cls[:12], nm, n, sum(1 for x in c if x > 15), c[int(n * .9)], c[-1]))
both = [k for k in keys if all(X[k]['fin'] == '1' and X[k]['end_h'] for X in (D, R, F))]
print('mean time over %d rows finished in all: dev %.2f r1 %.2f final %.2f h' % (len(both), *[sum(float(X[k]['end_h']) for k in both) / len(both) for X in (D, R, F)]))
