#!/usr/bin/env python3
"""INTBAND round 3: first-hold rows. usage: fh_run.py <exe> <out.csv> [--workers 5] [--seeds 3]
A climb of 300 C/h to a first hold of 90 / 120 / 200 / 400 C for 2 h, then 150 C/h up by 300 C; one-zone plants, four gain sets.
Printed: FH max_over (hottest true zone temperature above the hold) and the seconds zone 0 spent more than 5 / 10 / 20 C over (RX_FH_C in sim_realexec.c)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor, as_completed
exe, out = sys.argv[1], sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 5)); NSEED = int(opt('--seeds', 3)); ONLY = opt('--plants', '')
G = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'g')
OWN = dict(RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'nom_1z': (dict(RX_MAX_H=40, RX_ONEZONE=1), 'nom_Ln_oz.txt'),
      'large_1z': (dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'preset_large.txt'),
      'small_1z': (dict(RX_PRESET='size_90min_3z', RX_ONEZONE=1, RX_MAX_H=24), 'preset_small.txt'),
      'own2_1z': (dict(OWN, RX_ONEZONE=1), 'Ln_oz.txt'), 'ok3_1z': (dict(OWN, RX_VARIANT=5, RX_ONEZONE=1), 'Ln_oz.txt')}
GAINS = {'def': None, 'kiln': (0.037, 370.0), 'k01t900': (0.01, 900), 'k02t900': (0.02, 900)}
HOLDS = (90, 120, 200, 400)
def gfile(plant, gid, hold):
    base = PL[plant][1]
    t = open(os.path.join(G, base), errors='replace').read()
    if GAINS[gid]:
        kp, ti = GAINS[gid]
        t = re.sub(r'(RXZ \d+ kp )\S+( ki )\S+', lambda m: '%s%.8g%s%.8g' % (m.group(1), kp, m.group(2), kp / ti), t)
    t = '\n'.join(l for l in t.splitlines() if not l.startswith('RXPROF')) + '\n'
    t += 'RXPROF 950 cone 19 xc 19 lpc 1.8 planf 1.0 n 2 | 300 %d 7200 150 %d 0 | first hold %d\n' % (hold, hold + 300, hold)
    return t
def run(j):
    pl, gid, hold, seed = j
    e = dict(os.environ, RX_QUIET='1', RX_PROF='950', RX_FH_C=str(hold), RX_SEED=str(0x1234567 + seed * 7919))
    for k in list(e):
        if k.startswith('RX_') and k not in ('RX_QUIET', 'RX_PROF', 'RX_FH_C', 'RX_SEED'): e.pop(k)
    e.update({k: str(v) for k, v in PL[pl][0].items()})
    cwd = tempfile.mkdtemp(prefix='fh_'); fn = os.path.join(cwd, 'row.txt')
    open(fn, 'w').write(gfile(pl, gid, hold)); e['RX_FILE'] = fn
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, gains=gid, hold=hold, seed=seed)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_h'], r['fin'], r['flt'] = (m.group(2), m.group(3), m.group(4)) if m else ('', -1, -1)
    m = re.search(r"START REFUSED: (.*)", t); r['refused'] = m.group(1)[:60] if m else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M); r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
    m = re.search(r"^FH hold \S+ max_over (\S+) over5_s (\d+) over10_s (\d+) over20_s (\d+)", t, re.M)
    r['max_over'], r['over5_s'], r['over10_s'], r['over20_s'] = m.groups() if m else ('', '', '', '')
    return r
js = [(pl, g, h, s) for pl in PL if not ONLY or pl in ONLY.split(',') for g in GAINS for h in HOLDS for s in range(NSEED)]
print('rows', len(js), flush=True)
COLS = ['plant', 'gains', 'hold', 'seed', 'end_h', 'fin', 'flt', 'refused', 'trip', 'max_over', 'over5_s', 'over10_s', 'over20_s']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for fu in as_completed([ex.submit(run, j) for j in js]): w.writerow(fu.result()); f.flush()
print('done')
