#!/usr/bin/env python3
"""Aggregates the false-trip and fault CSVs into the tables of docs/sim/G3NOMODEL_STUDY.md. usage: g3nm_agg.py false <csv> | fault <csv>"""
import sys, csv, collections
kind, path = sys.argv[1:3]
rows = list(csv.DictReader(open(path)))
def grp(p):
    if p.startswith('own3_Ln'): return 'own3 Ln (L gains)'
    if p.startswith('own3_B'): return 'own3 B (stored)'
    if p.startswith('own3_L'): return 'own3 L (model)'
    if p.startswith('own1_Ln'): return 'own1 Ln'
    if p.startswith('own1_B'): return 'own1 B'
    return p
if kind == 'false':
    modes = sorted({int(r['mode']) for r in rows})
    cells = collections.defaultdict(lambda: [0, 0, 0, 0])   # n, g3 false, other trip, no finish
    for r in rows:
        k = (grp(r['plant']), int(r['mode'])); c = cells[k]; c[0] += 1
        if r['trip_guard'] == 'guard 3': c[1] += 1
        elif r['trip_guard']: c[2] += 1
    groups = sorted({k[0] for k in cells})
    print('| plant group | ' + ' | '.join('G3NM=%d' % m for m in modes) + ' |'); print('|---|' + '---|' * len(modes))
    for g in groups:
        print('| %s | ' % g + ' | '.join('%d/%d%s' % (cells[(g, m)][1], cells[(g, m)][0], ('+%d' % cells[(g, m)][2]) if cells[(g, m)][2] else '') for m in modes) + ' |')
    print('| all | ' + ' | '.join('%d/%d' % (sum(cells[(g, m)][1] for g in groups), sum(cells[(g, m)][0] for g in groups)) for m in modes) + ' |')
    print('\n(cell = guard 3 false trips / runs; "+n" = n trips by another guard)')
    print('\nby profile (all plants):')
    pm = collections.defaultdict(lambda: [0, 0])
    for r in rows:
        k = (r['prof'], int(r['mode'])); pm[k][0] += 1; pm[k][1] += r['trip_guard'] == 'guard 3'
    profs = sorted({k[0] for k in pm})
    print('| profile | ' + ' | '.join('G3NM=%d' % m for m in modes) + ' |'); print('|---|' + '---|' * len(modes))
    for p in profs: print('| %s | ' % p + ' | '.join('%d/%d' % (pm[(p, m)][1], pm[(p, m)][0]) for m in modes) + ' |')
else:
    modes = sorted({int(r['mode']) for r in rows})
    cells = collections.defaultdict(list)
    for r in rows:
        cells[(grp(r['plant']), r['fault'], r['ct'], int(r['mode']))].append(r)
    keys = sorted({(k[0], k[1], k[2]) for k in cells})
    print('| plant | fault | CT | ' + ' | '.join('G3NM=%d' % m for m in modes) + ' |'); print('|---|---|---|' + '---|' * len(modes))
    for (p, f, ct) in keys:
        out = []
        for m in modes:
            rs = cells.get((p, f, ct, m), [])
            if not rs: out.append('-'); continue
            ds = [int(r['delay_s']) for r in rs if r['delay_s'] != '']
            g = collections.Counter((r['trip_guard'] + ' ' + r['trip_txt']).strip() for r in rs if r['trip_guard'])
            gs = ','.join(k.replace('guard ', 'g') for k in g)
            out.append('%d/%d det, %s s [%s]' % (len(ds), len(rs), ('%d-%d' % (min(ds), max(ds))) if ds else '-', gs))
        print('| %s | %s | %s | ' % (p, f, 'yes' if ct == '1' else 'no') + ' | '.join(out) + ' |')
