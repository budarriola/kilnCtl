#!/usr/bin/env python3
"""PAUSEKEEP gate. usage: pk_cmp.py base.csv [new.csv]   (no new: table of the base against its own no-pause rows)
Gate per row: no paused row more than 0.1 cone worse than the base row (worse = further from 0 in the cone with the largest size), no new FAULT / FINSHORT,
nothing over +0.35 cone that is not over it without a pause, no-pause rows identical."""
import csv, sys, collections
def load(f): return {r['key']: r for r in csv.DictReader(open(f))}
def err(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return None
def dev(en, eb): return max(max(en) - max(eb), min(eb) - min(en))   # how much further out the new row is (over or under)
def top(r):
    try: return max(float(x) for x in r['cones'].split('/'))
    except Exception: return None
def nopause(k): p = k.split('|'); p[4] = 'none'; p[5] = '0'; return '|'.join(p)
b = load(sys.argv[1]); n = load(sys.argv[2]) if len(sys.argv) > 2 else None
if n is None:
    print('base rows %d' % len(b)); bad = 0
    for k, r in sorted(b.items()):
        if '|none|' in k: continue
        z = b.get(nopause(k)); e, e0 = err(r), err(z) if z else None
        flag = []
        if r['state'] not in ('FINISHED',): flag.append(r['state'])
        if e is not None and e0 is not None and abs(dev(e, e0)) > 0.1: flag.append('d%+.2f' % dev(e, e0))
        if top(r) is not None and top(r) > 0.35 and not (z and top(z) is not None and top(z) > 0.35): flag.append('OVER')
        if flag: bad += 1; print('%-52s %-9s %7s %-22s nopause %-9s %s' % (k, r['state'], r['end_h'], r['cones'], z['cones'] if z else '-', flag))
    print('flagged', bad); sys.exit()
nbad = 0; ncmp = 0
for k in sorted(set(b) & set(n)):
    rb, rn = b[k], n[k]; ncmp += 1; flag = []
    if '|none|' in k:
        if rb['cones'] != rn['cones'] or rb['state'] != rn['state'] or rb['end_h'] != rn['end_h']: flag.append('NOPAUSE-DIFF')
    else:
        eb, en = err(rb), err(rn)
        if rn['state'] == 'FAULT' and rb['state'] != 'FAULT': flag.append('NEWFAULT')
        if rn['state'] == 'FINSHORT' and rb['state'] != 'FINSHORT': flag.append('NEWSHORT')
        if rn['state'] == 'FINISHED' and rb['state'] != 'FINISHED': flag.append('WAS-' + rb['state'])
        if eb is not None and en is not None and dev(en, eb) > 0.1: flag.append('WORSE%+.2f' % dev(en, eb))
        z = n.get(nopause(k))
        if top(rn) is not None and top(rn) > 0.35 and not (z and top(z) is not None and top(z) > 0.35): flag.append('OVER')
    if flag: nbad += 1; print('%-52s base %-9s %7s %-22s | new %-9s %7s %-22s %s' % (k, rb['state'], rb['end_h'], rb['cones'], rn['state'], rn['end_h'], rn['cones'], flag))
print('compared', ncmp, 'flagged', nbad)
