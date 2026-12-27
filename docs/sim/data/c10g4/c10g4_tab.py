#!/usr/bin/env python3
"""Counts of a c10g4_run.py CSV by group. usage: c10g4_tab.py <csv> [--by plant|cone|pwr|ct|model|all]  -> markdown (finished / finished short / faulted by guard / unfinished / refused)"""
import sys, csv, collections
f = sys.argv[1]; by = sys.argv[sys.argv.index('--by') + 1] if '--by' in sys.argv else 'all'
rows = list(csv.DictReader(open(f)))
def cls(r):
    s = r['state']
    if s == 'FAULT': return 'F:' + r['detail'].split('(')[0].strip().replace('guard ', 'g').replace('Pico ', 'Pico ')
    if s == 'FINSHORT': return 'S'
    return {'FINISHED': 'ok', 'UNFINISHED': 'U', 'REFUSED': 'R', 'NORESULT': '?'}.get(s, s)
cnt = collections.defaultdict(collections.Counter)
for r in rows: cnt['all' if by == 'all' else r[by]][cls(r)] += 1
cols = sorted({c for v in cnt.values() for c in v}, key=lambda c: (c[0] != 'o', c))
print('| %s | rows | %s |' % (by, ' | '.join(cols))); print('|---|---|' + '---|' * len(cols))
for k, v in cnt.items(): print('| %s | %d | %s |' % (k, sum(v.values()), ' | '.join(str(v.get(c, 0)) for c in cols)))
