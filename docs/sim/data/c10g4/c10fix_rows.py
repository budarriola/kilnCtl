#!/usr/bin/env python3
"""C10G4 review-fix rows (docs/sim/C10G4_STUDY.md section 12): host simulation only, one sim_realexec firing per row.
usage: c10fix_rows.py <exe> <gains dir> <out.csv> --set dropout|sudden|margin [--workers 3] [--noise C] [--ends endsfile.csv]
  dropout: ownerkiln3, cone 10, gains L, sensors on, nominal: ONE thermocouple dropout (RX_FAULT=open, 30 s or 120 s) on each zone at 14.0, 15.0, 16.0, 16.5 h (24 rows)
  sudden:  ownerkiln2 / ownerkiln3, cone 6 / 10, each zone: the element drops to half power (RX_FAULT=weak, RX_FAULT_FRAC=0.5) at the control run's peak-hold start minus 20..240 min in steps of 20 (144 rows)
  margin:  the 9 target rows with a 10 s trace; prints the tripping zone's four 10 minute climbs (5 minute bucket means of the reading, as the executor's history) and the largest, per row
The verdict parsing is the one of c10g4_run.py."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
SET, W, NOISE = opt('--set', 'dropout'), int(opt('--workers', 3)), opt('--noise', '')
CONE = {'6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
VAR = {'ok2': '4', 'ok3': '5'}
ENDS = {'ok2_6': 31660, 'ok3_6': 32090, 'ok2_10': 55360, 'ok3_10': 61000}  # second at which the control run (no fault, nominal) starts its peak hold (the last dwell start in the 10 s trace)
def jobs():
    if SET == 'dropout':
        for z in (0, 1, 2):
            for at in (14.0, 15.0, 16.0, 16.5):
                for dur in (30, 120): yield dict(plant='ok3', cone='10', fault='open', zone=z, t=int(at * 3600), dur=dur, frac='')
    elif SET == 'sudden':
        for pl in ('ok2', 'ok3'):
            for cone in ('6', '10'):
                for z in (0, 1, 2):
                    for back in range(20, 241, 20): yield dict(plant=pl, cone=cone, fault='weak', zone=z, t=ENDS[pl + '_' + cone] - back * 60, dur='', frac='0.5')
    elif SET == 'margin':
        for br in ('nom', 'low', 'high'):
            for seed in (0, 1, 2): yield dict(plant='ok3', cone='10', fault='', zone='', t='', dur='', frac='', br=br, seed=seed)
def run(j):
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]), RX_VARIANT=VAR[j['plant']], RX_FILE=os.path.join(G, 'L.txt'))
    for k in ('RX_NOCT', 'RX_FAULT', 'RX_FAULT_AT', 'RX_FAULT_HOLD', 'RX_FAULT_ZONE', 'RX_FAULT_T', 'RX_FAULT_DUR', 'RX_FAULT_FRAC', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_NOISE_C'): e.pop(k, None)
    e.update(OK); e['KILN_OWNERKILN_BRACKET'] = j.get('br', 'nom')
    if j.get('seed'): e['RX_SEED'] = str(0x1234567 + j['seed'] * 7919)
    if NOISE: e['RX_NOISE_C'] = NOISE
    if j['fault']:
        e['RX_FAULT'] = j['fault']; e['RX_FAULT_ZONE'] = str(j['zone']); e['RX_FAULT_T'] = str(j['t'])
        if j['dur']: e['RX_FAULT_DUR'] = str(j['dur'])
        if j['frac']: e['RX_FAULT_FRAC'] = j['frac']
    key = '_'.join(str(j[k]) for k in ('plant', 'cone') ) + '_' + '_'.join(str(j.get(k, '')) for k in ('zone', 't', 'dur', 'frac', 'br', 'seed'))
    cwd = tempfile.mkdtemp(prefix='c10fix_')
    if SET == 'margin': e['RX_TRACE'] = os.path.join(cwd, 'tr.csv')
    r = dict(j); r['key'] = key
    try:
        t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
        m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
        fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
        fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
        tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
        if re.search(r"START REFUSED", t): r['state'] = 'REFUSED'
        elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1) or 'guard 1 safety thermocouple end'; r['tripzone'] = fs.group(2) or ''; r['trip_s'] = fs.group(3) or fs.group(4) or ''
        elif flt == 1: r['state'] = 'FAULT'
        elif fin == 1: r['state'] = 'FINISHED'
        elif m: r['state'] = 'UNFINISHED'
        else: r['state'] = 'NORESULT'
        if tr and r['state'] == 'FAULT': r['detail'] = tr.group(4); r['tripzone'] = tr.group(3); r['trip_s'] = tr.group(1)
        if SET == 'margin' and r.get('trip_s') and os.path.exists(os.path.join(cwd, 'tr.csv')):
            rows = list(csv.DictReader(open(os.path.join(cwd, 'tr.csv')))); tend = int(r['trip_s'])
            nb = tend // 300; res = []
            for z in range(3):
                bk = []
                for b in range(nb - 9, nb):
                    xs = [float(q['m%d' % z]) for q in rows if 300 * b < float(q['t']) <= 300 * (b + 1)]
                    bk.append(sum(xs) / len(xs) if xs else float('nan'))
                cl = [bk[8 - 2 * (3 - k)] - bk[6 - 2 * (3 - k)] for k in range(4)]
                res.append(cl)
            tz = int(r['tripzone']) if r.get('tripzone') != '' else 0
            r['climbs_trip_zone'] = ' '.join('%.2f' % c for c in res[tz]); r['max_climb_trip_zone'] = '%.2f' % max(res[tz]); r['max_climb_any'] = '%.2f' % max(max(c) for c in res)
    except Exception as ex: r['state'] = 'ERR'; r['detail'] = str(ex)[:60]
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return r
COLS = ['key', 'plant', 'cone', 'zone', 't', 'dur', 'frac', 'br', 'seed', 'state', 'detail', 'tripzone', 'trip_s', 'end_h', 'climbs_trip_zone', 'max_climb_trip_zone', 'max_climb_any']
js = list(jobs()); print('rows', len(js), flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
