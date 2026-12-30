#!/usr/bin/env python3
"""G1NOISE sweep runner (docs/sim/G1NOISE_STUDY.md): one sim_realexec firing per row, host simulation only, no kiln.
usage: g1n_run.py <exe> <gains dir> <out.csv> --set healthy|fault [--workers 6] [--seeds 1,2,3] [--plants ok3,ok2,s6h,s90,l1z,ok3z1] [--cones 04,6] [--ct 0,1]
        [--noises 0,1,2,3,5] [--steps 5,8] [--faults dead,weak25,pulled,detached,frozen,slide3] [--ats 700] [--fnoise 0:0,2:0,0:8]
exe: a plain sim_realexec. gains dir: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then the RXPROF 14/15/16 lines of L.txt appended to preset_*.txt.
Plants: oz22 / oz44 / oz2_44 = the onezone plants (reh v0 22000, v0 44000 = the large one, v2 44000; J7 shadow; G3NOISE group onez); ok1 = the G3NOISE ownerkiln nominal (variant 3, cone 6 only); ok3 / ok2 = ownerkiln3 / ownerkiln2 (nominal bracket, variants 5 / 4), s6h = size_6h_3z, s90 = size_90min_3z, l1z = size_6h_3z as ONE zone, ok3z1 = ownerkiln3 one zone (L_oz).
Noise = RX_NOISE_C (uniform p-p, every reading, seed RX_SEED). Step = KILN_TCNOISE_LEVEL='zone,H,H,1,940,seed' (a constant raw offset H while the zone's own relay is closed, from 940 C).
Cones 04 / 6 = profiles 14 / 15 (h10). Output columns: see COLS; `trip` is the TRIP line (window values), `trueC` the true sensor node of the tripping zone."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
SET, W = opt('--set', 'healthy'), int(opt('--workers', 6))
SEEDS = opt('--seeds', '1,2,3').split(',')
PLS = opt('--plants', 'ok3,ok2,s6h,s90,l1z').split(',')
CONES = opt('--cones', '04,6').split(',')
CTS = [int(c) for c in opt('--ct', '0,1').split(',')]
NOISES = [x for x in opt('--noises', '0,1,2,3,5').split(',') if x]
STEPS = [x for x in opt('--steps', '5,8').split(',') if x]
FLS = opt('--faults', 'dead,weak25,pulled,detached,frozen,slide3,slide0.3').split(',')
ATS = opt('--ats', '700').split(',')
FNOISE = opt('--fnoise', '0:0,2:0,0:8').split(',')   # noise p-p : step C, one seed (the first of --seeds)
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
OK1F = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ownerkiln', 'rows_r6', 'rxfile_fire_nom_ctoff.txt')
OZ = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'onezone')
J7 = dict(RX_J7SRC='1', RX_J7_SHADOW='1', RX_J7_BIAS='0.4', RX_ONEZONE='1', RX_MAX_H='60')   # the onezone1a / G3NOISE one-zone setup
PL = {'oz22': (dict(J7), os.path.join(OZ, 'reh_v0_c22000.txt'), 1), 'oz44': (dict(J7), os.path.join(OZ, 'reh_v0_c44000.txt'), 1), 'oz2_44': (dict(J7), os.path.join(OZ, 'reh_v2_c44000.txt'), 1),
      'ok1': (dict(OK, RX_VARIANT='3', RX_MAX_H='48'), OK1F, 3), 'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt', 3), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt', 3),
      's6h': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt', 3), 's90': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt', 3),
      'l1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt', 1),
      'ok3z1': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt', 1)}
def J(**k): return k
def jobs():
    for pl in PLS:
        for cone in (['6'] if pl == 'ok1' else CONES):
            for ct in CTS:
                if SET == 'healthy':
                    for n in NOISES:
                        for sd in (SEEDS if n != '0' else SEEDS[:1]): yield J(plant=pl, cone=cone, ct=ct, noise=n, step='0', seed=sd)
                    for st in STEPS:
                        for sd in SEEDS: yield J(plant=pl, cone=cone, ct=ct, noise='0', step=st, seed=sd)
                elif SET == 'fault':
                    for fl in FLS:
                        for at in ATS:
                            for ns in FNOISE:
                                n, st = ns.split(':')
                                yield J(plant=pl, cone=cone, ct=ct, noise=n, step=st, seed=SEEDS[0], fault=fl, at=at)
def run(j):
    env, fm, nz = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]), RX_FILE=os.path.join(G, fm))
    for k in ('RX_NOCT', 'RX_FAULT', 'RX_FAULT_AT', 'RX_FAULT_ZONE', 'RX_FAULT_T', 'RX_SEED', 'RX_NOISE_C', 'RX_SLIDE_CPM', 'RX_FAULT_FRAC', 'KILN_TCNOISE_LEVEL', 'RX_ONEZONE'): e.pop(k, None)
    e.update(env)
    if not j['ct']: e['RX_NOCT'] = '1'
    e['RX_SEED'] = str(1000 + int(j['seed']) * 7919)
    zone = 2 if nz == 3 else 0
    if j['noise'] != '0': e['RX_NOISE_C'] = j['noise']
    if j['step'] != '0': e['KILN_TCNOISE_LEVEL'] = '%d,%s,%s,1,940,%d' % (zone, j['step'], j['step'], 70 + int(j['seed']))
    if j.get('fault'):
        fl = j['fault']; e['RX_FAULT_ZONE'] = str(zone); e['RX_FAULT_AT'] = j['at']
        if fl == 'weak25': e['RX_FAULT'] = 'weak'; e['RX_FAULT_FRAC'] = '0.25'
        elif fl.startswith('slide'): e['RX_FAULT'] = 'slide'; e['RX_SLIDE_CPM'] = fl[5:]
        else: e['RX_FAULT'] = fl
    key = '_'.join(str(j.get(k, '')) for k in ('plant', 'cone', 'ct', 'noise', 'step', 'seed', 'fault', 'at'))
    cwd = tempfile.mkdtemp(prefix='g1n_'); r = dict(j); r['key'] = key
    try:
        t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
        m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
        fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''; r['end_s'] = m.group(1) if m else ''
        fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
        tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
        if re.search(r"START REFUSED", t): r['state'] = 'REFUSED'
        elif fs: r['state'] = 'SHORT'
        elif flt == 1: r['state'] = 'FAULT'
        elif fin == 1: r['state'] = 'DONE'
        elif m: r['state'] = 'UNFIN'
        else: r['state'] = 'NORESULT'
        if tr:
            r['trip_s'] = tr.group(1); r['tripzone'] = tr.group(3); r['detail'] = tr.group(4); r['trip'] = tr.group(0)[:260]
            nodes = re.search(r"true sensor node ([-\d.]+) ([-\d.]+) ([-\d.]+)", tr.group(0))
            if nodes and int(tr.group(3)) < 3: r['trueC'] = nodes.group(1 + int(tr.group(3)))
        if fs: r['fs'] = (fs.group(1) or 'g1 safety tc')
        rr = re.search(r"RESULT .*? cone_bot_mid_top ([-+\d.na]+) ([-+\d.na]+) ([-+\d.na]+) peakS (\d+) (\d+) (\d+)", t)
        if rr: r['cone_bmt'] = '/'.join(rr.group(i) for i in (1, 2, 3)); r['peakS'] = '/'.join(rr.group(i) for i in (4, 5, 6))
    except Exception as ex: r['state'] = 'ERR'; r['detail'] = str(ex)[:60]
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return r
COLS = ['key', 'plant', 'cone', 'ct', 'noise', 'step', 'seed', 'fault', 'at', 'state', 'detail', 'tripzone', 'trip_s', 'trueC', 'end_s', 'end_h', 'cone_bmt', 'peakS', 'fs', 'trip']
js = list(jobs()); print('rows', len(js), flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
