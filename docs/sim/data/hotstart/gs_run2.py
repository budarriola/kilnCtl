#!/usr/bin/env python3
"""G4SEED runner. usage: gs_run.py <exe> <G> <out.csv> <jobs: plant:prof:seed:start[:extra],...> [--workers 6]
plant names as pg_run.py; prof 14=cone04 15=cone6 16=cone10 (hold variants via env RX_HOLD? none: preset profiles)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out, spec = sys.argv[1:5]
W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 6
OWN = dict(RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
def files(g): return g
PL = {
 'ok3_3z': dict(OWN, RX_VARIANT=5, RX_FILE='%s/L.txt'), 'ok3_1z': dict(OWN, RX_VARIANT=5, RX_FILE='%s/L_oz.txt', RX_ONEZONE=1),
 'ok3n_3z': dict(OWN, RX_VARIANT=5, RX_FILE='%s/Ln.txt'), 'ok3n_1z': dict(OWN, RX_VARIANT=5, RX_FILE='%s/Ln_oz.txt', RX_ONEZONE=1),
 'ok3b_3z': dict(OWN, RX_VARIANT=5, RX_FILE='%s/B.txt'),
 'own2_3z': dict(OWN, RX_FILE='%s/L.txt'), 'own2_1z': dict(OWN, RX_FILE='%s/L_oz.txt', RX_ONEZONE=1),
 'small_3z': dict(RX_FILE='%s/preset_small.txt', RX_PRESET='size_90min_3z', RX_MAX_H=24),
 'large_3z': dict(RX_FILE='%s/preset_large.txt', RX_PRESET='size_6h_3z', RX_MAX_H=40),
 'large_1z': dict(RX_FILE='%s/preset_large.txt', RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40),
 'nom_3z': dict(RX_FILE='%s/nom_Ln.txt', RX_MAX_H=40),
 'small_1z': dict(RX_FILE='%s/preset_small.txt', RX_PRESET='size_90min_3z', RX_ONEZONE=1, RX_MAX_H=24),
}
def run(j):
    pl, prof, seed, start = j[:4]; extra = dict(a.split('=', 1) for a in j[4:] if '=' in a and not a.startswith('TAG='))
    env = dict(PL[pl]); env['RX_FILE'] = env['RX_FILE'] % G
    if 'RX_FILE' in extra: env['RX_FILE'] = extra.pop('RX_FILE')
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(prof), RX_SEED=str(seed), RX_START_C=str(start))
    e.update({k: str(v) for k, v in env.items()}); e.update(extra)
    cwd = tempfile.mkdtemp(prefix='gs_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, prof=prof, seed=seed, start=start, extra=' '.join(a for a in j[4:] if a.startswith('TAG=')))
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_s'], r['fin'], r['flt'] = (int(m.group(1)), int(m.group(3)), int(m.group(4))) if m else (-1, -1, -1)
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)([^\n]*)", t, re.M)
    r['trip_s'], r['trip_zone'], r['trip_guard'], r['trip_msg'] = (int(tr.group(1)), int(tr.group(3)), tr.group(4), tr.group(5).strip()[:120]) if tr else ('', '', '', '')
    m = re.search(r"^RESULT .*? hours ([\d.]+) cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M); r['hours'], r['cone'] = (m.group(1), '/'.join(m.group(2, 3, 4))) if m else ('', '')
    m = re.search(r"^RESULT .*? peakS (\S+) (\S+) (\S+)", t, re.M); r['peakS'] = '/'.join(m.group(1, 2, 3)) if m else ''
    if 'START REFUSED' in t: r['trip_msg'] = re.search(r"START REFUSED: (.*)", t).group(1)[:100]
    return r
js = [tuple(x.split(':')) for x in spec.split(',')] if not os.path.exists(spec) else [tuple(l.strip().split('|')) for l in open(spec) if l.strip()]
COLS = ['plant', 'prof', 'seed', 'start', 'extra', 'end_s', 'fin', 'flt', 'trip_s', 'trip_zone', 'trip_guard', 'trip_msg', 'hours', 'cone', 'peakS']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done', len(js))
