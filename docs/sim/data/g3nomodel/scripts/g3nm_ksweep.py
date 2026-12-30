#!/usr/bin/env python3
"""Size of the plan-rate allowance (candidate G3NM=48: rate threshold + K x plan rate, margin + K x plan rise). usage: g3nm_ksweep.py <out.csv> [--workers 12]
False trips (own3 Ln and B, cold, cone 04 / cone 10 / ramp 60 / ramp 150, 5 seeds, first 3 h) and no-sensor weld detection (zone 0 at the start and at 300 C, own3 Ln, 3 seeds) for K = 0 .. 1.5."""
import sys, os, csv
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3nm_lib as L
out = sys.argv[1]; W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 12
own = dict(RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355)
KS = (0.0, 0.25, 0.5, 0.75, 1.0, 1.5)
jobs = []
for K in KS:
    for g in ('Ln', 'B'):
        for pn, p in (('c04', 14), ('c10', 16), ('r60', 901), ('r150', 902)):
            for seed in range(5):
                jobs.append(('false', K, g, pn, seed, dict(own, RX_FILE=L.G + g + '.txt', RX_PROF=p, RX_MAX_H=3, RX_SEED=0x1234567 + 1000003 * seed, RX_NOCT=0)))
    for fn, fe in (('weld0_start', dict(RX_FAULT='weld', RX_FAULT_T=5)), ('weld0_300', dict(RX_FAULT='weld', RX_FAULT_AT=300))):
        for seed in range(3):
            jobs.append(('fault', K, 'Ln', fn, seed, dict(own, RX_FILE=L.G + 'Ln.txt', RX_PROF=902, RX_MAX_H=8, RX_NOCT=1, RX_FAULT_ZONE=0, RX_SEED=0x1234567 + 1000003 * seed, **fe)))
def one(j):
    kind, K, g, pn, seed, e = j
    e = {k: v for k, v in e.items() if not (k == 'RX_NOCT' and v == 0)}
    e['G3NM_SPK'] = K; e['G3NM_MK'] = K
    r = L.run(e, 48)
    d = (r['trip_s'] - r['inj_s']) if r['trip_s'] is not None and r['inj_s'] is not None else ''
    return [kind, K, g, pn, seed, r['trip_guard'], r['trip_s'], r['trip_txt'], d]
with ThreadPoolExecutor(W) as ex: rows = list(ex.map(one, jobs))
w = csv.writer(open(out, 'w', newline='')); w.writerow(['kind', 'K', 'gains', 'row', 'seed', 'trip_guard', 'trip_s', 'trip_txt', 'delay_s']); w.writerows(rows)
