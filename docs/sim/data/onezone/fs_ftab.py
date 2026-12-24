#!/usr/bin/env python
"""fs_ftab.py base.csv cand.csv ...: per fault row: outcome (D done / F fault / U unfinished, end hour, cone) of base and each candidate, and a verdict (better / same / worse / newly over-fired)."""
import csv, sys
def out(r):
    st = 'F' if r.get('faulted') == '1' else ('D' if r.get('finished') == '1' else 'U')
    return '%s %s %s' % (st, r.get('end_h', ''), r.get('cone', ''))
def score(r):   # lower is better: fault 2 (plus cone), done within cone 0, finished with error |cone|
    if r.get('faulted') == '1': return 100.0
    if r.get('finished') != '1': return 100.0
    try: return abs(float(r['cone']))
    except Exception: return 100.0
def key(r): return (r['fault'], r['when'])
base = {key(r): r for r in csv.DictReader(open(sys.argv[1]))}
cands = [(f, {key(r): r for r in csv.DictReader(open(f))}) for f in sys.argv[2:]]
print('| fault | when | today (F fault / D done; end h; cone) | ' + ' | '.join(f.replace('fs_fault_', '').replace('.csv', '') for f, _ in cands) + ' |')
print('|---|---|---|' + '---|' * len(cands))
tot = [[0, 0, 0, 0] for _ in cands]
for k, b in base.items():
    cells = []
    for i, (f, d) in enumerate(cands):
        r = d[k]; sb, sr = score(b), score(r)
        v = 'same' if abs(sb - sr) < 0.2 else ('better' if sr < sb else 'worse')
        try:
            if r.get('faulted') != '1' and float(r['cone']) > 0.35 and not (b.get('faulted') != '1' and float(b['cone']) > 0.35): v += ' NEW-OVER'
        except Exception: pass
        tot[i][['better', 'same', 'worse'].index(v.split()[0]) if v.split()[0] in ('better', 'same', 'worse') else 1] += 1
        if 'NEW-OVER' in v: tot[i][3] += 1
        cells.append('%s (%s)' % (out(r), v))
    print('| %s | %s | %s | %s |' % (k[0], k[1], out(b), ' | '.join(cells)))
print()
for (f, _), t in zip(cands, tot): print(f, 'better %d same %d worse %d newly-over-fired %d' % tuple(t))
