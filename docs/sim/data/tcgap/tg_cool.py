#!/usr/bin/env python3
"""TCGAP-BF (review 2) cooling and three-zone rows. Flicker matrix (docs/sim/TCGAP_STUDY.md section 6): one-zone kilns whose thermocouple contact opens for DUR s every PERIOD s, with and without a dead element, and a detached / frozen / pulled thermocouple.
usage: tg_flick.py <gains dir> <out.csv> <name=exe> [<name=exe> ...] [--set cool|cool3|tc3|tcf|tcn] [--plants a,b] [--cones 6,04] [--workers 6]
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
 'ok2_3z': (dict(OK, RX_VARIANT='4'), 'L.txt'),
 'ok3_3z': (dict(OK, RX_VARIANT='5'), 'L.txt'),
 'large_3z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_PWR_X='2'), 'preset_large.txt'),
 'small_1z_sep': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', RX_ONEZONE='1', RX_PWR_X='2'), 'preset_small.txt'),
}
PLS = opt('--plants', 'large_1z_sep,large_1z_same,ok3_1z_sep').split(',')
COOLT = {'ok3_3z': 74900} if '--cooltime' in sys.argv else {}   # --cooltime: ownerkiln3 three-zone rows start the flicker mid cool (baseline end 79139 s, hold 1200 s)
COOLP = {'c300': '21', 'c100': '22', 'nat': '23'}   # RXPROF lines appended to the gains files: cone 6 then a programmed cool 300 C/h to 700 C, 100 C/h, a natural cool (rate 3000 to 100 C); each peak hold is 0 s here, the flicker starts at the peak (RX_FAULT_HOLD)
def jobs():
    if SET == 'cool':   # healthy one-zone kilns, flicker (open DUR s every PER s) from the start of the cool; 'none' = no flicker
        for pl in PLS:
            for cool in COOLP:
                if cool == 'nat' and pl != PLS[0]: continue   # the natural cool takes 38 h of simulated time: first plant only
                yield dict(plant=pl, cone=cool, kind='none', dur=0, per=0, when='none', dead=0)
                for dur, per in (((25, 200), (60, 200), (60, 600), (95, 900)) if pl == PLS[0] else ((25, 200), (60, 600))): yield dict(plant=pl, cone=cool, kind='flick', dur=dur, per=per, when='peak', dead=0)
    elif SET == 'cool3':   # three-zone kilns: flicker on one zone during the programmed cool
        for pl in PLS:
            for cool in ('c300',):
                yield dict(plant=pl, cone=cool, kind='none', dur=0, per=0, when='none', dead=0, zone=0)
                for z in (0, 1, 2):
                    for dur, per in ((30, 200), (60, 600)): yield dict(plant=pl, cone=cool, kind='flick', dur=dur, per=per, when='peak', dead=0, zone=z)
    elif SET == 'tcf':   # a frozen / sliding / detached / pulled reading behind a flickering contact (RX_DROP_AT_INJ: the periodic open starts with the fault)
        for pl in PLS:
            for cone in CONES:
                for k in ('frozen', 'slide', 'detached', 'pulled'):
                    for when in ('c700', 'last100'):
                        for dur, per in ((25, 200), (60, 600), (80, 200)): yield dict(plant=pl, cone=cone, kind=k, dur=dur, per=per, when=when, dead=0, zone=0)
    elif SET == 'tcn':   # the same faults WITHOUT the flicker (the comparison rows of tcf)
        for pl in PLS:
            for cone in CONES:
                for k in ('frozen', 'slide', 'detached', 'pulled'):
                    for when in ('c700', 'last100'): yield dict(plant=pl, cone=cone, kind=k, dur=0, per=0, when=when, dead=0, zone=0)
    else:   # tc3: frozen / sliding / detached thermocouple on three zones, cone 04, at the plan peak minus 100 C
        for pl in PLS:
            yield dict(plant=pl, cone='04', kind='none', dur=0, per=0, when='none', dead=0, zone=0)
            for z in (0, 1, 2):
                for k in ('frozen', 'slide'): yield dict(plant=pl, cone='04', kind=k, dur=0, per=0, when='last100', dead=0, zone=z)
def keyof(j): return '_'.join(str(j[k]) for k in ('plant', 'cone', 'kind', 'dur', 'per', 'when', 'dead')) + '_z%d' % j.get('zone', 0)
def run(a):
    name, exe, j = a
    env, fm = PL[j['plant']]
    cool = j['cone'] in COOLP
    e = dict(os.environ, RX_QUIET='1', RX_PROF=COOLP[j['cone']] if cool else str(CONE[j['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_OPEN') or k.startswith('RX_DROP') or k.startswith('RX_PAUSE') or k in ('RX_ALSO', 'RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_J7_SAME'): e.pop(k)
    e.update(env); e['RX_FILE'] = os.path.join(G, fm); e['RX_FAULT_ZONE'] = str(j.get('zone', 0))
    if j['kind'] == 'none': pass
    elif cool and SET == 'cool3' and j['plant'] in COOLT: e['RX_FAULT_T'] = str(COOLT[j['plant']])   # a plant that cannot reach the peak (ownerkiln3 peaks at 1176 to 1184 C): the flicker starts at that second, mid cool, so that the cool and not the plateau is what is tested
    elif cool and SET == 'cool3': e['RX_FAULT_AT'] = str(PEAK['6'] - (62 if j['plant'].startswith('ok') else 22))   # three-zone plants never start a dwell (the cone 6 profile holds 0 s): the flicker starts 22 C before the plan peak (62 C on ownerkiln3, whose three zones peak at 1176 to 1184 C), about 8 to 25 min before the cool
    elif cool: e['RX_FAULT_HOLD'] = '1'
    elif j['when'] == 'c700': e['RX_FAULT_AT'] = '700'
    else: e['RX_FAULT_AT'] = str(PEAK[j['cone']] - 100)
    if j['kind'] == 'flick': e.update(RX_FAULT='open', RX_FAULT_DUR=str(j['dur']), RX_OPEN_PERIOD_S=str(j['per']))
    elif j['kind'] != 'none': e['RX_FAULT'] = j['kind']
    if SET == 'tcf': e.update(RX_DROP_AT_INJ='1', RX_DROP_PERIOD_S=str(j['per']), RX_DROP_LEN_S=str(j['dur']), RX_DROP_ZONE=str(j['zone']))
    cwd = tempfile.mkdtemp(prefix='tc_')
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
    mt = re.search(r'true peak[^\n]*', t)
    r['true_peak'] = mt.group(0)[:60] if mt else ''
    return r
COLS = ['key', 'exe', 'plant', 'cone', 'kind', 'dur', 'per', 'when', 'dead', 'zone', 'state', 'trip', 'trip_dt', 'end_h', 'cones', 'peak', 'inj_t']
js = list(jobs()); tasks = [(n, x, j) for j in js for n, x in EXES]
done = set((r['key'], r['exe']) for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
tasks = [t for t in tasks if (keyof(t[2]), t[0]) not in done]; print('rows', len(tasks), 'to run,', len(done), 'done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, tasks): w.writerow(r); f.flush()
print('done')
