#!/usr/bin/env python3
"""STALLEND row runner: one sim_realexec firing per row (real profile executor, ownerkiln2 plant), results as JSON.
usage: stallend_run.py <exe> <rows.json> <out.json> [workers]   (workers at most 6)
A row: tag, env (extra RX_* variables), prof (RXPROF index), gains (file in $SE_SCRATCH/g), bracket, var (seed set 0..3), maxh."""
import os, re, sys, json, subprocess
from concurrent.futures import ThreadPoolExecutor
S = os.environ.get('SE_SCRATCH', 'C:/wt/stallend_scr')
def run(row):
    tag, env = row['tag'], row['env']
    e = dict(os.environ, KILN_OWNERKILN_BRACKET=row.get('bracket', 'nom'), RX_VARIANT='4', RX_MAX_H=str(row.get('maxh', 80)), RX_KILN_MAX='1355',
             RX_FILE='%s/g/%s' % (S, row.get('gains', 'S.txt')), RX_PROF=str(row.get('prof', 14)), RX_SEED='0')
    var = row.get('var', 0)
    if var == 1: e.update(RX_SEED='11', RX_START_C='18', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='1')
    if var == 2: e.update(RX_SEED='12', RX_START_C='28', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='2')
    if var == 3: e.update(RX_SEED='13', RX_START_C='19', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='3')
    e.update(env)
    for k in list(e):
        if e[k] is None: del e[k]
    try:
        pr = subprocess.run([row['exe']], env=e, capture_output=True, text=True, errors='replace', timeout=3000); o, err = pr.stdout, pr.stderr
    except Exception as ex:
        return dict(tag=tag, err=str(ex))
    d = dict(tag=tag)
    m = re.search(r'ROW .*? end of run (\d+) s = ([\d.]+) h \(end of hold ([\d.]+) h\) \| finished (\d) faulted (\d)', o)
    r = re.search(r'RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.na]+) ([-+\d.na]+) ([-+\d.na]+) peakS (\d+) (\d+) (\d+) trips (\d+)', o)
    if 'START_REFUSED' in o or 'START REFUSED' in o: d['refused'] = (re.search(r'START.REFUSED:? ?(.*)', o) or re.search('.', 'x')).group(0)[:120]
    if m: d.update(end_h=float(m.group(2)), hold_end_h=float(m.group(3)), finished=int(m.group(4)), faulted=int(m.group(5)))
    if r: d.update(cone=[r.group(i) for i in (2, 3, 4)], peakS=[int(r.group(i)) for i in (5, 6, 7)], trips=int(r.group(8)))
    w = re.search(r'WZR reason (\d+)', o); d['wzr'] = int(w.group(1)) if w else None
    d['trip'] = [l[:200] for l in o.splitlines() if l.startswith('TRIP')][:1]
    d['obs'] = [[float(a) for a in re.findall(r'[-\d.]+(?:e[-+]?\d+)?', l.split(' ', 1)[1].replace('known', ' known').replace('peak ', 'peak ')) ] for l in []]
    obs = []
    for l in err.splitlines():
        if l.startswith('SEOBS'):
            t = l.split()
            kv = {t[i]: float(t[i + 1]) for i in range(1, len(t) - 1, 2)}
            obs.append([kv['t'], int(kv['n']), int(kv['peak']), kv['lastd'], kv['mind'], kv['maxrise'], kv['gap'], kv['needh'], int(kv['known']), int(kv['inst0']), kv['minfrac']])
    d['obs'] = obs
    return d
if __name__ == '__main__':
    exe, rows, out = sys.argv[1], json.load(open(sys.argv[2])), sys.argv[3]
    for r in rows: r['exe'] = exe
    with ThreadPoolExecutor(min(6, int(sys.argv[4]) if len(sys.argv) > 4 else 6)) as ex: res = list(ex.map(run, rows))
    json.dump(res, open(out, 'w')); print('done', len(res))
