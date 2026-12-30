#!/usr/bin/env python3
"""TCGAP noise band: the no-dropout firing of every plant and cone with 5 sensor-noise seeds (RX_SEED), so a row of the grid can be judged against what the plant does by itself.
usage: tg_seeds.py <exe> <gains dir> <out.csv> [--workers 4]. Prints per plant and cone: end time min/max (h) and the largest per-zone cone range."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
sys.argv_save = sys.argv
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 4
sys.argv = [sys.argv[0], exe, G, '/dev/null.csv']
import importlib.util
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'tg_run.py')).read().split('js = list(jobs())')[0]
ns = {'__file__': os.path.join(os.path.dirname(os.path.abspath(__file__)), 'tg_run.py')}; exec(src, ns)
PL, CONE, plant_cones = ns['PL'], ns['CONE'], ns['plant_cones']
def run(a):
    pl, cone, sd = a; env, fm = PL[pl]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[cone]), RX_FILE=os.path.join(G, fm)); e.update(env)
    if sd: e['RX_SEED'] = str(0x1234567 + sd * 7919)
    cwd = tempfile.mkdtemp(prefix='sd_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace').stdout
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M); rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
    return dict(plant=pl, cone=cone, seed=sd, end_h=m.group(2) if m else '', finished=m.group(3) if m else '', faulted=m.group(4) if m else '', cones='/'.join(rr.groups()) if rr else '')
jobs = [(pl, c, sd) for pl in PL for c in plant_cones(pl) for sd in range(5)]
rows = []
with ThreadPoolExecutor(W) as ex: rows = list(ex.map(run, jobs))
w = csv.DictWriter(open(out, 'w', newline=''), list(rows[0].keys())); w.writeheader(); w.writerows(rows)
import collections
g = collections.defaultdict(list)
for r in rows: g[(r['plant'], r['cone'])].append(r)
for k, v in g.items():
    hs = [float(r['end_h']) for r in v if r['end_h']]; cs = [[float(x) for x in r['cones'].split('/')] for r in v if r['cones']]
    rng = max(max(c[i] for c in cs) - min(c[i] for c in cs) for i in range(3)) if cs else 0
    print(k, 'end_h %.2f..%.2f' % (min(hs), max(hs)), 'cone range %.2f' % rng, 'faulted', sum(int(r['faulted'] or 0) for r in v), 'finished', sum(int(r['finished'] or 0) for r in v))
