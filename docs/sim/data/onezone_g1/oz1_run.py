#!/usr/bin/env python3
"""ONEZONE-G1 sweep runner (docs/sim/ONEZONE_G1_STUDY.md): one sim_realexec firing per row, host simulation only, no kiln.
usage: oz1_run.py <sim_realexec exe> <gains dir g> <out.csv> --set healthy|fault [--workers 6] [--plants ok3z1,ok2z1,large1z,s6h1z,s90z1] [--cones 04,6,10]
       [--pwrs 1.0,0.9,0.85,0.8,0.7] [--ct 1,0] [--j7 none,ind,same] [--noises 0,3] [--steps 0,5,8,15] [--faults dead,weak25,...] [--ats 600,900,hold] [--trace-dir D] [--only key-substring] [--keys file] [--seeds 1,2] [--uneven 0,0.8,-0.8] [--noise-steps] [--fsteps 0,8]
gains dir: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then the RXPROF 14/15/16 lines of g/L.txt appended to g/preset_*.txt (the LEADBACK README step 1).
Plants (all ONE zone): ok3z1 = ownerkiln3 (variant 5, L_oz), ok2z1 = ownerkiln2 (variant 4, L_oz), large1z = the onezone study's large kiln (reh v0 44000), s6h1z = size_6h_3z as one zone, s90z1 = size_90min_3z as one zone.
j7: none = no safety thermocouple; ind = independent (RX_J7SRC, RX_J7_SHADOW); same = the Pico borrows the zone reading (RX_J7_SAME, 'following').
Noise = RX_NOISE_C p-p, seed RX_SEED; step = KILN_TCNOISE_LEVEL constant heater step H from 940 C. pwr = RX_PWR_X (aged element from the start). ct 0 = no current sensor (RX_NOCT)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
SET, W = opt('--set', 'healthy'), int(opt('--workers', 6))
PLS = opt('--plants', 'ok3z1,ok2z1,large1z,oz22,oz2_44,s6h1z,s90z1').split(','); CONES = opt('--cones', '04,6,10').split(',')
PWRS = opt('--pwrs', '1.0,0.9,0.85,0.8,0.7').split(','); CTS = [int(c) for c in opt('--ct', '1,0').split(',')]; J7S = opt('--j7', 'none').split(',')
NOISES = opt('--noises', '0,3').split(','); STEPS = opt('--steps', '0,5,8,15').split(','); SEEDS = opt('--seeds', '1').split(','); UNS = opt('--uneven', '0').split(','); NOISE_STEPS = '--noise-steps' in sys.argv; FSTEPS = opt('--fsteps', '0').split(',')
FLS = opt('--faults', 'dead,weak25,pulled,detached,frozen,slide3,slide0.3,nstuck,k4').split(','); ATS = opt('--ats', '600,900,hold').split(',')
TRD = os.path.abspath(opt('--trace-dir', '')) if opt('--trace-dir', '') else ''; ONLY = opt('--only', '')
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_ONEZONE='1')
OZ = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'onezone')
PL = {'ok3z1': (dict(OK, RX_VARIANT='5'), 'L_oz.txt'), 'ok2z1': (dict(OK, RX_VARIANT='4'), 'L_oz.txt'),
      'large1z': (dict(RX_ONEZONE='1', RX_MAX_H='60'), os.path.join(OZ, 'reh_v0_c44000.txt')), 'oz22': (dict(RX_ONEZONE='1', RX_MAX_H='60'), os.path.join(OZ, 'reh_v0_c22000.txt')),
      'oz2_44': (dict(RX_ONEZONE='1', RX_MAX_H='60'), os.path.join(OZ, 'reh_v2_c44000.txt')),
      's6h1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt'), 's90z1': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', RX_ONEZONE='1'), 'preset_small.txt')}
J7E = {'none': {}, 'ind': dict(RX_J7SRC='1', RX_J7_SHADOW='1', RX_J7_BIAS='0.4'), 'same': dict(RX_J7SRC='1', RX_J7_SHADOW='1', RX_J7_BIAS='0.4', RX_J7_SAME='1')}
def J(**k): return k
def jobs():
    for pl in PLS:
        for cone in CONES:
            for ct in CTS:
                for j7 in J7S:
                    if SET == 'healthy':
                        for pw in PWRS:
                            for n in NOISES:
                                for st in STEPS:
                                    if n != '0' and st != '0' and not NOISE_STEPS: continue
                                    for un in (UNS if st != '0' else UNS[:1]):
                                        for sd in (SEEDS if (n != '0' or st != '0') else SEEDS[:1]): yield J(plant=pl, cone=cone, pwr=pw, ct=ct, j7=j7, noise=n, step=st, seed=sd, fault='', at='', un=un)
                    elif SET == 'fault':
                        for fl in FLS:
                            for at in ATS:
                                for pw in PWRS[:1]:
                                    for st in FSTEPS:
                                        for un in (UNS if st != '0' else UNS[:1]): yield J(plant=pl, cone=cone, pwr=pw, ct=ct, j7=j7, noise='0', step=st, seed=SEEDS[0], fault=fl, at=at, un=un)
def keyof(j): return '_'.join(str(j[k]) for k in ('plant', 'cone', 'pwr', 'ct', 'j7', 'noise', 'step', 'seed', 'fault', 'at')) + ('_u' + j['un'] if j.get('un', '0') != '0' else '')
def run(j):
    env, fm = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k in ('RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_STEP_C', 'RX_SLIDE_CPM', 'RX_WEAK_FRAC', 'RX_WEAK_ZONE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_NOISE_C', 'KILN_TCNOISE_LEVEL', 'KILN_TCNOISE_UNEVEN', 'RX_J7SRC', 'RX_J7_SAME', 'RX_J7_SHADOW'): e.pop(k)
    e.update(env); e.update(J7E[j['j7']]); e['RX_FILE'] = fm if os.path.isabs(fm) else os.path.join(G, fm)
    e['RX_SEED'] = str(1000 + int(j['seed']) * 7919)
    if j['pwr'] != '1.0': e['RX_PWR_X'] = j['pwr']
    if not j['ct']: e['RX_NOCT'] = '1'
    if j['noise'] != '0': e['RX_NOISE_C'] = j['noise']
    e.pop('KILN_TCNOISE_UNEVEN', None)
    if j.get('un', '0') != '0': e['KILN_TCNOISE_UNEVEN'] = j['un']
    if j['step'] != '0': e['KILN_TCNOISE_LEVEL'] = '0,%s,%s,1,940,%d' % (j['step'], j['step'], 70 + int(j['seed']))
    if j['fault']:
        fl = j['fault']; e['RX_FAULT_ZONE'] = '0'
        if j['at'] == 'hold': e['RX_FAULT_HOLD'] = '1'
        else: e['RX_FAULT_AT'] = j['at']
        if fl == 'weak25': e['RX_FAULT'] = 'weak'; e['RX_FAULT_FRAC'] = '0.25'
        elif fl.startswith('slide'): e['RX_FAULT'] = 'slide'; e['RX_SLIDE_CPM'] = fl[5:]
        else: e['RX_FAULT'] = fl
    key = keyof(j)
    if TRD: os.makedirs(TRD, exist_ok=True); e['RX_TRACE'] = os.path.join(TRD, key + '.csv')
    cwd = tempfile.mkdtemp(prefix='oz1_'); r = dict(j); r['key'] = key
    try:
        t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
        m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
        fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_s'] = m.group(1) if m else ''; r['end_h'] = m.group(2) if m else ''
        fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
        tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
        if re.search(r"START REFUSED", t): r['state'] = 'REFUSED'
        elif fs: r['state'] = 'SHORT'
        elif flt == 1: r['state'] = 'FAULT'
        elif fin == 1: r['state'] = 'DONE'
        elif m: r['state'] = 'UNFIN'
        else: r['state'] = 'NORESULT'
        if fs: r['detail'] = (fs.group(1) or 'g1 safety tc')[:60]
        if tr:
            r['trip_s'] = tr.group(1); r['detail'] = tr.group(4); r['trip'] = tr.group(0)[:300]
            nodes = re.search(r"true sensor node ([-\d.]+)", tr.group(0))
            if nodes: r['trueC'] = nodes.group(1)
        rr = re.search(r"RESULT .*? cone_bot_mid_top ([-+\d.na]+) ([-+\d.na]+) ([-+\d.na]+) peakS (\d+) (\d+) (\d+)", t)
        if rr: r['cone_bmt'] = '/'.join(rr.group(i) for i in (1, 2, 3)); r['peakS'] = '/'.join(rr.group(i) for i in (4, 5, 6)); r['cone_err'] = rr.group(1)
        r['inj'] = 1 if re.search(r'^FAULT injected at', t, re.M) else 0
    except Exception as ex: r['state'] = 'ERR'; r['detail'] = str(ex)[:60]
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return r
COLS = ['key', 'un', 'plant', 'cone', 'pwr', 'ct', 'j7', 'noise', 'step', 'seed', 'fault', 'at', 'state', 'detail', 'trip_s', 'trueC', 'end_s', 'end_h', 'cone_bmt', 'cone_err', 'peakS', 'inj', 'trip']
KEYS = set(l.strip() for l in open(opt('--keys', '')) if l.strip()) if opt('--keys', '') else None   # only these row keys (a file, one key per line)
js = [j for j in jobs() if ONLY in keyof(j) and (KEYS is None or keyof(j) in KEYS)]
done = set(r['key'] for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
js = [j for j in js if keyof(j) not in done]; print('rows', len(js), 'to run,', len(done), 'done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
