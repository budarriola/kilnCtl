#!/usr/bin/env python3
"""TCGAP summary: per row against the no-dropout baseline of the same plant and cone.
usage: tg_sum.py <rows.csv> [<other.csv> ...] [--rows] [--by plant|phase|dur|zone|rep]  (first csv = the variant to describe; others are compared row by row)
Verdict per row: ok = finished, all zones within 0.35 cone of the baseline run and time within 0.5 h; short = finished short (FINSHORT); fault = FAULT; worse = finished but a zone moved more than 0.35 cone; slow = time +0.5 h or more."""
import sys, csv, collections
def load(f): return {r['key']: r for r in csv.DictReader(open(f))}
def cones(r): return [float(x) for x in r['cones'].split('/')] if r.get('cones') else None
def verdict(r, b):
    s = r['state']
    if s == 'FAULT' and b['state'] == 'FAULT': return 'basefault'
    if s == 'FAULT': return 'fault'
    if s == 'REFUSED': return 'refused'
    if s == 'FINSHORT' and b['state'] != 'FINSHORT': return 'short'
    if s not in ('FINISHED', 'FINSHORT'): return 'unfin' if b['state'] in ('FINISHED', 'FINSHORT') else 'ok'
    c, cb = cones(r), cones(b)
    if not c or not cb: return 'ok'
    d = max(abs(x - y) for x, y in zip(c, cb))
    if d > 0.35: return 'worse'
    try:
        if float(r['end_h']) - float(b['end_h']) >= 0.5: return 'slow'
    except Exception: pass
    return 'ok'
def table(rows, by):
    t = collections.defaultdict(collections.Counter)
    for r, b in rows: t[r[by] if by in r else '*'][verdict(r, b)] += 1
    return t
if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    by = sys.argv[sys.argv.index('--by') + 1] if '--by' in sys.argv else 'phase'
    if by in args: args.remove(by)
    d = load(args[0]); rows = []
    for k, r in d.items():
        if r['phase'] == 'none': continue
        b = d.get('_'.join((r['plant'], r['cone'], 'none', '0', '0', '0')))
        if b: rows.append((r, b))
    t = table(rows, by); V = ['ok', 'slow', 'worse', 'short', 'fault', 'basefault', 'unfin', 'refused']
    print(by.ljust(14), 'n'.rjust(4), ' '.join(v.rjust(7) for v in V))
    for k in sorted(t): print(str(k).ljust(14), str(sum(t[k].values())).rjust(4), ' '.join(str(t[k][v]).rjust(7) for v in V))
    tot = collections.Counter(); [tot.update(c) for c in t.values()]
    print('ALL'.ljust(14), str(sum(tot.values())).rjust(4), ' '.join(str(tot[v]).rjust(7) for v in V))
    if '--rows' in sys.argv:
        for r, b in rows:
            v = verdict(r, b)
            if v != 'ok': print(v.ljust(7), r['key'], r['state'], r.get('detail', ''), 'end_h', r['end_h'], 'base', b['end_h'], r.get('cones'), 'vs', b.get('cones'))
