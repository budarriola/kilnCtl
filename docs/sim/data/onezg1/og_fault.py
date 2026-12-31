#!/usr/bin/env python3
"""ONEZONE-G1B fault rows. usage: og_fault.py <exe> <out.csv> [--workers 2]
Real faults (dead, weak 0.5, detached, frozen, weld, pulled) on large_1z and ok3_1z, cold start (inject at true 600 and 1000 C)
and hot starts 600/800/1000/1100 C (inject 700 s and 1500 s after the start), with and without a current sensor (RX_NOCT)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, out = sys.argv[1], sys.argv[2]
W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 2
G = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'intband', 'g')).replace('\\', '/')
OWN = dict(RX_VARIANT=5, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40, RX_ONEZONE=1, RX_FILE=G + '/Ln_oz.txt')
PL = {'large_1z': dict(RX_FILE=G + '/preset_large.txt', RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'ok3_1z': OWN}
FL = {'dead': {}, 'weak': dict(RX_FAULT_FRAC=0.5), 'detached': {}, 'frozen': {}, 'weld': {}, 'pulled': {}}
def jobs():
    for pl in PL:
        for ct in (1, 0):
            for fl in FL:
                for inj in (('at', 600), ('at', 1000)): yield (pl, 18, ct, fl, inj)
                for st in (600, 800, 1000, 1100):
                    for dt in (700, 1500): yield (pl, st, ct, fl, ('t', dt))
def run(j):
    pl, st, ct, fl, inj = j
    e = dict(os.environ, RX_QUIET='1', RX_PROF='15', RX_SEED='1', RX_START_C=str(st), RX_FAULT=fl, RX_FAULT_ZONE='0')
    for k in list(e):
        if k.startswith('RX_') and k not in ('RX_QUIET', 'RX_PROF', 'RX_SEED', 'RX_START_C', 'RX_FAULT', 'RX_FAULT_ZONE'): e.pop(k)
    e.update({k: str(v) for k, v in PL[pl].items()}); e.update({k: str(v) for k, v in FL[fl].items()})
    if not ct: e['RX_NOCT'] = '1'
    if inj[0] == 'at': e['RX_FAULT_AT'] = str(inj[1])
    else: e['RX_FAULT_T'] = str(inj[1])
    cwd = tempfile.mkdtemp(prefix='og_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, start=st, ct=ct, fault=fl, inj='%s%d' % inj)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_s'], r['fin'], r['flt'] = (int(m.group(1)), int(m.group(3)), int(m.group(4))) if m else (-1, -1, -1)
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M); r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+)", t, re.M); r['cone'] = m.group(1) if m else ''
    m = re.search(r"^RESULT .*? peakS (\S+)", t, re.M); r['peakS'] = m.group(1) if m else ''
    return r
js = list(jobs()); COLS = ['plant', 'start', 'ct', 'fault', 'inj', 'end_s', 'fin', 'flt', 'trip', 'cone', 'peakS']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done', len(js))
