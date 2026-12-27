#!/usr/bin/env python3
"""C10G4 matrix runner (docs/sim/C10G4_STUDY.md): one sim_realexec firing per row (the real profile executor and guards, host simulation, no kiln).
usage: c10g4_run.py <exe> <gains dir> <out.csv> --set repro|width|faults [--workers 4] [--env K=V ...] [--trace-dir DIR]
gains dir: made by `G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py`, then the cone 04/6/10 lines RXPROF 14/15/16 of L.txt appended to preset_*.txt.
The candidate switches (C10G4_MODE=1|2, C10G4_FALL=<C per 10 min>) exist only in a build with docs/sim/data/c10g4/c10g4_proto.patch.txt applied; an unpatched build ignores them."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
FLT = opt('--faults', 'dead,weld,k4,pulled,detached,slide,frozen,nstuck').split(','); PLS = opt('--plants', 'ok2,ok3,ok3_1z,large_1z').split(','); CONES = opt('--cones', '6').split(',')
W = int(opt('--workers', 4)); SET = opt('--set', 'width'); TRD = opt('--trace-dir', '')
EXTRA = {}
for i, a in enumerate(sys.argv):
    if a == '--env': k, v = sys.argv[i + 1].split('=', 1); EXTRA[k] = v
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {  # name: (env, gains file with model, gains file without model or None)
 'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt', 'Ln.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt', 'Ln.txt'),
 'ok3_1z': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt', 'Ln_oz.txt'), 'ok2_1z': (dict(OK, RX_VARIANT='4', RX_ONEZONE='1'), 'L_oz.txt', 'Ln_oz.txt'),
 'large_3z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt', None), 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_ONEZONE='1', RX_MAX_H='40'), 'preset_large.txt', None),
 'small_3z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt', None)}
def jobs():
    if SET == 'repro':  # the question's rows: cone 10, gains L, nominal / low / high, seeds 0..2, ownerkiln3 (and ownerkiln2 for the comparison)
        for v, pl in (('5', 'ok3'), ('4', 'ok2')):
            for br in ('nom', 'low', 'high'):
                for seed in (0, 1, 2):
                    yield dict(plant=pl, cone='10', pwr='1.0', ct=1, model=1, fault='', seed=seed, br=br)
    elif SET == 'width':
        for pl, (env, fm, fn) in PL.items():
            if pl in ('ok2_1z',): continue
            if opt('--wplants', '') and pl not in opt('--wplants', '').split(','): continue
            for cone in ('04', '6', '10'):
                for pwr in ('1.0', '0.9', '0.8', '0.7'):
                    for ct in (1, 0):
                        for model in ((1, 0) if fn else (1,)):
                            yield dict(plant=pl, cone=cone, pwr=pwr, ct=ct, model=model, fault='', seed=0, br='nom')
    elif SET == 'faults':  # injected faults (the g4climb / g4follow / pauseg4 kinds), at 600 C and at the start of the peak hold
        for pl in PLS:
            for cone in CONES:
                for ct in (1, 0):
                    for fl in FLT:
                        for when in ('600', 'hold'):
                            yield dict(plant=pl, cone=cone, pwr='1.0', ct=ct, model=1, fault=fl + ':' + when, seed=0, br='nom')
def run(j):
    env, fm, fn = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]), RX_SEED=str(0x1234567 + j['seed'] * 7919) if j['seed'] else '')
    for k in ('RX_NOCT', 'RX_FAULT', 'RX_FAULT_AT', 'RX_FAULT_HOLD', 'RX_FAULT_ZONE', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'C10G4_DBG'): e.pop(k, None)
    if j['seed']: e['RX_SEED'] = str(0x1234567 + j['seed'] * 7919)
    e.update(env); e['KILN_OWNERKILN_BRACKET'] = j['br'] if 'KILN_OWNERKILN_BRACKET' in env else e.get('KILN_OWNERKILN_BRACKET', '')
    if not e['KILN_OWNERKILN_BRACKET']: del e['KILN_OWNERKILN_BRACKET']
    e['RX_FILE'] = os.path.join(G, fm if j['model'] else fn)
    if j['pwr'] != '1.0': e['RX_PWR_X'] = j['pwr']
    if not j['ct']: e['RX_NOCT'] = '1'
    if j['fault']:
        fl, when = j['fault'].split(':')
        e['RX_FAULT'] = fl; e['RX_FAULT_ZONE'] = '0' if 'RX_ONEZONE' in env else '1'
        if when == 'hold': e['RX_FAULT_HOLD'] = '1'
        else: e['RX_FAULT_AT'] = when
    e.update(EXTRA)
    key = '_'.join(str(j[k]) for k in ('plant', 'cone', 'pwr', 'ct', 'model', 'seed', 'br')) + ('_' + j['fault'].replace(':', '') if j['fault'] else '')
    if TRD: e['RX_TRACE'] = os.path.join(TRD, key + '.csv')
    cwd = tempfile.mkdtemp(prefix='c10g4_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(j); r['key'] = key
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    ref = re.search(r"START REFUSED: (.*)", t)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    if ref: r['state'] = 'REFUSED'
    elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1) or 'guard 1 safety thermocouple end'; r['zone'] = fs.group(2) or ''
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    if tr and r['state'] == 'FAULT': r['detail'] = tr.group(4); r['zone'] = tr.group(3); r['trip_h'] = tr.group(2)
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    if rr: r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3)); r['peak'] = '/'.join(rr.group(i) for i in (4, 5, 6))
    return r
js = list(jobs()); print('rows', len(js), flush=True)
COLS = ['key', 'plant', 'cone', 'pwr', 'ct', 'model', 'seed', 'br', 'fault', 'state', 'detail', 'zone', 'trip_h', 'end_h', 'cones', 'peak']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
