#!/usr/bin/env python3
"""NOCTHOT second review M4 (docs/sim/NOCTHOT_STUDY.md 10): the peer gate "mean of the peers' duty >= 0.85" against "highest peer >= 0.90". Host simulation only, no kiln.
usage: m4_run.py <exe> <gains dir> <out.csv> --set owner3b|healthyct|weak1ct|weak2|restart|restartb|restartc|slide120|cone10|seed144|lowpwr162|healthy|weak1|ct|onezone|owner3tube [--workers 8]
Run once per exe (before = mean rule, after = highest-peer rule), then m4_cmp.py <before.csv> <after.csv> [<ref.csv>].
exe: a plain sim_realexec (no sweep switches). gains dir: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then RXPROF 14/15/16 of L.txt appended to preset_*.txt.
Plants: ok2 / ok3 = ownerkiln2 / ownerkiln3 (nominal bracket, variant 4 / 5), s6h = size_6h_3z, s90 = size_90min_3z, tube = size_3h_3z (tubed). Cones 04 / 6 / 10 = RXPROF 14 / 15 / 16. No current sensors unless the set says ct."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
SET, W = opt('--set', 'restart'), int(opt('--workers', 8))
CONE = {'04': 14, '6': 15, '10': 16}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'),
      's6h': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 's90': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt'),
      'tube': (dict(RX_PRESET='size_3h_3z', RX_MAX_H='40'), 'preset_tube.txt'), 'own1': (dict(OK, RX_VARIANT='4', RX_ONEZONE='1'), 'L_oz.txt'), 'l1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt')}
def J(**k): return k
def jobs():
    if SET == 'restart':      # 3 three-zone plants (ownerkiln2, ownerkiln3, size_6h) x cone 6, 10 x restart 1050..1175 C x no sensor / sensor = 60
        for pl in ('ok2', 'ok3', 's6h'):
            for cone in ('6', '10'):
                for st in ('1050', '1100', '1125', '1150', '1175'):
                    for ct in (0, 1): yield J(plant=pl, cone=cone, ct=ct, start=st)
    elif SET == 'restartb':   # the same restart, ownerkiln2 / ownerkiln3 in the low / nominal / high loss brackets x cone 6, 10 x restart 1050, 1100, 1150 C x no sensor / sensor = 72
        for pl in ('ok2', 'ok3'):
            for br in ('low', 'nom', 'high'):
                for cone in ('6', '10'):
                    for st in ('1050', '1100', '1150'):
                        for ct in (0, 1): yield J(plant=pl, cone=cone, ct=ct, start=st, br=br)
    elif SET == 'restartc':   # ownerkiln2 only (the plant where the restart faults), loss brackets low / nom / high / asrun x cone 6, 10 x restart 1050 .. 1175 C in steps of 25 x no sensor / sensor = 96
        for br in ('low', 'nom', 'high', 'asrun'):
            for cone in ('6', '10'):
                for st in ('1050', '1075', '1100', '1125', '1150', '1175'):
                    for ct in (0, 1): yield J(plant='ok2', cone=cone, ct=ct, start=st, br=br)
    elif SET == 'slide120':   # size_6h, no sensor, cone 04 / 6, slide 0.05 .. 0.2 C/min from 600 .. 900 C, zones 0 .. 2 = 120
        for cone in ('04', '6'):
            for rt in ('0.05', '0.1', '0.15', '0.2'):
                for at in ('600', '700', '750', '850', '900'):
                    for z in (0, 1, 2): yield J(plant='s6h', cone=cone, ct=0, fault='slide' + rt, at=at, zone=z)
    elif SET == 'cone10':     # size_6h, no sensor, cone 10, slide 0.05 / 0.1 / 0.2 from 700 / 900 / 1100 C = 27
        for rt in ('0.05', '0.1', '0.2'):
            for at in ('700', '900', '1100'):
                for z in (0, 1, 2): yield J(plant='s6h', cone='10', ct=0, fault='slide' + rt, at=at, zone=z)
    elif SET == 'seed144':    # size_6h, no sensor, cone 04 / 6, slide 0.1 / 0.2 / 0.3 and stuck, from 700 / 850 C, zones 0 .. 2, three noise seeds = 144
        for cone in ('04', '6'):
            for sd in ('11', '22', '33'):
                for fl in ('slide0.1', 'slide0.2', 'slide0.3', 'nstuck'):
                    for at in ('700', '850'):
                        for z in (0, 1, 2): yield J(plant='s6h', cone=cone, ct=0, fault=fl, at=at, zone=z, seed=sd)
    elif SET == 'lowpwr162':  # size_6h at 90 / 80 / 70 % element power, no sensor, cone 04 / 6 / 10, stuck / slide 0.1 / 0.3 from 700 / 1000 C, zones 0 .. 2 = 162
        for pwr in ('0.9', '0.8', '0.7'):
            for cone in ('04', '6', '10'):
                for fl in ('nstuck', 'slide0.1', 'slide0.3'):
                    for at in ('700', '1000'):
                        for z in (0, 1, 2): yield J(plant='s6h', cone=cone, ct=0, fault=fl, at=at, zone=z, pwr=pwr)
    elif SET == 'healthy':    # whole kiln at 100 .. 50 % power, no sensor = 45
        for pl in ('ok2', 'ok3', 's6h'):
            for cone in ('04', '6', '10'):
                for pwr in ('1.0', '0.9', '0.8', '0.7', '0.5'): yield J(plant=pl, cone=cone, ct=0, pwr=pwr)
    elif SET == 'weak1':      # one weak zone (85 / 70 / 50 % element), no sensor, cone 04 / 6 = 54
        for pl in ('ok2', 'ok3', 's6h'):
            for cone in ('04', '6'):
                for z in (0, 1, 2):
                    for fr in ('0.85', '0.7', '0.5'): yield J(plant=pl, cone=cone, ct=0, weak=fr, zone=z)
    elif SET == 'healthyct':  # the healthy and weak1 rows WITH current sensors (the reference rows for "ends as the sensor kiln")
        for pl in ('ok2', 'ok3', 's6h'):
            for cone in ('04', '6', '10'):
                for pwr in ('1.0', '0.9', '0.8', '0.7', '0.5'): yield J(plant=pl, cone=cone, ct=1, pwr=pwr)
    elif SET == 'weak1ct':
        for pl in ('ok2', 'ok3', 's6h'):
            for cone in ('04', '6'):
                for z in (0, 1, 2):
                    for fr in ('0.85', '0.7', '0.5'): yield J(plant=pl, cone=cone, ct=1, weak=fr, zone=z)
    elif SET == 'owner3b':    # ownerkiln3 at 90 % element power (at full power it ends by the unrelated guard 3 trip at 0.3 to 0.4 h), no sensor, cone 04 / 6, zones 0 .. 2 x 5 faults = 30
        for cone in ('04', '6'):
            for z in (0, 1, 2):
                for fl, at in (('slide0.05', '700'), ('slide0.1', '700'), ('slide0.2', '700'), ('nstuck', '700'), ('slide0.3', '850')): yield J(plant='ok3', cone=cone, ct=0, pwr='0.9', fault=fl, at=at, zone=z)
    elif SET == 'weak2':      # M5: size_6h, ONE zone 10 / 20 % weaker, cone 04 / 6, each zone, no sensor and sensor = 24
        for cone in ('04', '6'):
            for z in (0, 1, 2):
                for fr in ('0.9', '0.8'):
                    for ct in (0, 1): yield J(plant='s6h', cone=cone, ct=ct, weak=fr, zone=z)
    elif SET == 'ct':         # kilns WITH sensors: healthy, one weak zone, slides; must be identical before and after
        for pl in ('ok3', 's6h'):
            for cone in ('04', '6'):
                for pwr in ('1.0', '0.8', '0.7'): yield J(plant=pl, cone=cone, ct=1, pwr=pwr)
                for z in (0, 1, 2): yield J(plant=pl, cone=cone, ct=1, weak='0.7', zone=z)
                for z in (0, 1, 2):
                    for fl, at in (('slide0.1', '700'), ('nstuck', '850')): yield J(plant=pl, cone=cone, ct=1, fault=fl, at=at, zone=z)
    elif SET == 'onezone':    # true one-zone plants (RX_ONEZONE), no sensor, the safety thermocouple absent / independent / following the zone (j7 none / sep / same), healthy at 100 / 70 % and false-low faults = 90
        for pl in ('own1', 'l1z'):
            for cone in ('04', '6', '10'):
                for j7 in ('none', 'sep', 'same'):
                    for pwr in ('1.0', '0.7'): yield J(plant=pl, cone=cone, ct=0, pwr=pwr, j7=j7)
                    for fl, at in (('nstuck', '700'), ('slide0.1', '700'), ('slide0.3', '1000')): yield J(plant=pl, cone=cone, ct=0, fault=fl, at=at, zone=0, j7=j7)
    elif SET == 'owner3tube': # NEW over-fire rows: ownerkiln3 and the tubed size_3h_3z, no sensor, cone 04 / 6, zones 0 .. 2 x 5 faults = 60
        for pl in ('ok3', 'tube'):
            for cone in ('04', '6'):
                for z in (0, 1, 2):
                    for fl, at in (('slide0.05', '700'), ('slide0.1', '700'), ('slide0.2', '700'), ('nstuck', '700'), ('slide0.3', '850')): yield J(plant=pl, cone=cone, ct=0, fault=fl, at=at, zone=z)
def run(j):
    env, fm = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]), RX_FILE=os.path.join(G, fm))
    for k in ('RX_NOCT', 'RX_FAULT', 'RX_FAULT_AT', 'RX_FAULT_HOLD', 'RX_FAULT_ZONE', 'RX_FAULT_T', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_WEAK_FRAC', 'RX_WEAK_ZONE', 'RX_SLIDE_CPM', 'RX_STUCK_AT_INJ', 'RX_START_C', 'RX_NOISE', 'RX_J7SRC', 'RX_J7_SAME'): e.pop(k, None)
    e.update(env)
    if not j['ct']: e['RX_NOCT'] = '1'
    if j.get('pwr') and j['pwr'] != '1.0': e['RX_PWR_X'] = j['pwr']
    if j.get('start'): e['RX_START_C'] = j['start']
    if j.get('br'): e['KILN_OWNERKILN_BRACKET'] = j['br']
    if j.get('j7') in ('sep', 'same'): e['RX_J7SRC'] = '1'
    if j.get('j7') == 'same': e['RX_J7_SAME'] = '1'
    if j.get('seed'): e['RX_SEED'] = j['seed']
    if j.get('weak'): e['RX_WEAK_FRAC'] = j['weak']; e['RX_WEAK_ZONE'] = str(j['zone'])
    if j.get('fault'):
        fl = j['fault']; e['RX_FAULT_ZONE'] = str(j['zone']); e['RX_FAULT_AT'] = j['at']
        if fl.startswith('slide'): e['RX_FAULT'] = 'slide'; e['RX_SLIDE_CPM'] = fl[5:]
        else: e['RX_FAULT'] = fl
        if fl == 'nstuck': e['RX_STUCK_AT_INJ'] = '1'
    key = '_'.join(str(j.get(k, '')) for k in ('plant', 'cone', 'ct', 'pwr', 'weak', 'fault', 'at', 'zone', 'start', 'seed', 'j7', 'br', 'br'))
    cwd = tempfile.mkdtemp(prefix='m4_'); r = dict(j); r['key'] = key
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
COLS = ['key', 'plant', 'cone', 'ct', 'pwr', 'weak', 'fault', 'at', 'zone', 'start', 'seed', 'j7', 'br', 'state', 'detail', 'tripzone', 'end_h', 'cone_bmt', 'peakS']
js = list(jobs()); print('rows', len(js), flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
