#!/usr/bin/env python3
"""G4WORN: for one faulting row, rerun with RX_TRACE and print the plateau-shape numbers at the trip second (the executor's own inputs rebuilt from the
10 s trace: 5 minute means of the reading, 10 minute climbs, peers' mean climbs) and which clauses of plateau_shape_ok_floor / plateau_stalled_kiln refuse.
usage: gw_clauses.py <exe> <gdir> plant gains cone hold [ENV=VAL ...]"""
import sys, os, re, csv, subprocess, tempfile, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
exe, G, pl, g, cone, hold = sys.argv[1:7]; extra = dict(a.split('=', 1) for a in sys.argv[7:])
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gw_run.py')).read()
ns = {}; exec(src.split("def run(j)")[0].split("exe, G, jobs, out = sys.argv[1:5]")[1].replace("W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 3", ''), {'os': os, 'sys': sys}, ns)
PL, CI, HI = ns['PL'], ns['CI'], ns['HI']
cwd = tempfile.mkdtemp(prefix='gwc_'); tr = os.path.join(cwd, 'tr.csv')
e = dict(os.environ, RX_QUIET='1', RX_TRACE=tr, RX_FILE=os.path.join(G, g + '.txt'), RX_PROF=str(100 + 10 * CI[cone] + HI[hold]))
e.update({k: str(v) for k, v in PL[pl].items()}); e.update(extra)
t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace').stdout
m = re.search(r"^TRIP .*? t=(\d+) s .*? zone (\d+) (guard \d+)", t, re.M)
if not m: print('no trip'); sys.exit()
T, tz = int(m.group(1)), int(m.group(2)); print('trip', T, 'zone', tz, m.group(3))
R = list(csv.DictReader(open(tr))); shutil.rmtree(cwd, ignore_errors=True)
def mean(z, a, b):
    v = [float(r['m%d' % z]) for r in R if a <= int(r['t']) < b]; return sum(v) / len(v)
cl = {}
for z in range(3):
    b = [mean(z, T - 300 * (9 - i), T - 300 * (8 - i)) for i in range(9)]
    cl[z] = [b[8 - 2 * (3 - k)] - b[6 - 2 * (3 - k)] for k in range(4)]
    print('zone', z, 'reading %.1f' % b[8], 'climbs', [round(x, 2) for x in cl[z]])
z = tz; peers = [q for q in range(3) if q != z]
pc = [sum(cl[q][k] for q in peers) / len(peers) for k in range(4)]
c = cl[z]; print('peers mean', [round(x, 2) for x in pc])
print('climb3<10:', c[3] < 10, ' own_fall_ok (>=-1 both):', c[2] >= -1 and c[3] >= -1)
print('stalled: sag both < -0.2:', c[2] < -0.2 and c[3] < -0.2, '| own k1..3 <= 1.25:', all(c[k] <= 1.25 for k in (1, 2, 3)), '| vs peers in [-0.25,+1.0]:', [round(c[k] - pc[k], 2) for k in (2, 3)], '| >= floor -3:', c[2] >= -3 and c[3] >= -3)
print('M1 own climbs all <= 2.5:', all(x <= 2.5 for x in c), c)
