#!/usr/bin/env python3
"""Fault matrix. usage: g3nm_fault.py <out.csv> <modes> [--workers 12]
Faults: welded relay of zone 1 (middle) injected at the start (second 5), at 300 C true, in the peak hold; swapped thermocouples (zones 0 and 2) at the start and at 300 C.
With and without current sensors (RX_NOCT). Plants: ownerkiln2 Ln three zones nom, Ln one zone nom, e3q tube / weak / large. Profile cone 6 (15) on the owner plants, ramp 150 (902 to 400 C) on the presets.
Seeds 3. Detection time = first trip of any guard (Pico or executor) minus the injection second."""
import sys, os, csv
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3nm_lib as L
out = sys.argv[1]; modes = [int(x) for x in sys.argv[2].split(',')]
W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 12
GENV = 'RX_VARIANT'
def plants():
    own = dict(RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355)
    yield ('own3_Ln', dict(own, RX_FILE=L.G + 'Ln.txt', RX_MAX_H=8, RX_PROF=902), 'lo')
    yield ('own3_L', dict(own, RX_FILE=L.G + 'L.txt', RX_MAX_H=8, RX_PROF=902), 'lo')
    yield ('own1_Ln', dict(own, RX_FILE=L.G + 'Ln_oz.txt', RX_MAX_H=8, RX_PROF=902, RX_ONEZONE=1), 'lo')
    for k, pre in (('tube', 'size_3h_3z'), ('weak', 'size_3h_3z_pwr0p7'), ('large', 'size_6h_3z')):
        yield ('pre_' + k, dict(RX_FILE=L.G + 'preset_%s.txt' % k, RX_PRESET=pre, RX_MAX_H=8, RX_PROF=902), 'lo')
    # hot hold rows (cone 6 peak hold) on the owner plants
    yield ('own3_Ln_c6', dict(own, RX_FILE=L.G + 'Ln.txt', RX_MAX_H=30, RX_PROF=15), 'hot')
    yield ('own3_L_c6', dict(own, RX_FILE=L.G + 'L.txt', RX_MAX_H=30, RX_PROF=15), 'hot')
    yield ('own1_Ln_c6', dict(own, RX_FILE=L.G + 'Ln_oz.txt', RX_MAX_H=30, RX_PROF=15, RX_ONEZONE=1), 'hot')
FAULTS = {  # name: (env, multizone only, set)
    'weld0_start': (dict(RX_FAULT='weld', RX_FAULT_T=5, RX_FAULT_ZONE=0), False, 'lo'),
    'weld0_300': (dict(RX_FAULT='weld', RX_FAULT_AT=300, RX_FAULT_ZONE=0), False, 'lo'),
    'weld0_hold': (dict(RX_FAULT='weld', RX_FAULT_HOLD=1, RX_FAULT_ZONE=0), False, 'both'),
    'weld2_300': (dict(RX_FAULT='weld', RX_FAULT_AT=300, RX_FAULT_ZONE=2), True, 'lo'),
    'weld1_300': (dict(RX_FAULT='weld', RX_FAULT_AT=300, RX_FAULT_ZONE=1), True, 'lo'),
    'leak25_0_start': (dict(RX_FAULT='weld', RX_FAULT_T=5, RX_WELD_FRAC=0.25, RX_FAULT_ZONE=0), False, 'lo'),
    'leak25_0_300': (dict(RX_FAULT='weld', RX_FAULT_AT=300, RX_WELD_FRAC=0.25, RX_FAULT_ZONE=0), False, 'lo'),
    'swap02_start': (dict(RX_FAULT='swap', RX_FAULT_T=5, RX_SWAP_WITH=2, RX_FAULT_ZONE=0), True, 'lo'),
    'swap02_300': (dict(RX_FAULT='swap', RX_FAULT_AT=300, RX_SWAP_WITH=2, RX_FAULT_ZONE=0), True, 'lo'),
}
def jobs():
    for name, env, st in plants():
        one = 'RX_ONEZONE' in env
        for fn, (fe, multi, fset) in FAULTS.items():
            if multi and one: continue
            if fset == 'lo' and st != 'lo': continue
            if fset == 'both' and False: continue
            for ct in (1, 0):
                for seed in range(3):
                    e = dict(env, **fe, RX_SEED=0x1234567 + 1000003 * seed)
                    if one and e.get('RX_FAULT_ZONE') in (1, 2): e['RX_FAULT_ZONE'] = 0
                    if not ct: e['RX_NOCT'] = 1
                    yield (name, fn, ct, seed, e)
COLS = ['plant', 'fault', 'ct', 'seed', 'mode', 'inj_s', 'inj_C', 'end_s', 'trip_guard', 'trip_s', 'trip_zone', 'trip_txt', 'trip_C', 'delay_s']
done = set()
if os.path.exists(out):
    for r in csv.DictReader(open(out)): done.add((r['plant'], r['fault'], r['ct'], r['seed'], r['mode']))
todo = [(m, j) for m in modes for j in jobs() if (j[0], j[1], str(j[2]), str(j[3]), str(m)) not in done]
print('todo', len(todo), flush=True)
new = not os.path.exists(out); f = open(out, 'a', newline=''); w = csv.writer(f)
if new: w.writerow(COLS)
def one(a):
    m, (name, fn, ct, seed, e) = a
    r = L.run(e, m)
    d = (r['trip_s'] - r['inj_s']) if r['trip_s'] is not None and r['inj_s'] is not None else ''
    return [name, fn, ct, seed, m, r['inj_s'], r['inj_C'], r['end_s'], r['trip_guard'], r['trip_s'], r['trip_zone'], r['trip_txt'], r['trip_C'], d]
with ThreadPoolExecutor(W) as ex:
    for row in ex.map(one, todo): w.writerow(row)
f.close()
