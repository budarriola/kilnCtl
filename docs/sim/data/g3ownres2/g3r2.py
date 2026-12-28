#!/usr/bin/env python3
"""G3OWNRES runner. usage: g3_run.py <exe> <gains dir> <out.csv> <jobfile> [workers]
job: plant,cone,pct,start,ct,seed,noise[,extra K=V;K=V]"""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out, jf = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], sys.argv[4]
W = int(sys.argv[5]) if len(sys.argv) > 5 else 4
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
NM = dict(RX_NOMODEL='7')
PL = {'ok3z1': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt'), 'onez': (dict(RX_ONEZONE='1', RX_J7SRC='1', RX_J7_SHADOW='1', RX_J7_BIAS='0.4', RX_CTOT='33000'), 'reh_v0_c33000.txt'),
      'ok3_at': (dict(OK, RX_VARIANT='5'), 'at_ok3.txt'), 'ok3_tube': (dict(OK, RX_VARIANT='5'), 'tube_study_ownerkiln3_autotune.txt'),
      'ok3_L': (dict(OK, RX_VARIANT='5'), 'L.txt'), 'ok3_B': (dict(OK, RX_VARIANT='5'), 'B.txt'),
      'ok3_atnm': (dict(OK, RX_VARIANT='5', **NM), 'at_ok3.txt'),
      'ok2_L': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok2_B': (dict(OK, RX_VARIANT='4'), 'B.txt'), 'ok2_Lnm': (dict(OK, RX_VARIANT='4', **NM), 'L.txt'),
      'large_at': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'at_large.txt'), 'small_at': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'at_small.txt'),
      'large_nm': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', **NM), 'at_large.txt'), 'small_nm': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', **NM), 'at_small.txt')}
def run(j):
    pl, cone, pct, st, ct, seed, noise = j[:7]; extra = j[7] if len(j) > 7 else ''
    env, fm = PL[pl]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[cone])); e.update(env); e['RX_FILE'] = os.path.join(G, fm)
    if pct != '100': e['RX_PWR_X'] = str(float(pct) / 100.0)
    if ct == '0': e['RX_NOCT'] = '1'
    if st != '-': e['RX_START_C'] = st
    if seed != '-': e['RX_SEED'] = seed
    if noise != '-': e['RX_NOISE_C'] = noise
    for kv in filter(None, extra.split(';')): k, v = kv.split('=', 1); e[k] = v
    cwd = tempfile.mkdtemp(prefix='g3_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, cone=cone, pct=pct, start=st, ct=ct, seed=seed, noise=noise, extra=extra)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)[^:]*RUN-FAULT: (.*)$", t, re.M)
    if re.search(r"START REFUSED: (.*)", t): r['state'] = 'REFUSED'
    elif 'FINSHORT' in t: r['state'] = 'FINSHORT'
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    if tr and flt == 1:
        r['guard'] = tr.group(4); r['trip_s'] = tr.group(1); r['trip_zone'] = tr.group(3); r['msg'] = tr.group(5)[:70]
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
    if rr: r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3))
    return r
js = [ln.strip().split(',') for ln in open(jf) if ln.strip() and not ln.startswith('#')]
COLS = ['plant', 'cone', 'pct', 'start', 'ct', 'seed', 'noise', 'extra', 'state', 'guard', 'trip_s', 'trip_zone', 'end_h', 'cones', 'msg']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
