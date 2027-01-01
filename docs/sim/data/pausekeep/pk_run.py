#!/usr/bin/env python3
"""PAUSEKEEP matrix runner (docs/sim/PAUSEKEEP_STUDY.md): one sim_realexec firing per row, real executor, host simulation only.
usage: pk_run.py <exe> <gains dir g> <out.csv> <workers> <set> [KEY=VAL ...]   (KEY=VAL go into every row)
sets: grid (pauses 1,5,15,30 min at 600,1000,peak-60,peak-15,hold + no pause), kp02 (same, Kp 0.02), rep (pause every 20 min), fault (real fault after a pause).
Resumable: rows already in out.csv are skipped. Gains files for Kp 0.02: g/kp02/ (made on first use from g/ by replacing every 'kp <x>')."""
import sys, os, re, csv, subprocess, tempfile, shutil, threading
from concurrent.futures import ThreadPoolExecutor
exe, G, out, W, SET = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], int(sys.argv[4]), sys.argv[5]
XENV = dict(a.split('=', 1) for a in sys.argv[6:])
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
# name: (env, gains file with model, gains file without model)
PL = {
 'ok3_3z': (dict(OWN, RX_VARIANT='5'), 'L.txt', 'Ln.txt'), 'ok3_1z': (dict(OWN, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt', 'Ln_oz.txt'),
 'ok2_3z': (dict(OWN, RX_VARIANT='4'), 'L.txt', 'Ln.txt'), 'ok2_1z': (dict(OWN, RX_VARIANT='4', RX_ONEZONE='1'), 'L_oz.txt', 'Ln_oz.txt'),
 'large_3z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt', None), 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1'), 'preset_large.txt', None),
 'small_3z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt', None), 'small_1z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24', RX_ONEZONE='1'), 'preset_small.txt', None),
 'nom_3z': (dict(RX_PRESET='size_3h_3z', RX_MAX_H='40'), 'preset_large.txt', None)}
CONE = {'04': (14, 1057), '6': (15, 1213), '10': (16, 1276)}
def levels(cone):
    pk = CONE[cone][1]; return ['600', '1000', str(pk - 60), str(pk - 15), 'hold']
def mkkp(G):
    d = os.path.join(G, 'kp02')
    if not os.path.isdir(d):
        os.makedirs(d, exist_ok=True)
        for f in os.listdir(G):
            if f.endswith('.txt'):
                s = open(os.path.join(G, f), 'rb').read().decode('latin1')
                open(os.path.join(d, f), 'wb').write(re.sub(r'(RXZ \d+ kp) [0-9.eE+-]+', r'\1 0.02', s).encode('latin1'))
    return d
rows = []
def add(pl, model, cone, gains, lv='none', d=0, **env): rows.append(dict(plant=pl, model=model, cone=cone, gains=gains, level=lv, pause=d, env=env))
def plants_for(gains):
    for pl, (e, fm, fn) in PL.items():
        yield pl, 1
        if fn: yield pl, 0
if SET in ('grid', 'kp02', 'light'):
    # grid: the reduced study matrix. cone 6 on every plant, cone 04 and 10 on the plants marked C3; durations 1, 5, 30 min (15 min for 1000 C and peak-60 only);
    # light = ok3/small plants only (fast); PK_PLANTS / PK_CONES restrict further.
    g = 'kp02' if SET == 'kp02' else 'def'
    C3 = ('ok3_3z', 'ok3_1z', 'small_3z', 'large_1z')
    only = os.environ.get('PK_PLANTS'); conesx = os.environ.get('PK_CONES')
    for pl, mo in plants_for(g):
        if only and pl not in only.split(','): continue
        if SET == 'kp02' and pl not in ('large_3z', 'large_1z', 'nom_3z', 'ok3_1z', 'small_3z'): continue
        if SET == 'light' and pl not in ('ok3_3z', 'ok3_1z', 'small_3z', 'small_1z'): continue
        for cone in (conesx.split(',') if conesx else (['04', '6', '10'] if (pl in C3 and SET != 'kp02') else ['6'])):
            add(pl, mo, cone, g)
            for lv in levels(cone):
                for d in (60, 300, 1800) + ((900,) if lv in ('1000', str(CONE[cone][1] - 60)) else ()): add(pl, mo, cone, g, lv, d)
elif SET == 'key':   # the three rows of the problem statement, plus neighbours
    add('small_3z', 1, '10', 'def', '600', 60); add('small_3z', 1, '10', 'def'); add('ok3_1z', 0, '6', 'def', '1153', 300); add('ok3_1z', 0, '6', 'def')
    add('ok3_1z', 1, '6', 'def', '1153', 300); add('large_3z', 1, '6', 'kp02', '1200', 1800); add('large_3z', 1, '6', 'kp02'); add('large_1z', 1, '6', 'kp02', '1200', 1800); add('large_1z', 1, '6', 'kp02')
elif SET in ('gap', 'kp02hi'):   # the plants and cones the first study left out
    for pl, mo in plants_for('def'):
        if SET == 'kp02hi' and pl not in ('large_1z', 'large_3z'): continue
        if SET == 'gap' and pl not in ('ok2_3z', 'ok2_1z', 'large_3z', 'small_1z', 'nom_3z'): continue
        for cone in ('04', '10'):
            g = 'kp02' if SET == 'kp02hi' else 'def'
            add(pl, mo, cone, g)
            for lv in levels(cone):
                for d in (60, 300, 1800): add(pl, mo, cone, g, lv, d)
elif SET == 'sel':   # rows from the keys in file PK_KEYS (one per line, the key of a grid row)
    for ln in open(os.environ['PK_KEYS']):
        k = ln.strip().split('|')
        if len(k) < 6: continue
        add(k[0], int(k[1][1:]), k[2][1:], k[3], k[4], int(k[5]))
elif SET == 'rep':   # a pause every 20 minutes (RX_PAUSE_N pauses, gap 1200 s after the last resume)
    for pl in ('ok3_3z', 'ok3_1z', 'large_3z', 'large_1z', 'small_3z'):
        for cone in ('04', '6'):
            for lv in ('600', '1000', str(CONE[cone][1] - 60)):
                for d in (60, 300): add(pl, 1, cone, 'def', lv, d, RX_PAUSE_N='5', RX_PAUSE_GAP_S='1200')
elif SET == 'fault':   # a real fault injected 30 s after the pause starts (RX_PAUSE_AFTER_FAULT_S), found within 10 min of the resume
    for pl in ('ok3_3z', 'ok3_1z', 'large_3z', 'large_1z'):
        for mo in (1, 0):
            if mo == 0 and not PL[pl][2]: continue
            for fl in ('dead', 'weld', 'pulled', 'detached', 'frozen', 'slide03', 'step15', 'step40'):
                for d in (300,):
                    for ct in (1, 0): add(pl, mo, '6', 'def', '1000', d, FAULT=fl, CT=str(ct))
def key(r): return '|'.join([r['plant'], 'm%d' % r['model'], 'c' + r['cone'], r['gains'], r['level'], str(r['pause'])] + ['%s=%s' % kv for kv in sorted(r['env'].items())])
def run(r):
    env0, fm, fn = PL[r['plant']]
    gd = G if r['gains'] == 'def' else mkkp(G)
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[r['cone']][0]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_PAUSE') or k in ('RX_NOCT',): e.pop(k)
    e.update(env0); e['RX_FILE'] = os.path.join(gd, fm if r['model'] else fn); e.update(XENV)
    ev = dict(r['env'])
    ct = ev.pop('CT', '1'); fl = ev.pop('FAULT', '')
    if ct == '0': e['RX_NOCT'] = '1'
    if fl:
        lvl = r['level']
        z = '0' if 'RX_ONEZONE' in env0 else '1'
        if fl.startswith('step'): e['RX_FAULT'] = 'tcstep'; e['RX_STEP_C'] = '-' + fl[4:]
        elif fl == 'slide03': e['RX_FAULT'] = 'slide'; e['RX_SLIDE_CPM'] = '0.3'
        else: e['RX_FAULT'] = fl
        e['RX_FAULT_ZONE'] = z; e['RX_FAULT_AT'] = lvl; e['RX_PAUSE_AFTER_FAULT_S'] = '30'
    e.update(ev)
    if r['level'] != 'none':
        e['RX_PAUSE_S'] = str(r['pause'])
        if fl: pass
        elif r['level'] == 'hold': e['RX_PAUSE_HOLD'] = '1'; e['RX_PAUSE_DELAY_S'] = '120'
        else: e['RX_PAUSE_AT_C'] = r['level']
    cwd = tempfile.mkdtemp(prefix='pk_')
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
    pt = re.search(r"PAUSEG4 pause t (\d+)", t); rt = re.search(r"PAUSEG4 resume t (\d+)", t)
    return dict(key=key(r), state=st, detail=det, end_h=m.group(2) if m else '', cones='/'.join(rr.groups()) if rr else '', pause_t=pt.group(1) if pt else '', resume_t=rt.group(1) if rt else '')
done = set()
if os.path.exists(out): done = set(x['key'] for x in csv.DictReader(open(out)))
todo = [r for r in rows if key(r) not in done]
print('rows', len(rows), 'todo', len(todo), flush=True)
new = not os.path.exists(out)
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as fh:
    w = csv.DictWriter(fh, ['key', 'state', 'detail', 'end_h', 'cones', 'pause_t', 'resume_t'])
    if new: w.writeheader()
    for res in ex.map(run, todo): w.writerow(res); fh.flush()
print('done', len(todo))
