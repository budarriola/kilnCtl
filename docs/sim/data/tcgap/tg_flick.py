#!/usr/bin/env python3
"""TCGAP-BF flicker matrix (docs/sim/TCGAP_STUDY.md section 6): one-zone kilns whose thermocouple contact opens for DUR s every PERIOD s, with and without a dead element, and a detached / frozen / pulled thermocouple.
usage: tg_flick.py <gains dir> <out.csv> <name=exe> [<name=exe> ...] [--set flick|single] [--plants a,b] [--cones 6,04] [--workers 6]
Plants as in tg_run.py (large_1z_sep: own safety thermocouple, large_1z_same: the zone reads the safety board's, ok3_1z_*: ownerkiln3 as one zone). Dead element = RX_ALSO=dead at the injection (RX_FAULT_AT: 0 start, 300 C, 700 C, plan peak - 100 C)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
G, out = os.path.abspath(sys.argv[1]), sys.argv[2]
EXES = [a.split('=', 1) for a in sys.argv[3:] if '=' in a and not a.startswith('--')]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 6)); SET = opt('--set', 'flick'); CONES = opt('--cones', '6').split(',')
CONE = {'04': 14, '6': 15, '10': 16}; PEAK = {'04': 1056.8, '6': 1212.8, '10': 1276.2}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {
 'large_1z_sep': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1', RX_PWR_X='2'), 'preset_large.txt'),
 'large_1z_same': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1', RX_J7_SAME='1', RX_PWR_X='2'), 'preset_large.txt'),
 'ok3_1z_sep': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1', RX_PWR_X='2'), 'L.txt'),
 'ok3_1z_same': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1', RX_J7_SAME='1', RX_PWR_X='2'), 'L.txt'),
 'small_1z_sep': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', RX_ONEZONE='1', RX_PWR_X='2'), 'preset_small.txt'),
}
PLS = opt('--plants', 'large_1z_sep,large_1z_same,ok3_1z_sep').split(',')
AT = {'start': '0', 'c300': '300', 'c700': '700', 'last100': None}
def jobs():
    for pl in PLS:
        for cone in CONES:
            if SET == 'flick':
                for dur in (15, 60, 95):
                    for per in (200, 600, 900):
                        for when in ('none', 'start', 'c300', 'c700', 'last100'):
                            yield dict(plant=pl, cone=cone, kind='flick', dur=dur, per=per, when=when, dead=0 if when == 'none' else 1)
                        yield dict(plant=pl, cone=cone, kind='flick', dur=dur, per=per, when='c700', dead=0)   # healthy flicker started on the ramp
                        yield dict(plant=pl, cone=cone, kind='flick', dur=dur, per=per, when='last100', dead=0)
            else:
                for k in ('detached', 'frozen', 'pulled'):
                    for when in ('start', 'c300', 'c700', 'last100'): yield dict(plant=pl, cone=cone, kind=k, dur=0, per=0, when=when, dead=0)
                for when in ('start', 'c300', 'c700', 'last100'): yield dict(plant=pl, cone=cone, kind='dead', dur=0, per=0, when=when, dead=1)
def keyof(j): return '_'.join(str(j[k]) for k in ('plant', 'cone', 'kind', 'dur', 'per', 'when', 'dead'))
def run(a):
    name, exe, j = a
    env, fm = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_OPEN') or k.startswith('RX_PAUSE') or k in ('RX_ALSO', 'RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_J7_SAME'): e.pop(k)
    e.update(env); e['RX_FILE'] = os.path.join(G, fm); e['RX_FAULT_ZONE'] = '0'
    if j['when'] != 'none': e['RX_FAULT_AT'] = AT[j['when']] if AT[j['when']] is not None else str(PEAK[j['cone']] - 100)
    if j['when'] == 'none': pass
    elif j['kind'] == 'flick': e.update(RX_FAULT='open', RX_FAULT_DUR=str(j['dur']), RX_OPEN_PERIOD_S=str(j['per']))
    elif j['kind'] == 'dead': e.update(RX_FAULT='dead')
    else: e['RX_FAULT'] = j['kind']
    if j['dead'] and j['kind'] == 'flick': e['RX_ALSO'] = 'dead'
    cwd = tempfile.mkdtemp(prefix='tf_')
    try: p = subprocess.run([os.path.abspath(exe)], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(j); r['exe'] = name; r['key'] = keyof(j)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    r['state'] = 'FINSHORT' if fs else 'FAULT' if flt == 1 else 'FINISHED' if fin == 1 else 'UNFINISHED' if m else 'NORESULT'
    mi = re.search(r'^FAULT injected at (\d+) s', t, re.M); r['inj_t'] = mi.group(1) if mi else ''
    mp = re.search(r'^TRIP .*? t=(\d+) s .*? zone (-?\d+) (guard \d+ \([^)]*\)|Pico S\d+)', t, re.M)
    r['trip'] = ('%s' % mp.group(3)) if mp else ''
    r['trip_dt'] = str(int(mp.group(1)) - int(mi.group(1))) if (mp and mi) else ''
    if fs and not mp: r['trip'] = 'finshort'
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3)) if rr else ''
    r['peak'] = '/'.join(rr.group(i) for i in (4, 5, 6)) if rr else ''
    return r
COLS = ['key', 'exe', 'plant', 'cone', 'kind', 'dur', 'per', 'when', 'dead', 'state', 'trip', 'trip_dt', 'end_h', 'cones', 'peak', 'inj_t']
js = list(jobs()); tasks = [(n, x, j) for j in js for n, x in EXES]
done = set((r['key'], r['exe']) for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
tasks = [t for t in tasks if (keyof(t[2]), t[0]) not in done]; print('rows', len(tasks), 'to run,', len(done), 'done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, tasks): w.writerow(r); f.flush()
print('done')
