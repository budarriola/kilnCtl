#!/usr/bin/env python3
"""G3PLANRISE re-measurement scenarios. usage: scen.py <exe> <out.csv> <scen> [--workers 6]
scen: h1 | r150 | cool"""
import sys, os, csv, re, tempfile, shutil, subprocess
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, 'C:/wt/g3nomodel_cfmqhx/docs/sim/data/g3nomodel/scripts')
os.environ['G3_ROOT'] = '<scratch>'
import g3nm_lib as L
exe = sys.argv[1]; out = sys.argv[2]; scen = sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 6)); G = '<scratch>/g/'
EXTRA = {921: 'RXPROF 921 cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | 300 800 7200 | h1 300 to 800 hold 2h\n',
         922: 'RXPROF 922 cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | 150 1000 1200 | r150 to 1000\n',
         923: 'RXPROF 923 cone 19 xc 19 lpc 1.8 planf 1.0 n 2 | 300 600 600 100 200 0 | cool 100 C/h\n'}
for fn in ('Ln.txt', 'preset_large.txt'):
    s = open(G + fn).read()
    for k, v in EXTRA.items():
        if 'RXPROF %d ' % k not in s: s += v
    open(G + fn, 'w').write(s)
def run(e):
    env = dict(os.environ, RX_QUIET='1'); 
    for x in ('RX_ONEZONE','RX_NOCT','RX_PRESET','RX_SENSOR_TAU','RX_FAULT','RX_FAULT_T','RX_FAULT_AT','RX_FAULT_HOLD','RX_START_C','RX_NOMODEL','KILN_OWNERKILN_BRACKET'): env.pop(x, None)
    env.update({k: str(v) for k, v in e.items()})
    cwd = tempfile.mkdtemp(prefix='g3s_')
    try: p = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    r = dict(inj=None, trip=None, guard='', over=None, plan=None, S=None, fin=None, peak=None, who='', txt='')
    m = re.search(r"FAULT injected at (\d+) s ", t)
    if m: r['inj'] = int(m.group(1))
    m = re.search(r"^FAULTEND t=(\d+) s guard (\d+) fault-zone true S ([-\d.]+) C plan sp ([-\d.]+) over ([-+\d.]+) C", t, re.M)
    if m: r['trip'], r['guard'], r['S'], r['plan'], r['over'] = int(m.group(1)), m.group(2), float(m.group(3)), float(m.group(4)), float(m.group(5))
    tr = re.search(r"^TRIP .*? t=(\d+) s .*?zone (\d+) (guard \d+|Pico S\d+)", t, re.M)
    if tr: r['who'] = tr.group(3); 
    if tr and r['trip'] is None: r['trip'] = int(tr.group(1))
    m = re.search(r"finished (\d) faulted (\d)", t); r['fin'] = m.group(1) if m else None
    m = re.search(r"peakS ([-\d.]+) ([-\d.]+) ([-\d.]+)", t); r['peak'] = max(float(x) for x in m.groups()) if m else None
    return r
jobs = []
def add(name, env, pts, seeds):
    for pt, pe in pts.items():
        for z in (0, 1, 2):
            for s in range(seeds):
                jobs.append((name, pt, z, s, dict(env, RX_FAULT='weld', RX_FAULT_ZONE=z, RX_SEED=0x1234567 + 1000003 * s, RX_NOCT=1, **pe)))
if scen == 'h1':
    add('large_300_800_h2', dict(RX_FILE=G+'preset_large.txt', RX_PRESET='size_6h_3z', RX_MAX_H=14, RX_PROF=921), {'c700': dict(RX_FAULT_AT=700)}, 4)
    add('weak_300_800_h2', dict(RX_FILE=G+'preset_weak.txt', RX_PRESET='size_3h_3z_pwr0p7', RX_MAX_H=14, RX_PROF=921), {'c700': dict(RX_FAULT_AT=700)}, 2)
elif scen == 'r150':
    add('own3_r150_1000', dict(RX_FILE=G+'Ln.txt', RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=26, RX_PROF=922), {'start': dict(RX_FAULT_T=5), 'c300': dict(RX_FAULT_AT=300), 'c600': dict(RX_FAULT_AT=600), 'c900': dict(RX_FAULT_AT=900)}, 2)
elif scen == 'cool':
    add('own3_cool', dict(RX_FILE=G+'Ln.txt', RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=26, RX_PROF=923), {'c300': dict(RX_FAULT_AT=300), 'hold': dict(RX_FAULT_HOLD=1), 'cool': dict(RX_FAULT_T=8500)}, 2)
    add('large_cool', dict(RX_FILE=G+'preset_large.txt', RX_PRESET='size_6h_3z', RX_MAX_H=26, RX_PROF=923), {'c300': dict(RX_FAULT_AT=300), 'hold': dict(RX_FAULT_HOLD=1)}, 2)
def one(j):
    r = run(j[4]); return [j[0], j[1], j[2], j[3], r['inj'], r['trip'], r['who'], r['guard'], r['S'], r['plan'], r['over'], r['fin'], r['peak']]
with ThreadPoolExecutor(W) as ex: rows = list(ex.map(one, jobs))
with open(out, 'w', newline='') as f:
    w = csv.writer(f); w.writerow(['plant','point','zone','seed','inj_s','trip_s','who','guard','true_S','plan','true_over','fin','peakS']); w.writerows(rows)
print('rows', len(rows))
