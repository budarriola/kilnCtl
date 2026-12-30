#!/usr/bin/env python3
"""COUPLING-G4 runner: one sim_realexec firing per row (host simulation, no kiln).
usage: cg4_run.py <exe> <gains dir> <out.csv> <jobfile> [workers]; job line: plant,cone,pct,ct(1/0),coupling(0=none, ratio),mode(col|row)[,extra K=V;K=V]"""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out, jf = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], sys.argv[4]
W = int(sys.argv[5]) if len(sys.argv) > 5 else 4
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok3': (dict(OK, RX_VARIANT='5'), 'at_ok3.txt'), 'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'),
      'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'at_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'at_small.txt'),
      'large_hand': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small_hand': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt'),
      'ok3_L': (dict(OK, RX_VARIANT='5'), 'L.txt')}
def run(j):
    pl, cone, pct, ct, cp, mode = j[:6]; extra = j[6] if len(j) > 6 else ''
    env, fm = PL[pl]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[cone])); e.update(env); e['RX_FILE'] = os.path.join(G, fm)
    if pct != '100': e['RX_PWR_X'] = str(float(pct) / 100.0)
    if ct == '0': e['RX_NOCT'] = '1'
    if float(cp) > 0:
        e['RX_COUPLING'] = cp
        if mode == 'row': e['RX_COUPLING_ROW'] = '1'
    for kv in filter(None, extra.split(';')): k, v = kv.split('=', 1); e[k] = v
    cwd = tempfile.mkdtemp(prefix='cg_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, cone=cone, pct=pct, ct=ct, coupling=cp, mode=mode, extra=extra)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    if re.search(r"START REFUSED: (.*)", t): r['state'] = 'REFUSED'; r['detail'] = re.search(r"START REFUSED: (.*)", t).group(1)[:80]
    elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1) or 'guard 1 safety thermocouple end'
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    if tr and flt == 1: r['detail'] = tr.group(4); r['trip_h'] = tr.group(2); r['trip_zone'] = tr.group(3)
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    if rr: r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3))
    if os.environ.get('CG_SAVE'): open(os.path.join(os.environ['CG_SAVE'], '_'.join(map(str, j)).replace(';', '+').replace('=', '-') + '.out'), 'w').write(t)
    return r
js = [ln.strip().split(',') for ln in open(jf) if ln.strip() and not ln.startswith('#')]
COLS = ['plant', 'cone', 'pct', 'ct', 'coupling', 'mode', 'extra', 'state', 'detail', 'trip_h', 'trip_zone', 'end_h', 'cones']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
