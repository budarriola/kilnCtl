#!/usr/bin/env python3
"""LEADBACK tables: lb_tab.py <mode label>=<csv glob>... [--cmp base]. Classifies each row and prints counts.
Row classes: ok (finished, every non-slipped zone within 0.35 cone), over (finished or short, a non-slipped zone above +0.35), under (a non-slipped zone below -0.35, finished or short), fault, unfinished, refused.
Slipped zone = top (index 2) when slip > 0 (its own error carries the slip and is reported apart)."""
import sys, csv, glob, collections
def load(pat):
    rows = []
    for f in sorted(glob.glob(pat)): rows += list(csv.DictReader(open(f)))
    return rows
def cones(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return None
def cls(r):
    s = r['state']
    if s == 'FAULT': return 'fault_g3' if 'guard 3' in r.get('detail', '') else 'fault'
    if s in ('UNFINISHED', 'REFUSED', 'NORESULT'): return s.lower()
    c = cones(r)
    if not c: return 'noresult'
    sl = int(r.get('zone') or 2) if float(r.get('slip') or 0) > 0 else -1
    ok = [v for i, v in enumerate(c) if i != sl]
    if min(ok) < -0.35: return 'under' + ('_short' if s == 'FINSHORT' else '')
    if max(ok) > 0.35: return 'over'
    return 'ok' + ('_short' if s == 'FINSHORT' else '')
def spread(r):
    c = cones(r); return (max(c) - min(c)) if c else None
if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if '=' in a]
    data = {a.split('=', 1)[0]: load(a.split('=', 1)[1]) for a in args}
    order = ['ok', 'ok_short', 'over', 'under', 'under_short', 'fault', 'fault_g3', 'unfinished', 'refused']
    print('| variant | rows | ' + ' | '.join(order) + ' | max lead over | mean ons |'); print('|' + '---|' * (len(order) + 4))
    for k, rows in data.items():
        cnt = collections.Counter(cls(r) for r in rows)
        ov = [max(v for i, v in enumerate(cones(r)) if i != (2 if float(r.get('slip') or 0) > 0 else -1)) for r in rows if cones(r) and r['state'] in ('FINISHED', 'FINSHORT')]
        ons = [int(r['ons']) for r in rows if r['ons'] != '' and r['state'] in ('FINISHED', 'FINSHORT')]
        print('| %s | %d | ' % (k, len(rows)) + ' | '.join(str(cnt.get(o, 0)) for o in order) + ' | %.2f | %d |' % (max(ov) if ov else 0, sum(ons) / max(1, len(ons))))
