#!/usr/bin/env python3
"""PAUSELIM matrix: pauses of given lengths at given temperatures, one lb_run.py row each (6 parallel at most).
usage: pl_matrix.py <exe> <gains dir g> <out.csv> --plants ok3:0.9,ok2:1.0 --cones 6 --levels 300,600,1000,1100,1115,1135 --durs 60,120,300,600,1800,7200 [--workers 6] [--extra K=V ...]
Level 0 with dur 0 is the row without a pause. Output columns are lb_run's plus pause_at, pause_s."""
import sys, os, subprocess, tempfile, csv, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = sys.argv[1], sys.argv[2], sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 6)); PL = [x.split(':') for x in opt('--plants', 'ok3:0.9').split(',')]
CONES = opt('--cones', '6').split(','); LV = [int(x) for x in opt('--levels', '1100').split(',')]; DU = [int(x) for x in opt('--durs', '60').split(',')]
EX = [sys.argv[i + 1] for i, a in enumerate(sys.argv) if a == '--extra']
here = os.path.dirname(os.path.abspath(__file__)); lb = os.path.join(here, '..', 'leadback', 'lb_run.py')
done = set(r['key'] for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
jobs = []
for pl, pw in PL:
    for c in CONES:
        jobs.append((pl, pw, c, 0, 0))
        for l in LV:
            for d in DU: jobs.append((pl, pw, c, l, d))
def key(j): return 'pl_%s_%s_c%s_%d_%d' % j[:5] if False else '%s_%s_c%s_%d_%d' % j
def run(j):
    if key(j) in done: return None
    pl, pw, c, l, d = j; tmp = tempfile.mkdtemp(prefix='plm_'); o = os.path.join(tmp, 'o.csv')
    cmd = [sys.executable, lb, exe, G, o, '--set', 'width', '--plants', pl, '--cones', c, '--pwrs', pw, '--slips', '0', '--workers', '1']
    if d: cmd += ['--env', 'RX_PAUSE_AT_C=%d' % l, '--env', 'RX_PAUSE_S=%d' % d]
    for e in EX: cmd += ['--env', e]
    subprocess.run(cmd, capture_output=True, text=True)
    try: r = list(csv.DictReader(open(o)))[0]
    except Exception: r = {'state': 'NORESULT'}
    shutil.rmtree(tmp, ignore_errors=True); r['key'] = key(j); r['pause_at'] = l; r['pause_s'] = d; return r
COLS = ['key', 'plant', 'cone', 'pwr', 'state', 'detail', 'trip_h', 'trip_zone', 'end_h', 'cones', 'peak', 'pause_at', 'pause_s']
new = not os.path.exists(out)
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if new: w.writeheader()
    for r in ex.map(run, jobs):
        if r: w.writerow(r); f.flush()
print('done')
