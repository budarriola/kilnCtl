#!/usr/bin/env python3
"""G3PLANRISE item 3: welded relay (no current sensor unless CT=1) in a zone without a model, at the start / 300 C / 600 C / hold, each zone, ramps 60/150/300 C/h to 700-800 C.
usage: g3p_weld.py <exe> <out.csv> [--workers 8] [--ct 0|1] [--seeds 2]"""
import sys, os, csv, re, tempfile, shutil, subprocess
from concurrent.futures import ThreadPoolExecutor
ROOT = 'C:/wt/g3plan_scratch'; G = ROOT + '/g/'
exe = sys.argv[1]; out = sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 8)); CT = int(opt('--ct', 0)); NS = int(opt('--seeds', 2))
GF = os.environ.get('G3P_GAINS', 'Ln.txt'); OZ = GF.endswith('_oz.txt')
src = open(G + GF).read()
if 'RXPROF 911' not in src:
    ex = ''.join('RXPROF %d cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | %d %d 1200 | ramp %d hi\n' % (i, r, t, r) for i, r, t in ((911, 60, 700), (912, 150, 800), (913, 300, 800)))
    open(G + GF, 'w').write(src + ex)
PEAK = {901: 400, 902: 400, 903: 400, 911: 700, 912: 800, 913: 800}
PROFS = {'r60/400': (901, ('start', 'c300', 'hold')), 'r150/400': (902, ('start', 'c300', 'hold')), 'r300/400': (903, ('start', 'c300', 'hold')),
         'r60/700': (911, ('start', 'c300', 'c600')), 'r150/800': (912, ('start', 'c300', 'c600')), 'r300/800': (913, ('start', 'c300', 'c600'))}
POINTS = {'start': dict(RX_FAULT_T=5), 'c300': dict(RX_FAULT_AT=300), 'c600': dict(RX_FAULT_AT=600), 'hold': dict(RX_FAULT_HOLD=1)}
def run(e):
    env = dict(os.environ, RX_QUIET='1'); env.update({k: str(v) for k, v in e.items()})
    cwd = tempfile.mkdtemp(prefix='g3p_')
    try: p = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    r = dict(fin=None, peak=None, inj=None, injC=None, trip=None, guard='', txt='', S=None, plan=None, over=None, reading=None, end=None)
    m = re.search(r"FAULT injected at (\d+) s .*? at true (-?\d+) C", t)
    if m: r['inj'], r['injC'] = int(m.group(1)), int(m.group(2))
    m = re.search(r"^FAULTEND t=(\d+) s guard (\d+) fault-zone true S ([-\d.]+) C plan sp ([-\d.]+) over ([-+\d.]+) C", t, re.M)
    if m: r['trip'], r['guard'], r['S'], r['plan'], r['over'] = int(m.group(1)), m.group(2), float(m.group(3)), float(m.group(4)), float(m.group(5))
    m = re.search(r"^FAULTREAD t=\d+ reading ([-\d.]+)", t, re.M)
    if m and r['plan'] is not None: r['reading'] = float(m.group(1)) - r['plan']
    tr = re.search(r"^TRIP .*? RUN-FAULT: ([^\[]*)", t, re.M)
    r['txt'] = ('ct' if tr and 'element current' in tr.group(1) else 'rate' if tr and '(rate' in tr.group(1) else 'margin' if tr else '')
    m = re.search(r"end of run (\d+) s", t); r['end'] = int(m.group(1)) if m else None
    m = re.search(r"finished (\d) faulted (\d)", t); r['fin'] = m.group(1) if m else None
    m = re.search(r"peakS ([-\d.]+) ([-\d.]+) ([-\d.]+)", t); r['peak'] = max(float(x) for x in m.groups()) if m else None
    return r
jobs = []
for pn, (pid, pts) in PROFS.items():
    for pt in pts:
        pe = POINTS[pt]
        for z in ((0,) if OZ else (0, 1, 2)):
            for s in range(NS):
                e = dict(RX_FILE=G + GF, RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=26, RX_PROF=pid, RX_FAULT='weld', RX_FAULT_ZONE=z, RX_SEED=0x1234567 + 1000003 * s, **pe)
                if OZ: e['RX_ONEZONE'] = 1
                if not CT: e['RX_NOCT'] = 1
                jobs.append((pn, pt, z, s, e, pid))
def one(j):
    r = run(j[4]); return [j[0], j[1], j[2], j[3], CT, r['inj'], r['injC'], r['trip'], r['guard'], r['txt'], r['S'], r['plan'], r['over'], r['reading'], (r['trip'] - r['inj']) if r['trip'] is not None and r['inj'] is not None else '', r['fin'], r['peak'], PEAK[j[5]]]
with ThreadPoolExecutor(W) as ex: rows = list(ex.map(one, jobs))
with open(out, 'w', newline='') as f:
    w = csv.writer(f); w.writerow(['ramp', 'point', 'zone', 'seed', 'ct', 'inj_s', 'inj_C', 'trip_s', 'guard', 'path', 'true_S', 'plan', 'true_over', 'reading_over', 'delay_s', 'finished', 'peakS', 'plan_peak']); w.writerows(rows)
print('rows', len(rows))
