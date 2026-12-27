#!/usr/bin/env python3
"""G1NOISE tables: python g1n_tab.py <csv> [<csv2> ...]  -> per (plant, cone, ct, noise/step) cell: rows, states, false guard 1 count.
With two csvs: row-by-row comparison (key): list every row whose state / guard / end_h (more than 0.05 h) / cone differs."""
import csv, sys, collections
def load(p): return {r['key']: r for r in csv.DictReader(open(p))}
def lvl(r): return ('step%s' % r['step']) if r['step'] != '0' else ('n%s' % r['noise'])
def isg1(r): return r['detail'] == 'guard 1'
if len(sys.argv) == 2:
    rows = load(sys.argv[1]); cells = collections.OrderedDict()
    for r in rows.values():
        if r.get('fault'): continue
        cells.setdefault((r['plant'], r['cone'], r['ct']), collections.OrderedDict()).setdefault(lvl(r), []).append(r)
    def cell(rs):
        g1 = sum(isg1(r) for r in rs); other = sorted(set((x['detail'] or x['state']) for x in rs if x['state'] != 'DONE' and not isg1(x)))
        return '%d/%d' % (g1, len(rs)) + ('(+%s)' % ','.join(other) if other else '')
    for c, lv in cells.items():
        print('%-6s cone %-2s ct %s: ' % c + '  '.join('%s %s' % (l, cell(rs)) for l, rs in lv.items()))
else:
    a, b = load(sys.argv[1]), load(sys.argv[2]); n = 0
    for k, r in a.items():
        s = b.get(k)
        if not s: continue
        dh = abs(float(r['end_h'] or 0) - float(s['end_h'] or 0))
        if r['state'] != s['state'] or r['detail'] != s['detail'] or dh > 0.05 or r['cone_bmt'] != s['cone_bmt']:
            n += 1; print('%s: %s %s %s h %s | %s %s %s h %s' % (k, r['state'], r['detail'], r['end_h'], r['cone_bmt'], s['state'], s['detail'], s['end_h'], s['cone_bmt']))
    print('rows', len(a), 'differing', n)
