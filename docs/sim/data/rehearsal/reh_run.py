#!/usr/bin/env python3
"""REHEARSAL study runner (host simulation only, REAL executor through sim_realexec).
usage: reh_run.py <sim_realexec exe> <out.csv> <set> [--workers 3] [--work <scratch dir>]
sets: A (programs), B (loads), C (seeds), D (today's bench PID), E (events; needs A's t300 column in out_A.csv next to out.csv)
Rows resume: a row already in <out.csv> (same id) is skipped. Gains: gains/L.txt (measured set L) or gains/B.txt (bench PID, no model).
Plants: ok3 = ownerkiln (variant 3), ok5 = ownerkiln3 (variant 5); brackets low nom high asrun. Zone order bottom / middle / top.
Common env: declared tube lag 60 s (RX_SHEATH_S), CT on, kiln maximum 1355 C, max ramp 300 C/h (in the gains file), run limit 36 h (executor default), RX_MAX_H 40."""
import sys, os, re, csv, json, subprocess, tempfile, shutil, time, itertools
from concurrent.futures import ThreadPoolExecutor, as_completed
HERE = os.path.dirname(os.path.abspath(__file__))
exe = os.path.abspath(sys.argv[1]); out = sys.argv[2]; SET = sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 3)); WORK = opt('--work', os.path.join(tempfile.gettempdir(), 'reh_work')); os.makedirs(WORK, exist_ok=True)
G = {g: [l for l in open(os.path.join(HERE, 'gains', g + '.txt')).read().splitlines() if not l.startswith('RXPROF')] for g in ('L', 'B')}
HEAD = {'04': 'cone 19 xc 19 lpc 1.82530647', '6': 'cone 29 xc 29 lpc 0.604096545', '10': 'cone 33 xc 33 lpc 0.516750028'}
PIDX = {'04': 14, '6': 15, '10': 16}
RANGE = {'04': (950, 1080), '6': (1080, 1235), '10': (1150, 1300)}
HOLD_S = 600  # the 10 minute peak hold used by every study row (assumption, see REHEARSAL_STUDY.md)
def segs(prog, pk):
    if prog.startswith('rc_'):
        _, hm, lr = prog.split('_')[:3]; return [[150, pk - 100, 0], [float(lr), pk, int(float(hm) * 60)]]
    if prog == 'norm': return [[150, pk - 100, 0], [60, pk, HOLD_S]]
    if prog == 'slow': return [[60, 100, 3600], [100, pk - 100, 0], [50, pk, HOLD_S]]
    if prog == 'slowhot': return [[100, pk - 100, 0], [50, pk, HOLD_S]]   # a slow program started warm: no candling left to do
    raise ValueError(prog)
def line(cone, sg, planf=1.0):
    return 'RXPROF %d %s planf %.9f n %d | %s | x' % (PIDX[cone], HEAD[cone], planf, len(sg), ' '.join('%g %.4f %d' % tuple(q) for q in sg))
import math
C5F = math.exp(-0.604096545)   # cone 5 program: the plan's heat work is one cone (of the cone 6 frame) below cone 6; its cone_off is against that plan, add -1.0 for the error against cone 6
PK = {}
def peak(cone, prog):
    k = (cone, prog)
    if prog.startswith('rc_') and prog.endswith('_f'): return peak(cone, 'rc_10_60')   # same peak as the 10 min hold, longer hold: the plain user change
    if k not in PK:
        lo, hi = RANGE[cone]
        for _ in range(13):
            m = (lo + hi) / 2
            f = os.path.join(WORK, 'pk_%s_%s.txt' % k); open(f, 'w', newline='\n').write('\n'.join(G['L'] + [line(cone, segs(prog, m))]) + '\n')
            o = subprocess.run([exe], env=dict(os.environ, RX_FILE=f, RX_PROF=str(PIDX[cone]), RX_PLANF_CALC='1', RX_VARIANT='5'), capture_output=True, text=True).stdout
            pf = float(re.search(r'PLANF xc \d+ planf ([\d.]+)', o).group(1))
            lo, hi = (m, hi) if pf < (C5F if prog.endswith('_c5') else 1) else (lo, m)
        PK[k] = round((lo + hi) / 2, 2)
    return PK[k]
def plant_env(pl):
    v, b = pl.split('_'); return {'RX_VARIANT': {'ok3': '3', 'ok5': '5'}[v], 'KILN_OWNERKILN_BRACKET': b}
def run(j):
    pl = j['plant']; cone = j['cone']; prog = j['prog']; pk = peak(cone, prog)
    f = os.path.join(WORK, re.sub(r'\W', '_', j['id']) + '.txt'); tr = f[:-4] + '.csv'
    open(f, 'w', newline='\n').write('\n'.join(G[j['gains']] + [line(cone, segs(prog, pk), C5F if prog.endswith('_c5') else 1.0)]) + '\n')
    e = {k: v for k, v in os.environ.items() if not k.startswith('RX_')}
    e.update(plant_env(pl)); e.update(RX_QUIET='1', RX_FILE=f, RX_PROF=str(PIDX[cone]), RX_KILN_MAX='1355', RX_MAX_H='40', RX_SHEATH_S='60', RX_START_C=str(j['start']), RX_TRACE=tr)
    if j['prog'] == 'slow': e['RX_VENT'] = '0:1:0:0,2:0:0:0'   # vent open for the candling step, closed before the ramp to the glaze
    if j.get('ctotx'): e['RX_CTOT_X'] = j['ctotx']
    if j.get('zmass'): e['RX_ZMASS_X'] = j['zmass']
    if j.get('seed'): e['RX_SEED'] = j['seed']
    for kv in j.get('env', '').split():
        k, v = kv.split('=', 1); e[k] = v
    t0 = time.time(); cwd = tempfile.mkdtemp(prefix='rh_', dir=WORK)
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=5400).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = {k: j.get(k, '') for k in COLS[:13]}; r['pk'] = pk; r['wall'] = '%.0f' % (time.time() - t0)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['hours'], fin, flt = (m.group(2), m.group(3), m.group(4)) if m else ('', '-1', '-1')
    tp = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)([^\n]*)", t, re.M)
    fs = re.search(r"^FINSHORT ([^(\n]*)", t, re.M); wz = re.search(r"^WZR reason (\d+)", t, re.M); hh = re.search(r"^HHEND .*finish_short_run (\d) shortfall_c ([\d.-]+)", t, re.M)
    rs = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    r['wzr'] = wz.group(1) if wz else ''; r['fshort'] = hh.group(1) if hh else ''; r['shortfall_c'] = hh.group(2) if hh else ''
    if 'START REFUSED' in t: st = 'REFUSED'
    elif flt == '1': st = 'FAULT'
    elif fin == '1' and (fs or r['wzr'] in ('4', '5', '6', '7', '8', '9', '10', '11', '12', '13')): st = 'SHORT'
    elif fin == '1': st = 'DONE'
    else: st = 'ERR' if not m else 'RUNNING'
    r['state'] = st; r['cause'] = (tp.group(4) + ' zone ' + tp.group(3) + ' at %.2f h' % (int(tp.group(1)) / 3600)) if tp and st == 'FAULT' else (fs.group(1).strip() if fs else ('wzr reason ' + r['wzr'] if r['wzr'] not in ('', '0', '1', '2', '3') else ''))
    r['cone_off'] = '/'.join(rs.group(1, 2, 3)) if rs else ''; r['peakS'] = '/'.join(rs.group(4, 5, 6)) if rs else ''
    try:
        vals = [float(x) for x in r['cone_off'].split('/')]; r['cone_min'], r['cone_max'] = '%+.2f' % min(vals), '%+.2f' % max(vals)
        r['worst_abs'] = '%.2f' % max(abs(x) for x in vals); r['cone_spread'] = '%.2f' % (max(vals) - min(vals))
        ps = [float(x) for x in r['peakS'].split('/')]; r['peak_over_c'] = '%.1f' % (max(ps) - pk); r['peak_spread_c'] = '%.1f' % (max(ps) - min(ps))
    except Exception: r['cone_min'] = r['cone_max'] = r['worst_abs'] = r['cone_spread'] = r['peak_over_c'] = r['peak_spread_c'] = ''
    r['t300'] = r['candle_over_c'] = ''
    try:
        R = list(csv.DictReader(open(tr))); r['t300'] = next((x['t'] for x in R if max(float(x['m0']), float(x['m1']), float(x['m2'])) >= 300), '')
        if prog == 'slow':
            c = []
            for x in R:
                if float(x['sp']) > 101: break
                c.append(max(float(x['s0']), float(x['s1']), float(x['s2'])) - 100.0)
            r['candle_over_c'] = '%.1f' % max(c) if c else ''
    except Exception: pass
    if os.environ.get('REH_KEEP'): shutil.copy(tr, os.path.join(WORK, 'keep_' + re.sub(r'\W', '_', j['id']) + '.csv'))
    for x in (tr, f):
        try: os.remove(x)
        except OSError: pass
    return r
COLS = ['id', 'set', 'plant', 'gains', 'cone', 'prog', 'start', 'ctotx', 'zmass', 'seed', 'event', 'env', 'x', 'pk', 'state', 'cause', 'hours', 'cone_off', 'cone_min', 'cone_max', 'worst_abs', 'cone_spread', 'peakS', 'peak_over_c', 'peak_spread_c', 'candle_over_c', 'fshort', 'shortfall_c', 'wzr', 't300', 'wall']
PLANTS = ['%s_%s' % (v, b) for v in ('ok3', 'ok5') for b in ('low', 'nom', 'high', 'asrun')]
def J(set_, pl, gains, cone, prog, start, **kw):
    j = dict(set=set_, plant=pl, gains=gains, cone=cone, prog=prog, start=start, ctotx=kw.get('ctotx', ''), zmass=kw.get('zmass', ''), seed=kw.get('seed', ''), event=kw.get('event', ''), env=kw.get('env', ''), x='')
    j['id'] = '|'.join([set_, pl, gains, cone, prog, str(start), j['ctotx'], j['zmass'], j['seed'], j['event']]); return j
def prog_for(base, start): return 'slowhot' if base == 'slow' and start >= 150 else base
def jobs():
    L = []
    if SET == 'A':
        for pl, cone, base, st in itertools.product(PLANTS, ('04', '6', '10'), ('norm', 'slow'), (15, 25, 200)): L.append(J('A', pl, 'L', cone, prog_for(base, st), st))
    elif SET == 'B':
        for pl, cone in itertools.product(PLANTS, ('04', '6', '10')):
            for x in ('1.25', '1.5', '2.0'): L.append(J('B', pl, 'L', cone, 'norm', 25, ctotx=x))
            for z, zm in enumerate(('1.5,1,1', '1,1.5,1', '1,1,1.5')): L.append(J('B', pl, 'L', cone, 'norm', 25, zmass=zm))
    elif SET == 'C':
        for pl in PLANTS:
            for cone, seeds in (('04', ('101', '102')), ('6', ('101', '102')), ('10', ('101',))):
                for s in seeds: L.append(J('C', pl, 'L', cone, 'norm', 25, seed=s))
    elif SET == 'R1':
        for pl in ('ok3_nom', 'ok5_nom', 'ok3_high', 'ok3_low'):
            for hm in (10, 20, 30, 45, 60): L.append(J('R1', pl, 'L', '6', 'rc_%d_60' % hm, 25))
            for hm in (20, 30, 45, 60): L.append(J('R1', pl, 'L', '6', 'rc_%d_60_f' % hm, 25))
            for lr in (40, 25): L.append(J('R1', pl, 'L', '6', 'rc_10_%d' % lr, 25))
    elif SET == 'R0':
        for pl in ('ok3_nom', 'ok5_nom'): L.append(J('R0', pl, 'L', '6', 'rc_10_60', 25))
    elif SET == 'R1B':
        for pl in ('ok3_nom', 'ok5_nom', 'ok3_high', 'ok3_low'):
            for p in ('rc_12_60_f', 'rc_15_60_f', 'rc_15_25_f', 'rc_30_25_f'): L.append(J('R1', pl, 'L', '6', p, 25))
    elif SET == 'R2':
        for pl in ('ok3_nom', 'ok5_nom'):
            for p in ('rc_15_60_f', 'rc_20_60_f'):
                for x in ('1.25', '1.5'): L.append(J('R2', pl, 'L', '6', p, 25, ctotx=x))
                for sd in ('101', '102'): L.append(J('R2', pl, 'L', '6', p, 25, seed=sd))
            L.append(J('R2', pl, 'L', '6', 'rc_10_60_c5', 25))
            for x in ('1.25', '1.5'): L.append(J('R2', pl, 'L', '6', 'rc_10_60_c5', 25, ctotx=x))
    elif SET == 'D':
        for pl, cone, base, st in itertools.product(('ok3_nom', 'ok5_nom'), ('04', '6', '10'), ('norm', 'slow'), (15, 25, 200)): L.append(J('D', pl, 'B', cone, prog_for(base, st), st))
    elif SET == 'E':
        ref = {}
        for r in csv.DictReader(open(os.path.join(os.path.dirname(out), 'rows_A.csv'))):
            ref[(r['plant'], r['cone'], r['prog'], r['start'])] = r['t300']
        for pl, cone in itertools.product(('ok3_nom', 'ok5_nom'), ('04', '6')):
            t3 = ref.get((pl, cone, 'norm', '25'), '')
            L.append(J('E', pl, 'L', cone, 'norm', 25, event='pause10min@500C', env='RX_PAUSE_AT_C=500 RX_PAUSE_S=600'))
            if t3: L.append(J('E', pl, 'L', cone, 'norm', 25, event='lid2min@300C', env='RX_LID_AT_S=%s RX_LID_LEN_S=120 RX_LID_FRAC=0.2' % t3))
            L.append(J('E', pl, 'L', cone, 'norm', 25, event='mains-6pct-2h', env='RX_PWRDROP_AT_S=10800 RX_PWRDROP_X=0.8836 RX_PWRDROP_LEN_S=7200'))
            for z in (2, 0): L.append(J('E', pl, 'L', cone, 'norm', 25, event='tcout3min_z%d' % z, env='RX_FAULT=open RX_FAULT_DUR=180 RX_FAULT_ZONE=%d RX_FAULT_AT=600' % z))
    return L
if __name__ == '__main__':
    js = jobs(); done = set()
    if os.path.exists(out): done = {r['id'] for r in csv.DictReader(open(out))}
    js = [j for j in js if j['id'] not in done]
    if '--first' in sys.argv: js = js[:int(opt('--first', 1))]
    print('rows to run', len(js), flush=True)
    for j in js: peak(j['cone'], j['prog'])
    new = not os.path.exists(out)
    with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as fo:
        w = csv.DictWriter(fo, COLS, extrasaction='ignore')
        if new: w.writeheader()
        for fu in as_completed([ex.submit(run, j) for j in js]):
            r = fu.result(); w.writerow(r); fo.flush()
            print(r['id'], r['state'], r['cause'], r['hours'], r['cone_off'], flush=True)
    print('DONE')
