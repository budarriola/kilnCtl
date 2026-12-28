#!/usr/bin/env python3
"""hc_gate.py <exe> <out.csv> --set ord|plants|weld [--workers 5] [--env K=V] : HOLDCAP gate rows (host simulation only, no kiln).
Rows: ownerkiln3 ordinary autotune results (ord), the other plants with the stored L / preset gains (plants), a late middle-relay weld (weld).
Every row fires the real executor with the peak lowered for the hold so that the plan is exactly the cone (hc_run.PEAK). Resumes."""
import sys, os, re, csv, subprocess, tempfile, shutil, json, importlib.util
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("hc_run", os.path.join(HERE, "hc_run.py")); H = importlib.util.module_from_spec(spec); spec.loader.exec_module(H)
exe, out = os.path.abspath(sys.argv[1]), sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 5)); SET = opt('--set', 'ord'); G = opt('--gains', os.path.join(HERE, 'g')); WORK = os.path.join(HERE, 'gw'); os.makedirs(WORK, exist_ok=True)
A1 = os.environ.get('HC_ROWS', 'C:/wt/midcurve_out/run/a1')
EXTRA = {}
for i, a in enumerate(sys.argv):
    if a == '--env': k, v = sys.argv[i + 1].split('=', 1); EXTRA[k] = v
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'),
      'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt'),
      'ok2_wt85': (dict(OK, RX_VARIANT='4', RX_WEAK_FRAC='0.85', RX_WEAK_ZONE='2'), 'L.txt'), 'large_wt85': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_WEAK_FRAC='0.85', RX_WEAK_ZONE='2'), 'preset_large.txt'),
      'ok3_1z': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt')}
CON = {'04': 14, '6': 15, '10': 16}
def rxz_of(path): return [l for l in open(path).read().splitlines() if not l.startswith('RXPROF')]
def gfile(tag, rxz, cone, hold):
    keep = [l for l in open(H.A.GAINS_L).read().splitlines() if l.startswith('RXPROF') and int(l.split()[1]) not in (14, 15, 16)]
    f = os.path.join(WORK, 'g_%s_%s_%d.txt' % (re.sub(r'[^\w.-]', '_', tag), cone, hold))
    if not os.path.exists(f):
        open(f, 'w', newline='\n').write('\n'.join(rxz + keep + [H.prof_line(cone, hold)]) + '\n')
        o = subprocess.run([exe], env=dict(os.environ, RX_FILE=f, RX_PROF=str(CON[cone]), RX_PLANF_CALC='1', RX_VARIANT='5'), capture_output=True, text=True).stdout
        m = re.search(r'PLANF xc \d+ planf ([\d.]+)', o)
        if m: open(f, 'w', newline='\n').write('\n'.join(rxz + keep + [H.prof_line(cone, hold, float(m.group(1)))]) + '\n')
    return f
def jobs():
    if SET == 'ord':
        rows = {}
        for rf in ('at_rows.jsonl', 'at_rows_1000.jsonl'):
            for l in open(os.path.join(A1, rf)):
                d = json.loads(l)
                if d.get('class') in ('result', 'saveable on request') and d.get('gains_ok') and d['level'] in ('default', '5', '018', '022') and (d['level'] in ('default', '5') or d['seed'] == 0): rows[d['key']] = d
        for k, d in rows.items():
            wide = d['level'] in ('default', '5')
            for cone, holds, vars_ in (('04', (0, 30, 180), (0, 1)), ('6', (0, 10, 30, 60, 180), (0, 1, 2) if wide else (0,)), ('10', (10, 60), (0,))):
                for h in holds:
                    for v in vars_: yield dict(row=k, plant='ok3', gains=gfile(k, d['rxz'], cone, h), cone=cone, hold=h, pwr='1.0', var=v, fault='')
    elif SET == 'plants':
        for pl, (env, gf) in PL.items():
            for cone, hl, pw in (('04', (0, 10, 30, 60, 180), ('1.0', '0.9')), ('6', (0, 10, 30, 60, 180), ('1.0', '0.95', '0.9')), ('10', (10,), ('1.0',))):
                for h in hl:
                    for pwr in pw:
                        yield dict(row=pl, plant=pl, gains=gfile(pl + '_' + gf, rxz_of(os.path.join(G, gf)), cone, h), cone=cone, hold=h, pwr=pwr, var=0, fault='')
    elif SET == 'weld':
        rows = {}
        for rf in ('at_rows.jsonl', 'at_rows_1000.jsonl'):
            for l in open(os.path.join(A1, rf)):
                d = json.loads(l)
                if d.get('gains_ok') and d['key'] in ('base|cold|default|0|nom', 'base|cold|default|2|nom', 't1000|cold|default|1|nom', 'base|cold|5|1|nom'): rows[d['key']] = d
        for k, d in rows.items():
            for h in (30, 60):
                for at in (1050, 1100, 1150, 1170):
                    for v in (0, 1, 2): yield dict(row=k, plant='ok3', gains=gfile(k, d['rxz'], '6', h), cone='6', hold=h, pwr='1.0', var=v, fault='weld:%d' % at)
def keyof(j): return '|'.join(str(j[k]) for k in ('row', 'cone', 'hold', 'pwr', 'var', 'fault'))
def run(j):
    env = dict(PL[j['plant']][0]); e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CON[j['cone']]), RX_FILE=j['gains'])
    for k in list(e):
        if k.startswith('RX_FAULT') or k in ('RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_WEAK_FRAC', 'RX_WEAK_ZONE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_START_C', 'RX_SUPPLY_AMP', 'RX_SUPPLY_SEED'): e.pop(k)
    e.update(env); e.update(H.A.FIRE_VARS[j['var']])
    if j['pwr'] != '1.0': e['RX_PWR_X'] = j['pwr']
    if j['fault']:
        fl, at = j['fault'].split(':'); e.update(RX_FAULT=fl, RX_FAULT_ZONE='1', RX_FAULT_AT=at)
    e.update(EXTRA)
    cwd = tempfile.mkdtemp(prefix='hc_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(j); r['key'] = keyof(j)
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
    wz = re.search(r"^WZR reason (\d)", t, re.M); r['wzr'] = wz.group(1) if wz else ''
    r['inj'] = 1 if re.search(r'^FAULT injected at', t, re.M) else 0
    return r
js = list(jobs())
COLS = ['key', 'row', 'plant', 'cone', 'hold', 'pwr', 'var', 'fault', 'state', 'detail', 'trip_h', 'trip_zone', 'end_h', 'cones', 'peak', 'wzr', 'inj']
done = set(r['key'] for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
js = [j for j in js if keyof(j) not in done]; print('rows', len(js), 'to run,', len(done), 'done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
