#!/usr/bin/env python3
# hr_run.py (HOLD60-COLD; copy of onezover/oz_run.py with the 3-zone plants, hold 120/180 peaks and the hold-fraction columns; needs the instrumented exe that prints H60END at the dwell end, see docs/sim/HOLD60_STUDY.md)
"""oz_run.py <exe> <out.csv> --set base|faults|<name> [--workers 4] [--plants a,b] [--rows file.csv]
ONEZONE-OVER matrix over sim_realexec (host simulation only). Derived from docs/sim/data/arrgate/arr_run.py (same profile lines, plan factor, result parsing).
Row = plant + cone (04, 6, 10) + peak hold (0, 10, 60) + power + noise + fault. Gains files in g/ (copied from arrgate/g and ownerkiln/rows_onez). Resumes."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor, as_completed
exe, out = os.path.abspath(sys.argv[1]), sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 4)); SET = opt('--set', 'base'); ONLY = opt('--plants', '')
HERE = os.path.dirname(os.path.abspath(__file__)); G = os.path.join(HERE, '..', 'onezover', 'g')
WORK = os.environ.get('OZ_WORK', os.path.join(tempfile.gettempdir(), 'oz_gw')); os.makedirs(WORK, exist_ok=True)
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_ONEZONE='1')
def okb(b): return dict(KILN_OWNERKILN_BRACKET=b, RX_KILN_MAX='1355', RX_MAX_H='60', RX_ONEZONE='1', RX_VARIANT='3')
# plant: (env, gains file, has model)
PL = {
 'ok3_1z_B': (dict(OK, RX_VARIANT='5'), 'B_oz.txt', 0), 'ok3_1z_L': (dict(OK, RX_VARIANT='5'), 'L_oz.txt', 1),
 'ok2_1z_B': (dict(OK, RX_VARIANT='4'), 'B_oz.txt', 0), 'ok2_1z_L': (dict(OK, RX_VARIANT='4'), 'L_oz.txt', 1),
 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt', 0),
 'small_1z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', RX_ONEZONE='1'), 'preset_small.txt', 0),
 'nom1_L': (dict(RX_VARIANT='0', RX_MAX_H='40', RX_ONEZONE='1'), 'L_oz.txt', 1), 'nom1_B': (dict(RX_VARIANT='0', RX_MAX_H='40', RX_ONEZONE='1'), 'B_oz.txt', 0),
 'tube_1z': (dict(RX_PRESET='size_3h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_tube.txt', 0),
 'ok3_3z': (dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_VARIANT='5'), 'L.txt', 1), 'ok2_3z': (dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_VARIANT='4'), 'L.txt', 1), 'nom_3z': (dict(RX_VARIANT='0', RX_MAX_H='40'), 'L.txt', 1),
 'okn_nom_L': (okb('nom'), 'ok_nom_L.txt', 1), 'okn_nom_B': (okb('nom'), 'B_oz.txt', 0),
 'okn_high_L': (okb('high'), 'ok_high_L.txt', 1), 'okn_low_L': (okb('low'), 'ok_low_L.txt', 1),
}
PEAK = {('04', 180): 1028.61, ('6', 180): 1168.14, ('10', 180): 1233.75, ('04',120): 1033.49, ('6',120): 1176.75, ('10',120): 1241.82, ('04', 0): 1064, ('04', 10): 1056.8, ('04', 30): 1049, ('04', 60): 1041, ('6', 0): 1221, ('6', 10): 1212.79, ('6', 30): 1201, ('6', 60): 1190,
        ('10', 0): 1285, ('10', 10): 1276.18, ('10', 30): 1265, ('10', 60): 1255}
PIDX = {'04': 14, '6': 15, '10': 16}
def prof_line(cone, hold, planf=1.0):
    pk = PEAK[(cone, hold)]; h = hold * 60
    if cone == '04': return "RXPROF 14 cone 19 xc 19 lpc 1.82530647 planf %.9f n 3 | 60 90 3600 150 %.4f 0 60 %.4f %d | h%d cone 04" % (planf, pk - 100, pk, h, hold)
    if cone == '6': return "RXPROF 15 cone 29 xc 29 lpc 0.604096545 planf %.9f n 2 | 150 %.4f 0 60 %.4f %d | h%d cone 6" % (planf, pk - 100, pk, h, hold)
    return "RXPROF 16 cone 33 xc 33 lpc 0.516750028 planf %.9f n 3 | 80 120 3600 100 %.4f 0 60 %.4f %d | h%d cone 10" % (planf, pk - 100, pk, h, hold)
PLANF = {}
def planf(cone, hold, g0):
    k = (cone, hold)
    if k not in PLANF:
        lines = [l for l in open(g0).read().splitlines() if not l.startswith('RXPROF')] + [prof_line(cone, hold)]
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
# a row: dict(plant, cone, hold, pwr, noise, fault) ; fault = 'none' or 'NAME:K=V;K=V' (env of the fault, injected with those variables)
def jobs():
    pls = [p for p in PL if not ONLY or p in ONLY.split(',')]
    if SET == 'base':
        for p in pls:
            for cone in ('04', '6', '10'):
                for hold in (0, 10, 60): yield (p, cone, hold, '1.0', '0', 'none')
                yield (p, cone, 10, '1.0', '2', 'none')
                for pw in ('0.9', '0.8'): yield (p, cone, 10, pw, '0', 'none')
            for pw in ('0.9', '0.8'):
                for hold in (0, 60): yield (p, '6', hold, pw, '0', 'none')
    elif SET == 'sweep2':  # slower / heavier / lossier kilns: power 0.95 to 1.1, losses x1.2, thermal mass x1.5 and x2
        for p in pls:
            for cone in ('04', '6', '10'):
                for pw in ('0.97', '0.95', '1.05', '1.1'): yield (p, cone, 10, pw, '0', 'none')
                for v in ('RX_LOSS_X=1.2', 'RX_CTOT_X=1.5', 'RX_CTOT_X=2.0'): yield (p, cone, 10, '1.0', '0', 'x:' + v)
            for hold in (0, 60): yield (p, '6', hold, '0.95', '0', 'none')
    elif SET == 'rows':
        for r in csv.DictReader(open(opt('--rows', ''))): yield (r['plant'], r['cone'], int(r['hold']), r['pwr'], r['noise'], r['fault'])
def run(j):
    pl, cone, hold, pw, nz, fault = j
    env0, hasm = PL[pl][0], PL[pl][2]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(PIDX[cone]), RX_FILE=gfile(pl, cone, hold))
    for k in list(e):
        if k.startswith('RX_') and k not in ('RX_QUIET', 'RX_PROF', 'RX_FILE'): e.pop(k)
    e.update(env0)
    if pw != '1.0': e['RX_PWR_X'] = pw
    if nz != '0': e['RX_NOISE_C'] = nz
    if fault != "none":
        for kv in fault.split(':', 1)[1].split(';'):
            if kv: k, v = kv.split('=', 1); e[k] = v.replace('PK', str(PEAK[(cone, hold)]))
    e['HOLD60_DBG'] = '1'
    cwd = tempfile.mkdtemp(prefix='oz_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, model=hasm, cone=cone, hold=hold, pwr=pw, noise=nz, fault=fault)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_h'], r['fin'], r['flt'] = (m.group(2), m.group(3), m.group(4)) if m else ('', -1, -1)
    r['refused'] = 'REFUSED' if 'START REFUSED' in t else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M); r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+)", t, re.M); r['cone_true'], r['peak'] = (m.group(1), m.group(4)) if m else ('', '')
    m = re.search(r"arrival wait (\d+) s; weak-zone release mask (\d+)", t); r['arrwait'], r['wzmask'] = m.groups() if m else ('', '')
    m = re.search(r"^WZR reason (\d)", t, re.M); r['wzreason'] = m.group(1) if m else ''
    m = re.search(r"^HHEND hold_heat_end_s (\d+) finish_short_run (\d) shortfall_c ([\d.]+)", t, re.M); r['hhend'], r['fshort'], r['shortfall'] = m.groups() if m else ('', '', '')
    m = re.search(r"^FINSHORT (.*)$", t, re.M); r['finshort'] = m.group(1)[:60] if m else ''
    m = re.search(r"lag behind target bot/mid/top (\S+) .*stretch ([\d.]+) h", t); r['stretch_h'] = m.group(2) if m else ''
    mm = re.findall(r'^H60END applied (\S+) spend (\S+) seg (\d+) elapsed (\d+) nominal (\d+) timed (\d) hhmed (\d) hhwall (\d+)', t, re.M)
    pk = [x for x in mm if int(x[4]) == hold * 60 and hold > 0]
    r['held_frac'] = '%.2f' % (int(pk[-1][3]) / (hold * 60.0)) if pk else ''
    r['credit'] = pk[-1][1] if pk else ''
    r['timed'] = pk[-1][5] if pk else ''
    return r
COLS = ['plant', 'model', 'cone', 'hold', 'pwr', 'noise', 'fault', 'cone_true', 'end_h', 'fin', 'flt', 'refused', 'trip', 'peak', 'arrwait', 'wzmask', 'wzreason', 'hhend', 'fshort', 'shortfall', 'finshort', 'stretch_h', 'held_frac', 'credit', 'timed']
def keyof(j): return (j[0], j[1], str(j[2]), j[3], j[4], j[5])
js = list(jobs()); done = set()
if os.path.exists(out):
    for r in csv.DictReader(open(out)): done.add((r['plant'], r['cone'], r['hold'], r['pwr'], r['noise'], r['fault']))
js = [j for j in js if keyof(j) not in done]; print('rows', len(js), flush=True)
for j in js: gfile(j[0], j[1], j[2])
new = not os.path.exists(out) or os.path.getsize(out) == 0
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if new: w.writeheader()
    futs = [ex.submit(run, j) for j in js]
    for fu in as_completed(futs): w.writerow(fu.result()); f.flush()
print('done')
