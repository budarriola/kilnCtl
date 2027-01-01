#!/usr/bin/env python3
"""HOTSTART-MODEL matrix runner (docs/sim/HOTSTART_STUDY.md section 11): one sim_realexec firing per row, real executor, host simulation only.
usage: hsm_run.py <exe> <gains dir g> <out.csv> <workers> <set> <mode> [KEY=VAL ...]
mode (only the scratch study build of 2026-12-31 read it; the shipped code has no switch, so use 0): HSM_MODE of that build (0 base, 1 a, 2 b, 3 c); "p" before it (p0, p1, ..) = second firing (HSM_PRIME: the remembered zone set already equals the zone set, as after an earlier firing in the same power-up).
sets: hot (hot starts x plants x model scales x cones), cold, fault (real faults after a hot start), sel (keys from file HSM_KEYS).
Row key: plant|conf|model|scale|cone|start|fault ; conf = j (the safety thermocouple reads the zone's) or s (separate), three-zone plants have s only.
Resumable: rows already in out.csv are skipped. Gains: <g>/preset_<small|large|tube>[_m].txt (_m = stored model k 1973 C/duty, plant's tau, dead 180 s), L*.txt = ownerkiln3 files."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out, W, SET, MODE = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], int(sys.argv[4]), sys.argv[5], sys.argv[6]
XENV = dict(a.split('=', 1) for a in sys.argv[7:])
PRIME = MODE.startswith('p'); HM = MODE.lstrip('p')
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
# name: (env, gains with model, gains without model)
PL = {
 'ok3_1z': (dict(OWN, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt', 'Ln_oz.txt'), 'ok3_3z': (dict(OWN, RX_VARIANT='5'), 'L.txt', 'Ln.txt'),
 'ok2_1z': (dict(OWN, RX_VARIANT='4', RX_ONEZONE='1'), 'L_oz.txt', 'Ln_oz.txt'), 'ok2_3z': (dict(OWN, RX_VARIANT='4'), 'L.txt', 'Ln.txt'),
 'small_1z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', RX_ONEZONE='1'), 'preset_small_m.txt', 'preset_small.txt'),
 'small_3z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small_m.txt', 'preset_small.txt'),
 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large_m.txt', 'preset_large.txt'),
 'large_3z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large_m.txt', 'preset_large.txt'),
 'nom_1z': (dict(RX_PRESET='size_3h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_tube_m.txt', 'preset_tube.txt'),
 'nom_3z': (dict(RX_PRESET='size_3h_3z', RX_MAX_H='40'), 'preset_tube_m.txt', 'preset_tube.txt')}
PROF = {'04': 14, '6': 15, '10': 16}
rows = []
def add(pl, conf, model, scale, cone, start, fault=''): rows.append((pl, conf, model, scale, cone, start, fault))
def confs(pl): return ('s', 'j') if pl.endswith('_1z') else ('s',)
if SET in ('hot', 'cold', 'hotc6', 'hotc6s'):
    starts = {'hot': ['400', '600', '800', '900', '1000'], 'hotc6': ['400', '600', '800', '900', '1000'], 'hotc6s': ['600', '1000'], 'cold': ['cold']}[SET]
    only = os.environ.get('HSM_PLANTS'); sc = os.environ.get('HSM_SCALES', '0.8,1.0,1.2').split(',')
    for pl in PL:
        if only and pl not in only.split(','): continue
        for cf in confs(pl):
            for cone in (['6'] if SET.startswith('hotc6') else ['04', '6', '10']):
                for st in starts:
                    for s in sc: add(pl, cf, 1, s, cone, st)
elif SET == 'fault':
    # real faults after a hot start: injected 120 s and 900 s after the start; dead and weld also when the kiln passes 1000 C (RX_FAULT_AT) from a 600 C start
    for pl in ('small_1z', 'ok3_1z', 'large_1z', 'nom_1z', 'ok3_3z', 'small_3z'):
        for cf in confs(pl):
            for st in ('600', '1000'):
                for fl in ('dead', 'weld', 'pulled', 'frozen', 'step15', 'step40'):
                    for w in ('+120', '+900'): add(pl, cf, 1, '1.0', '6', st, fl + w)
                if st == '600':
                    for fl in ('dead', 'weld'): add(pl, cf, 1, '1.0', '6', st, fl + '@1000')
elif SET == 'sel':
    for ln in open(os.environ['HSM_KEYS']):
        k = ln.strip().split('|')
        if len(k) >= 6: add(k[0], k[1], int(k[2][1:]), k[3], k[4], k[5], k[6] if len(k) > 6 else '')
def key(r): return '|'.join([r[0], r[1], 'm%d' % r[2], r[3], r[4], r[5], r[6]])
def run(r):
    pl, cf, model, scale, cone, start, fault = r
    env0, fm, fn = PL[pl]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(PROF[cone]), RX_SEED='1')
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_PAUSE') or k in ('RX_NOCT', 'RX_J7_SAME', 'RX_PWR_X', 'RX_START_C', 'HSM_PRIME', 'HSM_MODE'): e.pop(k)
    e.update(env0); e['RX_FILE'] = os.path.join(G, fm if model else fn); e.update(XENV)
    e['HSM_MODE'] = HM
    if PRIME: e['HSM_PRIME'] = '1'
    if start != 'cold': e['RX_START_C'] = start
    if scale != '1.0': e['RX_PWR_X'] = '%.5f' % (1.0 / float(scale))   # the model says scale x the true power
    if cf == 'j': e['RX_J7_SAME'] = '1'
    if fault:
        nm, _, w = fault.partition('+'); at = ''
        if '@' in nm: nm, at = nm.split('@')
        if nm.startswith('step'): e['RX_FAULT'] = 'tcstep'; e['RX_STEP_C'] = '-' + nm[4:]
        else: e['RX_FAULT'] = nm
        e['RX_FAULT_ZONE'] = '0' if pl.endswith('_1z') else '1'
        if at: e['RX_FAULT_AT'] = at
        else: e['RX_FAULT_T'] = w
    cwd = tempfile.mkdtemp(prefix='hsm_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    if 'START REFUSED' in t: st = 'REFUSED'
    elif fs: st = 'FINSHORT'
    elif flt == 1: st = 'FAULT'
    elif fin == 1: st = 'FINISHED'
    elif m: st = 'UNFINISHED'
    else: st = 'NORESULT'
    det = (tr.group(4) + ' t=' + tr.group(1)) if tr and st == 'FAULT' else ''
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
    inj = re.search(r"fault injected[^\n]*? t=?(\d+)|injected at (\d+)", t)
    return dict(key=key(r), state=st, detail=det, end_s=m.group(1) if m else '', end_h=m.group(2) if m else '', cones='/'.join(rr.groups()) if rr else '')
done = set()
if os.path.exists(out): done = set(x['key'] for x in csv.DictReader(open(out)))
todo = [r for r in rows if key(r) not in done]
print('rows', len(rows), 'todo', len(todo), flush=True)
new = not os.path.exists(out)
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as fh:
    w = csv.DictWriter(fh, ['key', 'state', 'detail', 'end_s', 'end_h', 'cones'])
    if new: w.writeheader()
    for res in ex.map(run, todo): w.writerow(res); fh.flush()
print('done', len(todo))
