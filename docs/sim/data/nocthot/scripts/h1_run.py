#!/usr/bin/env python3
"""NOCTHOT H1 sweep runner (docs/sim/NOCTHOT_STUDY.md 9): one sim_realexec firing per row, host simulation only, no kiln.
usage: h1_run.py <exe> <gains dir> <out.csv> --set healthy|onezone|fault [--workers 4] [--x 0.8] [--sl 0] [--lim 30] [--zones 0,1,2] [--ats 600,700,850,1000] [--faults frozen,nstuck,slide0.05,slide0.1,slide0.3] [--pwrs 1.0,0.9,0.8,0.7,0.5] [--fracs 0.85,0.7,0.5] [--dev 1] [--tau 900] [--own 0] [--ct 0,1] [--plants ok2,ok3,s6h] [--cones 04,6,10]
exe: a sim_realexec built with /DNOCTHOT_SWEEP (the sweep switches NH_X, NH_SL_H, NH_LIM_H are read by nocthot_note only then; NH_X=0 = relief without the duty condition, NH_LIM_H=0 = no relief = dev behaviour for a zone without a sample).
gains dir: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then RXPROF 14/15/16 of L.txt appended to preset_*.txt.
rows:
  healthy: whole kiln at 100/90/80/70/50 % element power (RX_PWR_X), cone 04/6/10, plants ok2 / ok3 / s6h (size_6h_3z preset), no current sensors (RX_NOCT) and with
  onezone: ONE weak zone (RX_WEAK_FRAC = 0.85 / 0.7 / 0.5 on each zone, peers full), cone 04/6/10
  fault:   a thermocouple that reads low: frozen (noise free), nstuck (stuck with noise at the injection reading), slide 0.05 / 0.1 / 0.3 C/min, injected when the zone's true node reaches 600/700/850/1000 C, on each zone"""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
SET, W = opt('--set', 'healthy'), int(opt('--workers', 4))
NH = {k: opt('--' + a, None) for k, a in (('NH_X', 'x'), ('NH_SL_H', 'sl'), ('NH_LIM_H', 'lim'), ('NH_DEV', 'dev'), ('NH_TAU', 'tau'), ('NH_OWN', 'own'))}
CTS = [int(c) for c in opt('--ct', '0,1').split(',')]
PLS = opt('--plants', 'ok2,ok3,s6h').split(',')
CONES = opt('--cones', '04,6,10').split(',')
ZS = [int(z) for z in opt('--zones', '0,1,2').split(',')]
ATS = opt('--ats', '600,700,850,1000').split(',')
FLS = opt('--faults', 'frozen,nstuck,slide0.05,slide0.1,slide0.3').split(',')
PWRS = opt('--pwrs', '1.0,0.9,0.8,0.7,0.5').split(',')
FRS = opt('--fracs', '0.85,0.7,0.5').split(',')
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'), 's6h': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'),
      's90': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt')}
def jobs():
    for pl in PLS:
        for cone in CONES:
            for ct in CTS:
                if SET == 'healthy':
                    for pwr in PWRS: yield dict(plant=pl, cone=cone, ct=ct, pwr=pwr)
                elif SET == 'onezone':
                    for z in ZS:
                        for f in FRS: yield dict(plant=pl, cone=cone, ct=ct, weak=f, zone=z)
                elif SET == 'fault':
                    for z in ZS:
                        for at in ATS:
                            for fl in FLS: yield dict(plant=pl, cone=cone, ct=ct, fault=fl, at=at, zone=z)
def run(j):
    env, fm = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]), RX_FILE=os.path.join(G, fm))
    for k in ('RX_NOCT', 'RX_FAULT', 'RX_FAULT_AT', 'RX_FAULT_HOLD', 'RX_FAULT_ZONE', 'RX_FAULT_T', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_WEAK_FRAC', 'RX_WEAK_ZONE', 'RX_SLIDE_CPM', 'RX_STUCK_AT_INJ', 'NH_X', 'NH_SL_H', 'NH_LIM_H', 'NH_DEV', 'NH_TAU', 'NH_OWN'): e.pop(k, None)
    e.update(env)
    if not j['ct']: e['RX_NOCT'] = '1'
    for k, v in NH.items():
        if v is not None: e[k] = v
    if j.get('pwr') and j['pwr'] != '1.0': e['RX_PWR_X'] = j['pwr']
    if j.get('weak'): e['RX_WEAK_FRAC'] = j['weak']; e['RX_WEAK_ZONE'] = str(j['zone'])
    if j.get('fault'):
        fl = j['fault']; e['RX_FAULT_ZONE'] = str(j['zone']); e['RX_FAULT_AT'] = j['at']
        if fl.startswith('slide'): e['RX_FAULT'] = 'slide'; e['RX_SLIDE_CPM'] = fl[5:]
        else: e['RX_FAULT'] = fl
        if fl == 'nstuck': e['RX_STUCK_AT_INJ'] = '1'
    key = '_'.join(str(j.get(k, '')) for k in ('plant', 'cone', 'ct', 'pwr', 'weak', 'fault', 'at', 'zone'))
    cwd = tempfile.mkdtemp(prefix='nh1_'); r = dict(j); r['key'] = key
    try:
        t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
        m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
        fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
        fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
        tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
        if re.search(r"START REFUSED", t): r['state'] = 'REFUSED'
        elif fs: r['state'] = 'SHORT'
        elif flt == 1: r['state'] = 'FAULT'
        elif fin == 1: r['state'] = 'DONE'
        elif m: r['state'] = 'UNFIN'
        else: r['state'] = 'NORESULT'
        if tr and r['state'] == 'FAULT': r['detail'] = tr.group(4); r['tripzone'] = tr.group(3)
        if fs: r['detail'] = (fs.group(1) or 'g1 safety tc'); r['tripzone'] = fs.group(2) or ''
        rr = re.search(r"RESULT .*? cone_bot_mid_top ([-+\d.na]+) ([-+\d.na]+) ([-+\d.na]+) peakS (\d+) (\d+) (\d+)", t)
        if rr: r['cone_bmt'] = '/'.join(rr.group(i) for i in (1, 2, 3)); r['peakS'] = '/'.join(rr.group(i) for i in (4, 5, 6))
    except Exception as ex: r['state'] = 'ERR'; r['detail'] = str(ex)[:60]
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return r
COLS = ['key', 'plant', 'cone', 'ct', 'pwr', 'weak', 'fault', 'at', 'zone', 'state', 'detail', 'tripzone', 'end_h', 'cone_bmt', 'peakS']
js = list(jobs()); print('rows', len(js), flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
