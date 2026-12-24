#!/usr/bin/env python
"""fs_sum.py base.csv cand.csv ...: per candidate and power: ok / finished short (under) / over / fault counts, with the CT rows and the no-CT rows apart, and the rows whose class differs from base.
Class: fault (faulted 1), unfinished, ok (|cone| <= 0.35), under (cone < -0.35, finished: for a weak kiln that is the finished-short outcome), over (cone > +0.35)."""
import csv, sys, collections
def cls(r):
    if r.get('faulted') == '1': return 'fault'
    if r.get('finished') != '1': return 'unfin'
    try: c = float(r['cone'])
    except Exception: return 'unk'
    return 'ok' if abs(c) <= 0.35 else ('over' if c > 0 else 'under')
def key(r): return (r['v'], r['ctot'], r['power'], r['ct'], r['prof'], r.get('fault', ''), r.get('when', ''))
base = {key(r): r for r in csv.DictReader(open(sys.argv[1]))}
print('| file | power | ct | rows | ok | under (finished short) | over | fault | unfin | class changed vs base | over-fire worsened (cone up > 0.35) |')
print('|---|---|---|---|---|---|---|---|---|---|---|')
for fn in sys.argv[1:]:
    rows = list(csv.DictReader(open(fn)))
    for p in sorted({r['power'] for r in rows}):
        for ct in ('1', '0'):
            sub = [r for r in rows if r['power'] == p and r['ct'] == ct]
            if not sub: continue
            c = collections.Counter(cls(r) for r in sub)
            ch = sum(1 for r in sub if key(r) in base and cls(base[key(r)]) != cls(r))
            worse = 0
            for r in sub:
                b = base.get(key(r))
                try:
                    if b and r.get('finished') == '1' and float(r['cone']) - float(b['cone']) > 0.35 and b.get('faulted') != '1': worse += 1
                except Exception: pass
            print('| %s | %s | %s | %d | %d | %d | %d | %d | %d | %d | %d |' % (fn.replace('fs_weak_', '').replace('.csv', ''), p, 'CT' if ct == '1' else 'noCT', len(sub), c['ok'], c['under'], c['over'], c['fault'], c['unfin'], ch, worse))
