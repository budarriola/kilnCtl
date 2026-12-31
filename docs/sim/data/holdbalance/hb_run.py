#!/usr/bin/env python3
"""HOLDBALANCE runner (copy of arrgate/arr_run.py with --set hb, hbe). arr_run.py <exe> <out.csv> [--workers 4] [--set core|events|smoke] [--plants a,b] [--env K=V ...]
ARRGATE matrix over sim_realexec (host simulation only, no kiln). Gains files: g/ next to this script (copied from docs/sim/data/logtune2/gains and the pause study).
Row = plant + gain set + cone (04, 6, 10) + peak hold (0, 10, 30, 60 min; the peak is lowered with the hold so the plan is the cone) + power + event. Resumes."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor, as_completed
exe, out = os.path.abspath(sys.argv[1]), sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 4)); SET = opt('--set', 'core'); ONLY = opt('--plants', '')
EXTRA = dict(a.split('=', 1) for a in sys.argv[3:] if '=' in a and a.split('=', 1)[0].isupper())
HERE = os.path.dirname(os.path.abspath(__file__)); G = os.path.join(HERE, '..', 'arrgate', 'g'); WORK = os.path.join(os.environ.get('HB_WORK', HERE), 'gw2'); os.makedirs(WORK, exist_ok=True)
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
# plant key: (env, gains file, has model, zones)
PL = {
 'nom_L':   (dict(RX_VARIANT='0', RX_MAX_H='40'), 'L.txt', 1, 3), 'nom_B': (dict(RX_VARIANT='0', RX_MAX_H='40'), 'B.txt', 0, 3),
 'ok2_L':   (dict(OK, RX_VARIANT='4'), 'L.txt', 1, 3), 'ok2_B': (dict(OK, RX_VARIANT='4'), 'B.txt', 0, 3),
 'ok3_L':   (dict(OK, RX_VARIANT='5'), 'L.txt', 1, 3), 'ok3_B': (dict(OK, RX_VARIANT='5'), 'B.txt', 0, 3),
 'small':   (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt', 0, 3),
 'large':   (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt', 0, 3),
 'tube':    (dict(RX_PRESET='size_3h_3z', RX_MAX_H='40'), 'preset_tube.txt', 0, 3),
 'nom1_L':  (dict(RX_VARIANT='0', RX_MAX_H='40', RX_ONEZONE='1'), 'L_oz.txt', 1, 1), 'nom1_B': (dict(RX_VARIANT='0', RX_MAX_H='40', RX_ONEZONE='1'), 'B_oz.txt', 0, 1),
 'ok3_1z_L': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt', 1, 1), 'ok3_1z_B': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'B_oz.txt', 0, 1),
 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt', 0, 1),
}
PEAK = {('04', 0): 1064, ('04', 10): 1056.8, ('04', 30): 1049, ('04', 60): 1041, ('6', 0): 1221, ('6', 10): 1212.79, ('6', 30): 1201, ('6', 60): 1190,
        ('04', 180): 1025, ('6', 180): 1172, ('10', 180): 1240,
        ('10', 0): 1285, ('10', 10): 1276.18, ('10', 30): 1265, ('10', 60): 1255}
PIDX = {'04': 14, '6': 15, '10': 16}
def prof_line(cone, hold, planf=1.0):
    pk = PEAK[(cone, hold)]; h = hold * 60
    if cone == '04': return "RXPROF 14 cone 19 xc 19 lpc 1.82530647 planf %.9f n 3 | 60 90 3600 150 %.4f 0 60 %.4f %d | h%d cone 04" % (planf, pk - 100, pk, h, hold)
    if cone == '6': return "RXPROF 15 cone 29 xc 29 lpc 0.604096545 planf %.9f n 2 | 150 %.4f 0 60 %.4f %d | h%d cone 6" % (planf, pk - 100, pk, h, hold)
    return "RXPROF 16 cone 33 xc 33 lpc 0.516750028 planf %.9f n 3 | 80 120 3600 100 %.4f 0 60 %.4f %d | h%d cone 10" % (planf, pk - 100, pk, h, hold)
PLANF = {}
def planf(cone, hold, gfile0):
    k = (cone, hold)
    if k not in PLANF:
        lines = [l for l in open(gfile0).read().splitlines() if not l.startswith('RXPROF')] + [prof_line(cone, hold)]
        f = os.path.join(WORK, 'pf_%s_%d.txt' % (cone, hold)); open(f, 'w', newline='\n').write('\n'.join(lines) + '\n')
        o = subprocess.run([exe], env=dict(os.environ, RX_FILE=f, RX_PROF=str(PIDX[cone]), RX_PLANF_CALC='1', RX_VARIANT='5'), capture_output=True, text=True).stdout
        m = re.search(r'PLANF xc \d+ planf ([\d.]+)', o); PLANF[k] = float(m.group(1)) if m else 1.0
    return PLANF[k]
def gfile(pl, cone, hold):
    g0 = os.path.join(G, PL[pl][1]); f = os.path.join(WORK, 'g_%s_%s_%d.txt' % (pl, cone, hold))
    if not os.path.exists(f):
        keep = [l for l in open(g0).read().splitlines() if not l.startswith('RXPROF') or int(l.split()[1]) not in (14, 15, 16)]
        open(f, 'w', newline='\n').write('\n'.join(keep + [prof_line(cone, hold, planf(cone, hold, g0))]) + '\n')
    return f
def jobs():
    pls = [p for p in PL if not ONLY or p in ONLY.split(',')]
    if SET == 'smoke':
        for p in pls: yield (p, '6', 10, '1.0', 'none')
    elif SET == 'core':
        for p in pls:
            for cone in ('04', '6', '10'):
                for hold in (0, 10, 30, 60):
                    for pw in ('1.0', '0.9'): yield (p, cone, hold, pw, 'none')
    elif SET == 'core2':
        for p in pls:
            for cone, holds in (('6', (0, 10, 30, 60)), ('10', (0, 10, 30, 60)), ('04', (0, 30))):
                for hold in holds: yield (p, cone, hold, '1.0', 'none')
            for hold in (10, 30): yield (p, '6', hold, '0.9', 'none')
    elif SET == 'rev':  # the review's extra sets (round 2): longer hold, power 0.9, 1 h pause, noise, one-zone power 0.95 to 1.1, weak element, hot start
        for p in pls:
            nz = PL[p][3]
            for cone in ('04', '6', '10'):
                for hold in (10, 30, 60): yield (p, cone, hold, '1.0', 'none')
            for cone in ('6', '10'): yield (p, cone, 180, '1.0', 'none'); yield (p, cone, 180, '0.9', 'none')
            for hold in (10, 30): yield (p, '6', hold, '0.9', 'pause3600'); yield (p, '6', hold, '1.0', 'pause3600at'); yield (p, '6', hold, '1.0', 'noise0.8'); yield (p, '6', hold, '1.0', 'noise2'); yield (p, '6', hold, '1.0', 'hot400'); yield (p, '6', hold, '1.0', 'hot700')
            if nz == 1:
                for pw in ('0.95', '1.02', '1.05', '1.1'): yield (p, '6', 10, pw, 'none'); yield (p, '6', 60, pw, 'none')
            else:
                for hold in (10, 30, 60): yield (p, '6', hold, '1.0', 'weak0.8'); yield (p, '6', hold, '1.0', 'lostTC_weak')
    elif SET == 'm1':  # round 3: the +0.20 cone end behind the ramp lock after a pause in the peak hold (one zone and ownerkiln3 plants), pauses 600 and 1800 s five minutes into the hold
        for p in pls:
            for hold in (10, 30, 60): yield (p, '6', hold, '1.0', 'ph600')
            for hold in (10, 30): yield (p, '6', hold, '1.0', 'ph1800')
            yield (p, '6', 10, '1.0', 'none')
        for p in ('ok3_1z_L', 'ok3_1z_B', 'nom1_B'): yield (p, '6', 10, '1.0', 'pjust')
    elif SET == 'rows':  # --rows file.csv: plant,cone,hold,pwr,event per line (a sample of an earlier table)
        for r in csv.DictReader(open(opt('--rows', ''))): yield (r['plant'], r['cone'], int(r['hold']), r['pwr'], r['event'])
    elif SET == 'hb':  # HOLDBALANCE step 1: healthy, cones 04/6/10 x holds 10/30/60 x power 0.85/1.0/1.1
        for p in pls:
            for cone in ('04', '6', '10'):
                for hold in (10, 30, 60):
                    for pw in ('0.85', '1.0', '1.1'): yield (p, cone, hold, pw, 'none')
    elif SET == 'hb2':  # trimmed (time): cone 6 and 10 x holds x power 0.85/1.0/1.1, cone 04 power 1.0
        for p in pls:
            for cone in ('6', '10', '04'):
                for hold in (10, 30, 60):
                    for pw in (('0.85', '1.0', '1.1') if cone != '04' else ('1.0',)): yield (p, cone, hold, pw, 'none')
    elif SET == 'hbe':  # events: weak zone 0.6/0.9, well-insulated hot zone, lost thermocouple, slipped thermocouple, pause in hold, dead element (multi-zone plants)
        for p in pls:
            if PL[p][3] == 1 or p not in ('nom_L', 'ok3_B', 'large'): continue
            for cone, hold in (('6', 10), ('6', 30), ('6', 60), ('10', 30), ('04', 30)):
                for ev in ('weak0.6', 'weak0.9', 'hot0.8', 'lostTC', 'slide', 'ph600', 'dead'): yield (p, cone, hold, '1.0', ev)
    elif SET == 'events':
        for p in pls:
            for cone in ('6',):
                for hold in (0, 30):
                    for ev in ('pause60', 'lostTC'): yield (p, cone, hold, '1.0', ev)
def run(j):
    pl, cone, hold, pw, ev = j
    env0, _, hasm, nz = PL[pl]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(PIDX[cone]), RX_FILE=gfile(pl, cone, hold))
    for k in list(e):
        if k.startswith('RX_') and k not in ('RX_QUIET', 'RX_PROF', 'RX_FILE'): e.pop(k)
    e.update(env0)
    if pw != '1.0': e['RX_PWR_X'] = pw
    pk = PEAK[(cone, hold)]
    if ev == 'pause60': e.update(RX_PAUSE_S='60', RX_PAUSE_AT_C=str(int(pk - 20)))
    if ev == 'ph600': e.update(RX_PAUSE_S='600', RX_PAUSE_HOLD='1', RX_PAUSE_DELAY_S='300')
    if ev == 'ph1800': e.update(RX_PAUSE_S='1800', RX_PAUSE_HOLD='1', RX_PAUSE_DELAY_S='300')
    if ev == 'pjust': e.update(RX_PAUSE_S='900', RX_PAUSE_AT_C=str(int(pk - 5)))
    if ev == 'pause3600': e.update(RX_PAUSE_S='3600', RX_PAUSE_AT_C=str(int(pk - 20)))
    if ev == 'pause3600at': e.update(RX_PAUSE_S='3600', RX_PAUSE_AT_C=str(int(pk - 3)))
    if ev.startswith('noise'): e['RX_NOISE_C'] = ev[5:]
    if ev.startswith('hot'): e['RX_START_C'] = ev[3:]
    if ev.startswith('weak0.') and ev != 'weak0.8': e.update(RX_WEAK_ZONE='2', RX_WEAK_FRAC=ev[4:])
    if ev == 'hot0.8': e.update(RX_WEAK_ZONE='2', RX_WEAK_LOSS='0.8')
    if ev == 'slide': e.update(RX_FAULT='slide', RX_SLIDE_CPM='1.5', RX_FAULT_HOLD='1', RX_FAULT_DUR='600')
    if ev == 'dead': e.update(RX_FAULT='dead', RX_FAULT_ZONE='2', RX_FAULT_AT='900')
    if ev == 'weak0.8': e.update(RX_WEAK_ZONE='2', RX_WEAK_FRAC='0.8')
    if ev == 'lostTC_weak': e.update(RX_WEAK_ZONE='1', RX_WEAK_FRAC='0.8', RX_FAULT='open', RX_FAULT_ZONE='2', RX_FAULT_AT='900')
    if ev == 'lostTC': e.update(RX_FAULT='open', RX_FAULT_ZONE=str(0 if nz == 1 else 2), RX_FAULT_AT='900')
    e.update(EXTRA)
    cwd = tempfile.mkdtemp(prefix='ar_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, model=hasm, zones=nz, cone=cone, hold=hold, pwr=pw, event=ev)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_h'], r['fin'], r['flt'] = (m.group(2), m.group(3), m.group(4)) if m else ('', -1, -1)
    r['refused'] = 'REFUSED' if 'START REFUSED' in t else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M); r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS", t, re.M); r['cone_b'], r['cone_m'], r['cone_t'] = m.groups() if m else ('', '', '')
    m = re.search(r"arrival wait (\d+) s; weak-zone release mask (\d+)", t); r['arrwait'], r['wzmask'] = m.groups() if m else ('', '')
    m = re.search(r"^WZR reason (\d)", t, re.M); r['wzreason'] = m.group(1) if m else ''
    m = re.search(r"^HHEND hold_heat_end_s (\d+) finish_short_run (\d) shortfall_c ([\d.]+)", t, re.M); r['hhend'], r['fshort'], r['shortfall'] = m.groups() if m else ('', '', '')
    return r
COLS = ['plant', 'model', 'zones', 'cone', 'hold', 'pwr', 'event', 'end_h', 'fin', 'flt', 'refused', 'trip', 'cone_b', 'cone_m', 'cone_t', 'arrwait', 'wzmask', 'wzreason', 'hhend', 'fshort', 'shortfall']
js = list(jobs()); done = set()
if os.path.exists(out):
    for r in csv.DictReader(open(out)): done.add((r['plant'], r['cone'], int(r['hold']), r['pwr'], r['event']))
js = [j for j in js if j not in done]; print('rows', len(js), flush=True)
for j in js: gfile(j[0], j[1], j[2])  # serial: the files are shared by every worker and by a concurrent run
new = not os.path.exists(out) or os.path.getsize(out) == 0
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if new: w.writeheader()
    futs = [ex.submit(run, j) for j in js]
    for fu in as_completed(futs): w.writerow(fu.result()); f.flush()
print('done')
