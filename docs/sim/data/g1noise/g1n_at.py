#!/usr/bin/env python3
"""G1NOISE autotune rows (docs/sim/G1NOISE_STUDY.md): the all-zones autotune at the cone 6 level on ownerkiln3 (variant 5, nominal bracket), real guard mode, current sensors on, wizard settings, host simulation only.
usage: g1n_at.py <tube_study exe> <out.json> [--workers 6] [--seeds 77,5,9] [--plants 3z,1z] [--noises none,c5,c8,c15,n3]
Noise: c5 / c8 / c15 = KILN_TCNOISE_LEVEL constant raw offset H while the zone's own relay is closed (from 940 C), n3 = reading noise 3 C p-p (KILN_TUBE_NOISE if the exe knows it). Zone 2 (three zones) or 0 (one zone).
Row fields: end hours, reason, guard trips during the autotune (count mode), the first false trip text, result class."""
import os, re, sys, json, subprocess, itertools
from concurrent.futures import ThreadPoolExecutor
exe = os.path.abspath(sys.argv[1]); out = sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 6)); SEEDS = [int(x) for x in opt('--seeds', '77,5,9').split(',')]; PLS = opt('--plants', '3z,1z').split(','); NOS = opt('--noises', 'none,c5,c8,c15').split(',')
def run(job):
    plant, noise, seed = job
    z = 2 if plant == '3z' else 0
    e = dict(os.environ, KILN_OWNERKILN_BRACKET='nom', KILN_TUBE_PART='ownerreal', KILN_OWNERREAL_VARIANTS='5', KILN_TUBE_REAL_STOP='1', KILN_TUBE_TTEST='1222.2',
             KILN_G1AT_ATONLY='1', KILN_TUBE_KILNMAX='1355', KILN_TUBE_CT='1', KILN_ATHIGH_RELIEF='1')
    if plant == '1z': e.update(KILN_ONEZONE='1', KILN_OWNERKILN_ONEZ_TC='top')
    if noise.startswith('c'): e['KILN_TCNOISE_LEVEL'] = '%d,%s,%s,1,940,%d' % (z, noise[1:], noise[1:], seed)
    o = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=7200, errors='replace').stdout
    r = dict(plant=plant, noise=noise, seed=seed)
    m = re.search(r'autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+|nan) C, dwell (\d+) s, peak ([\d.]+) C, reason "([^"]*)"', o)
    if m: r.update(state=m.group(2).strip(), hours=float(m.group(5)), peak=float(m.group(8)), reason=m.group(9)[:100])
    else: r['state'] = 'none'; r['reason'] = (o.strip().splitlines() or [''])[-1][:100]
    t = re.search(r'guard trips during the autotune[^:]*: (\d+)', o); r['trips'] = int(t.group(1)) if t else None
    f = re.search(r'false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*)', o); r['first_trip'] = f.group(0)[:160] if f else ''
    return r
jobs = [(p, n, s) for p, n, s in itertools.product(PLS, NOS, SEEDS) if not (n == 'none' and s != SEEDS[0])]
print('rows', len(jobs), flush=True)
with ThreadPoolExecutor(W) as ex: res = list(ex.map(run, jobs))
json.dump(res, open(out, 'w'), indent=0); print('done', len(res))
