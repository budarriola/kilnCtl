#!/usr/bin/env python3
"""LEADBACK matrix runner (docs/sim/LEADBACK_STUDY.md): one sim_realexec firing per row (real executor and guards, host simulation, no kiln).
usage: lb_run.py <exe> <gains dir> <out.csv> --set repro|width|nosensor|fault [--workers 4] [--env K=V ...] [--cones 04,6,10] [--plants a,b] [--tag X] [--trace-dir D]
gains dir: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then the RXPROF 14/15/16 lines of g/L.txt appended to g/preset_*.txt (see README in this folder).
LB_MODE (bits 1 ratchet, 2 slow fall LB_RATE C/min, 4 no cooling of a lead, 8 floor target-LB_FLOOR) exists only in a build with leadback_proto.patch.txt applied."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 4)); SET = opt('--set', 'width'); TRD = os.path.abspath(opt('--trace-dir', '')) if opt('--trace-dir', '') else ''; TAG = opt('--tag', '')
CONES = opt('--cones', '04,6,10').split(','); PLS = opt('--plants', '').split(',') if opt('--plants', '') else None
SLIPS = [float(x) for x in opt('--slips', '0,5,8,10,12').split(',')]; PWRS = opt('--pwrs', '1.0,0.9,0.8').split(','); SEEDS = [int(x) for x in opt('--seeds', '0').split(',')]
FLT = opt('--faults', 'dead,weld,pulled,detached,slide03,slide005,slide01,frozen').split(',')   # slide02 is also known (the slide1000 set)
SZ = [int(x) for x in opt('--slipzone', '2').split(',')]   # Round 2: zone(s) that carry the slip (0 bottom, 1 middle, 2 top)
CHG = set(l.strip() for f in opt('--changed', '').split(',') if f for l in open(f))   # Round 2: only rows whose seed-0 key is in these key files
EXTRA = {}
for i, a in enumerate(sys.argv):
    if a == '--env': k, v = sys.argv[i + 1].split('=', 1); EXTRA[k] = v
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {  # name: (env, gains file with CT-on model)
 'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'),
 'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt'),
 'ok2_wt85': (dict(OK, RX_VARIANT='4', RX_WEAK_FRAC='0.85', RX_WEAK_ZONE='2'), 'L.txt'),   # weak top (WEAKTOP_STUDY: top element at 85 % power)
 'large_wt85': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_WEAK_FRAC='0.85', RX_WEAK_ZONE='2'), 'preset_large.txt'),
 'ok2_wb85': (dict(OK, RX_VARIANT='4', RX_WEAK_FRAC='0.85', RX_WEAK_ZONE='0'), 'L.txt'),
 'ok3_1z': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt'),
 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt')}   # PAUSELIM: a large kiln as one zone, one thermocouple
def jobs():
    pls = PLS or ['ok2', 'ok3', 'large', 'small', 'ok2_wt85', 'large_wt85']
    if SET == 'repro':
        for pl in pls:
            for cone in CONES:
                for sl in SLIPS: yield dict(plant=pl, cone=cone, pwr='1.0', ct=1, slip=sl, fault='', seed=0, zone=2)
    elif SET == 'width':
        for pl in pls:
            for cone in CONES:
                for pwr in PWRS:
                    for sl in SLIPS:
                        for sd in SEEDS:
                            for zn in (SZ if sl else [2]): yield dict(plant=pl, cone=cone, pwr=pwr, ct=1, slip=sl, fault='', seed=sd, zone=zn)
    elif SET == 'nosensor':
        for pl in pls:
            for cone in CONES:
                for pwr in PWRS:
                    for sl in SLIPS: yield dict(plant=pl, cone=cone, pwr=pwr, ct=0, slip=sl, fault='', seed=0, zone=2)
    elif SET == 'slide1000':  # LEADBACK round 3 review: a thermocouple that slides from 1000 C, BEFORE any verdict (it can cause the verdict); zone 0/1/2 x rates x plants x cones x power
        for pl in pls:
            for cone in CONES:
                for pwr in PWRS:
                    for fl in FLT:
                        for zn in SZ: yield dict(plant=pl, cone=cone, pwr=pwr, ct=1, slip=0, fault=fl + ':1000', seed=0, zone=zn)
    elif SET == 'step':  # a step of 35 C low (RX_STEP_C) on one zone, 60 C under the peak of the cone
        AT = {'04': '1000', '6': '1150', '10': '1220'}
        for pl in pls:
            for cone in CONES:
                for pwr in PWRS:
                    for zn in SZ: yield dict(plant=pl, cone=cone, pwr=pwr, ct=1, slip=0, fault='step35:' + AT[cone], seed=0, zone=zn)
    elif SET == 'faultpl':  # PAUSELIM: one injection per fault and current-sensor setting (the injection temperature and the pause come from --env)
        for pl in pls:
            for cone in CONES:
                for ct in (1, 0):
                    for fl in FLT: yield dict(plant=pl, cone=cone, pwr='1.0', ct=ct, slip=0, fault=fl + ':600', seed=0, zone=2 if not pl.endswith('_1z') else 0)
    elif SET == 'fault':  # real faults at 600 C and at the start of the peak hold
        for pl in pls:
            for cone in CONES:
                for ct in (1, 0):
                    for fl in FLT:
                        for when in ('600', 'hold'):
                            yield dict(plant=pl, cone=cone, pwr='1.0', ct=ct, slip=0, fault=fl + ':' + when, seed=0, zone=2 if 'ok3_1z' != pl else 0)
def run(j):
    env, fm = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k in ('RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_STEP_C', 'RX_SLIDE_CPM', 'RX_WEAK_FRAC', 'RX_WEAK_ZONE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET'): e.pop(k)
    e.update(env); e['RX_FILE'] = os.path.join(G, fm)
    if j['seed']: e['RX_SEED'] = str(0x1234567 + j['seed'] * 7919)
    if j['pwr'] != '1.0': e['RX_PWR_X'] = j['pwr']
    if not j['ct']: e['RX_NOCT'] = '1'
    if j['slip']: e.update(RX_FAULT='tcstep', RX_FAULT_T='0', RX_STEP_C=str(-j['slip']), RX_FAULT_ZONE=str(j['zone']))  # a constant offset from the first second
    if j['fault']:
        fl, when = j['fault'].split(':'); e['RX_FAULT_ZONE'] = str(j['zone'])
        if fl.startswith('slide'): e['RX_SLIDE_CPM'] = {'slide03': '0.3', 'slide1': '1.0', 'slide02': '0.2', 'slide005': '0.05', 'slide01': '0.1'}[fl]; fl = 'slide'
        if fl == 'step35': e['RX_STEP_C'] = '-35'; fl = 'tcstep'
        e['RX_FAULT'] = fl
        if when == 'hold': e['RX_FAULT_HOLD'] = '1'
        else: e['RX_FAULT_AT'] = when
    e.update(EXTRA)
    key = keyof(j)
    if TRD: os.makedirs(TRD, exist_ok=True); e['RX_TRACE'] = os.path.join(TRD, TAG + key + '.csv')
    cwd = tempfile.mkdtemp(prefix='lb_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    if os.environ.get('LB_SAVE_OUT'): open(os.path.join(os.environ['LB_SAVE_OUT'], TAG + key + '.out'), 'w').write(t)   # Round 2: keep the raw stdout of a row (diagnostic lines)
    r = dict(j); r['key'] = key
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    ref = re.search(r"START REFUSED: (.*)", t)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    if ref: r['state'] = 'REFUSED'
    elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1) or 'guard 1 safety thermocouple end'
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    if tr and r['state'] == 'FAULT': r['detail'] = tr.group(4); r['trip_h'] = tr.group(2); r['trip_zone'] = tr.group(3)
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    if rr: r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3)); r['peak'] = '/'.join(rr.group(i) for i in (4, 5, 6))
    r['inj'] = 1 if re.search(r'^FAULT injected at', t, re.M) else 0   # Round 2: was the fault really injected (a run that ends first never gets it)
    ons = re.findall(r"^HWSTAT zone \d ons (\d+)", t, re.M); r['ons'] = sum(int(x) for x in ons) if ons else ''
    ls = re.search(r"^LEADSW flips bot/mid/top (\d+) (\d+) (\d+)", t, re.M); r['flips'] = sum(int(x) for x in ls.groups()) if ls else ''
    return r
js = list(jobs())
COLS = ['key', 'plant', 'cone', 'pwr', 'ct', 'slip', 'zone', 'seed', 'fault', 'state', 'detail', 'trip_h', 'trip_zone', 'end_h', 'cones', 'peak', 'ons', 'flips', 'inj']
def keyof(j): return '_'.join(str(j[k]) for k in ('plant', 'cone', 'pwr', 'ct', 'slip', 'seed')) + ('_' + j['fault'].replace(':', '') if j['fault'] else '') + ('_z%d' % j['zone'] if (j['slip'] or j['fault'].startswith(('slide', 'step35'))) and j['zone'] != 2 else '')
done = set(r['key'] for r in csv.DictReader(open(out))) if os.path.exists(out) else set()   # resume: rows already in the file are kept (a killed run continues)
if CHG: js = [j for j in js if keyof(dict(j, seed=0)) in CHG]
js = [j for j in js if keyof(j) not in done]; print('rows', len(js), 'to run,', len(done), 'already done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
