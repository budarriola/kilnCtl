#!/usr/bin/env python3
"""False-trip matrix (no fault injected). usage: g3nm_false.py <out.csv> <modes comma list> [--workers 12]
Plants: ownerkiln2 (variant 4) with gain sets Ln (L gains, no model) and B (stored today, no model): three zones at brackets nom/low/high/asrun, one zone nom;
e3q presets small / large / weak / tube / notube (three zones) and oneze (one zone) with generic IMC gains and no model.
Profiles: cone 04 / 6 / 10 (14,15,16), ramps 60/150/300 C/h and unlimited to 400 C (901..904). Starts cold / 200 C. 5 seeds."""
import sys, os, csv, itertools
sys.path.insert(0,'C:/wt/g3nomodel_cfmqhx/docs/sim/data/g3nomodel/scripts')
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3nm_lib as L
out = sys.argv[1]; modes = [int(x) for x in sys.argv[2].split(',')]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 12)); NSEED = int(opt('--seeds', 5)); MAXH = opt('--maxh', None); PLANT_RE = opt('--plants', '.*')
import re
PROFS = {'c04': 14, 'c6': 15, 'c10': 16, 'r60': 901, 'r150': 902, 'r300': 903, 'unl': 904}
def plants():
    for g in ('Ln', 'B'):
        for br in ('nom', 'low', 'high', 'asrun'):
            yield ('own3_%s_%s' % (g, br), dict(RX_FILE=L.G + g + '.txt', RX_VARIANT=4, KILN_OWNERKILN_BRACKET=br, RX_KILN_MAX=1355, RX_MAX_H=40), ('c04', 'c6', 'c10', 'r60', 'r150', 'r300', 'unl'))
        yield ('own1_%s_nom' % g, dict(RX_FILE=L.G + g + '_oz.txt', RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40, RX_ONEZONE=1), ('c04', 'c6', 'c10', 'r60', 'r150', 'r300', 'unl'))
    for k, pre, extra in (('small', 'size_90min_3z', {}), ('large', 'size_6h_3z', {}), ('weak', 'size_3h_3z_pwr0p7', {}), ('tube', 'size_3h_3z', {}), ('notube', 'size_3h_3z', dict(RX_SENSOR_TAU=2)), ('oneze', 'size_20min_1z', dict(RX_ONEZONE=1))):
        yield ('pre_' + k, dict(RX_FILE=L.G + 'preset_%s.txt' % k, RX_PRESET=pre, RX_MAX_H=6, **extra), ('c04', 'r60', 'r150', 'r300', 'unl'))
def jobs():
    for name, env, profs in plants():
        if not re.search(PLANT_RE, name): continue
        for p in profs:
            for st in ('cold', 's200'):
                for seed in range(NSEED):
                    e = dict(env, RX_PROF=PROFS[p], RX_SEED=0x1234567 + 1000003 * seed)
                    if os.environ.get('NOCT'): e['RX_NOCT'] = 1
                    if st == 's200': e['RX_START_C'] = 200
                    if name.startswith('pre_') and p in ('c04',): e['RX_MAX_H'] = 4
                    if MAXH: e['RX_MAX_H'] = MAXH
                    yield (name, p, st, seed, e)
COLS = ['plant', 'prof', 'start', 'seed', 'mode', 'end_s', 'fin', 'flt', 'trip_guard', 'trip_s', 'trip_zone', 'trip_txt', 'trip_C', 'hours']
done = set()
if os.path.exists(out):
    for r in csv.DictReader(open(out)): done.add((r['plant'], r['prof'], r['start'], r['seed'], r['mode']))
todo = [(m, j) for m in modes for j in jobs() if (j[0], j[1], j[2], str(j[3]), str(m)) not in done]
print('todo', len(todo), flush=True)
new = not os.path.exists(out); f = open(out, 'a', newline=''); w = csv.writer(f)
if new: w.writerow(COLS)
def one(a):
    m, (name, p, st, seed, e) = a
    r = L.run(e, m)
    return [name, p, st, seed, m] + [r[k] for k in COLS[5:]]
with ThreadPoolExecutor(W) as ex:
    for i, row in enumerate(ex.map(one, todo)):
        w.writerow(row)
        if i % 200 == 0: f.flush(); print(i, flush=True)
f.close()
