#!/usr/bin/env python3
"""lb_at3.py <exe> <at_ownerkiln3 dir> <out dir> [--modes 0,8,...] : cone 6 firings on ownerkiln3 (variant 5, nominal bracket, nominal supply, seed 0) with the gains of every autotune row of docs/sim/data/at_ownerkiln3/results/at_rows.jsonl (cold, nom bracket), plus set L with start 18 C (supply variation 1 of AT_OWNERKILN3). One CSV of results per LB_MODE.
Gains files are written to <out dir>/g (RXZ lines of the row + the RXPROF 14..16 lines of logtune2 L.txt, as AT_OWNERKILN3's gains_file)."""
import sys, os, json, re, subprocess, csv
from concurrent.futures import ThreadPoolExecutor
exe, A, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
modes = sys.argv[sys.argv.index('--modes') + 1].split(',') if '--modes' in sys.argv else ['0']
extra = dict(kv.split('=', 1) for kv in sys.argv[sys.argv.index('--env') + 1].split(';')) if '--env' in sys.argv else {}
trace = '--trace' in sys.argv
LDIR = os.environ.get('LB_LFILE') or os.path.join(A, '..', 'logtune2', 'gains', 'L.txt'); os.makedirs(out + '/g', exist_ok=True)
keep = [l for l in open(LDIR).read().splitlines() if l.startswith('RXPROF') and int(l.split()[1]) in (14, 15, 16)]
rows = [json.loads(l) for l in open(A + '/results/at_rows.jsonl')] if os.path.exists(A + '/results/at_rows.jsonl') else []
jobs = []
for d in rows:
    if d.get('bracket') == 'nom' and d.get('mode') == 'cold' and d.get('class') in ('result', 'saveable on request') and d.get('gains_ok'):
        f = '%s/g/%s_s%d.txt' % (out, d['level'], d['seed']); open(f, 'w', newline='\n').write('\n'.join(d['rxz'] + keep) + '\n'); jobs.append(('%s_s%d' % (d['level'], d['seed']), f, {}))
import glob
if not rows: jobs += [(os.path.basename(f)[:-4], f, {}) for f in sorted(glob.glob(out + '/g/*.txt'))]   # the gains files of an earlier run (the at_ownerkiln3 results are not needed again)
jobs.append(('setL_start18', os.path.abspath(LDIR), dict(RX_SEED='11', RX_START_C='18', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='1')))
jobs.append(('setL_nominal', os.path.abspath(LDIR), {}))
def run(a):
    (name, f, var), m = a
    e = dict(os.environ, KILN_OWNERKILN_BRACKET='nom', RX_VARIANT='5', RX_MAX_H='60', RX_QUIET='1', RX_KILN_MAX='1355', RX_FILE=f, RX_PROF='15', LB_MODE=m, RX_PHASE='')
    e.pop('RX_PHASE')
    e.update(var); e.update(extra)
    if trace: e['RX_TRACE'] = '%s/tr_%s_m%s.csv' % (out, name, m)
    o = subprocess.run([exe], env=e, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    if trace: open('%s/out_%s_m%s.txt' % (out, name, m), 'w').write(o)
    fin = re.search(r'finished (\d) faulted (\d)', o); r = re.search(r'RESULT .*? hours ([\d.]+) cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\d+) (\d+) (\d+)', o)
    fs = re.search(r'FINSHORT ([^\n]*)', o)
    return dict(name=name, mode=m, finished=fin.group(1) if fin else '', faulted=fin.group(2) if fin else '', hours=r.group(1) if r else '', cones='/'.join(r.group(i) for i in (2, 3, 4)) if r else '', peak='/'.join(r.group(i) for i in (5, 6, 7)) if r else '', finshort=(fs.group(1)[:70] if fs else ''))
with ThreadPoolExecutor(3) as ex: res = list(ex.map(run, [(j, m) for m in modes for j in jobs]))
w = csv.DictWriter(sys.stdout, ['name', 'mode', 'finished', 'faulted', 'hours', 'cones', 'peak', 'finshort'], lineterminator='\n'); w.writeheader(); [w.writerow(r) for r in res]
