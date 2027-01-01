#!/usr/bin/env python3
"""G4WORN runner. usage: gw_run.py <exe> <gdir> <jobs.tsv> <out.csv> [--workers 3]
jobs.tsv: tag<TAB>plant<TAB>gains<TAB>cone(04|6|10)<TAB>hold(0|10|60)<TAB>ENV=VAL ... ; plant: ok3_3z own2_3z ok_3z (variant 3) large_1z ok3_1z own2_1z
gains: L Ln B (3z)  L_oz B_oz (1z)  preset_large. One firing per process (RX_QUIET). Zone order bottom / middle / top."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, jobs, out = sys.argv[1:5]
W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 3
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'ok3_3z': dict(OWN, RX_VARIANT=5), 'own2_3z': dict(OWN, RX_VARIANT=4), 'ok_3z': dict(OWN, RX_VARIANT=3),
      'ok3_1z': dict(OWN, RX_VARIANT=5, RX_ONEZONE=1), 'own2_1z': dict(OWN, RX_VARIANT=4, RX_ONEZONE=1),
      'large_1z': dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'large_3z': dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'small_1z': dict(RX_PRESET='size_90min_3z', RX_ONEZONE=1, RX_MAX_H=40)}
CI = {'04': 0, '6': 1, '10': 2}; HI = {'0': 0, '10': 1, '60': 2}
def trip_detail(cwd, trip_s, pl):
    # per zone at the trip: mean duty last 10 min, fall over last 10 min, sp - reading, ct mean (on-share), peak so far
    try:
        R = list(csv.DictReader(open(os.path.join(cwd, 'tr.csv'))))
        T = int(trip_s) if trip_s else int(R[-1]['t'])
        w = [x for x in R if T - 600 <= int(x['t']) <= T]; v = [x for x in R if T - 1200 <= int(x['t']) < T - 600]
        out = []
        for z in range(3):
            mm = lambda k, L: sum(float(x[k + str(z)]) for x in L) / max(len(L), 1)
            out.append('z%d:d%.2f,fall%.1f,dist%.0f,ct%.1f' % (z, mm('d', w), mm('m', w) - mm('m', v), float(w[-1]['sp']) - mm('m', w), mm('ct', w)))
        return ' '.join(out)
    except Exception as ex: return 'ERR %s' % ex
def run(j):
    tag, pl, g, cone, hold = j[:5]; extra = dict(a.split('=', 1) for a in j[5:] if '=' in a)
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, g + '.txt'), RX_PROF=str(extra.pop('RX_PROFID')))
    e.update({k: str(v) for k, v in PL[pl].items()}); e.update(extra)
    cwd = tempfile.mkdtemp(prefix='gs_'); e['RX_TRACE'] = os.path.join(cwd, 'tr.csv')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: pass
    r = dict(tag=tag, plant=pl, gains=g, cone=cone, hold=hold, env=' '.join(j[5:]))
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    end_s, fin, flt = (int(m.group(1)), int(m.group(3)), int(m.group(4))) if m else (-1, -1, -1)
    r['end_s'] = end_s; r['hours'] = '%.2f' % (end_s / 3600) if end_s >= 0 else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)([^\n]*)", t, re.M)
    fs = re.search(r"^FINSHORT ([^(]*)\(finished short, no trip\)", t, re.M)
    if 'START REFUSED' in t: st = 'REFUSED'
    elif flt == 1 and tr: st = 'FAULT'
    elif flt == 1: st = 'FAULT?'
    elif fin == 1 and fs: st = 'SHORT'
    elif fin == 1: st = 'DONE'
    elif fin == 0: st = 'RUNNING'
    else: st = 'ERR'
    r['state'] = st; r['finshort'] = fs.group(1).strip() if fs and st == 'SHORT' else ''
    r['guard'], r['trip_s'], r['trip_zone'] = (tr.group(4), tr.group(1), tr.group(3)) if tr and st.startswith('FAULT') else ('', '', '')
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    r['cone_err'] = '/'.join(m.group(1, 2, 3)) if m else ''; r['peakS'] = '/'.join(m.group(4, 5, 6)) if m else ''
    r['trip_detail'] = trip_detail(cwd, r['trip_s'], pl)
    td = os.environ.get('G4S_TRACES')
    if td and os.path.exists(os.path.join(cwd, 'tr.csv')): os.makedirs(td, exist_ok=True); shutil.copy(os.path.join(cwd, 'tr.csv'), os.path.join(td, tag + '.csv'))
    shutil.rmtree(cwd, ignore_errors=True)
    return r
js = [l.rstrip('\n').split('\t') for l in open(jobs) if l.strip() and not l.startswith('#')]
COLS = ['tag', 'plant', 'gains', 'cone', 'hold', 'env', 'state', 'guard', 'trip_s', 'trip_zone', 'finshort', 'hours', 'end_s', 'peakS', 'cone_err', 'trip_detail']
done = set()
if os.path.exists(out): done = {r['tag'] for r in csv.DictReader(open(out))}
js = [j for j in js if j[0] not in done]
new = not os.path.exists(out)
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if new: w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done', len(js))
