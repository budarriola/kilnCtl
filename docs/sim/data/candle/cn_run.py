#!/usr/bin/env python3
"""CANDLE runner. usage: cn_run.py <exe> <gdir> <out.csv> <workers> <set> [KEY=VAL ...]
set: m (main matrix) / s (small subset) / c (comparison 120,600). trailing KEY=VAL go into every run's environment."""
import sys, os, re, csv, json, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out, W, SET = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], int(sys.argv[4]), sys.argv[5]
XENV = dict(a.split('=', 1) for a in sys.argv[6:])
IDS = json.load(open(os.path.join(G, 'ids.json')))
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'ok_3z': dict(OWN, RX_VARIANT=3), 'ok3_3z': dict(OWN, RX_VARIANT=5), 'own2_3z': dict(OWN, RX_VARIANT=4), 'nom_3z': dict(RX_PRESET='size_3h_3z', RX_MAX_H=40),
      'large_3z': dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'ok_1z': dict(OWN, RX_VARIANT=3, RX_ONEZONE=1), 'ok3_1z': dict(OWN, RX_VARIANT=5, RX_ONEZONE=1),
      'large_1z': dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'small_3z': dict(RX_PRESET='size_90min_3z', RX_MAX_H=40)}
GS = [('ok3_3z', 'at', 'at_ok3'), ('ok3_3z', 'B', 'B'), ('ok_3z', 'L', 'L'), ('ok_3z', 'B', 'B'), ('own2_3z', 'L', 'L'), ('own2_3z', 'B', 'B'),
      ('ok_1z', 'L', 'L_oz'), ('ok_1z', 'B', 'B_oz'), ('ok3_1z', 'L', 'L_oz'), ('ok3_1z', 'B', 'B_oz'),
      ('nom_3z', 'at', 'at_large'), ('nom_3z', 'B', 'preset_large'), ('large_3z', 'at', 'at_large'), ('large_3z', 'B', 'preset_large'),
      ('large_1z', 'at', 'at_large'), ('large_1z', 'B', 'preset_large'), ('small_3z', 'at', 'at_small'), ('small_3z', 'B', 'preset_small')]
jobs = []
def add(p, gl, gf, r, h, m, st):
    jobs.append(dict(plant=p, gains=gl, gfile=gf, rate=r, H=h, mins=m, start=st))
if SET == 'm':    # rate x H(82,93,105) x hold 1h, start 20 and 5
    for (p, gl, gf) in GS:
        for r in (30, 60, 100, 150):
            for h in (82, 93, 105):
                for st in (20, 5): add(p, gl, gf, r, h, 60, st)
elif SET == 'h':  # hold lengths 2,4,8 h at start 20
    for (p, gl, gf) in GS:
        for r in (30, 150):
            for h in (82, 93, 105):
                for m in (120, 240, 480): add(p, gl, gf, r, h, m, 20)
elif SET == 'h2':
    for (p, gl, gf) in GS:
        for h in (82, 93): add(p, gl, gf, 150, h, 480, 20)
elif SET == 'c':  # comparison holds
    for (p, gl, gf) in GS:
        for r in (30, 60, 100, 150):
            for h in (120, 600):
                for st in (20,): add(p, gl, gf, r, h, 60, st)
elif SET == 'q':
    add('ok3_3z', 'at', 'at_ok3', 150, 93, 60, 20)
if os.environ.get('CN_ONLY'): jobs = [j for j in jobs if re.search(os.environ['CN_ONLY'], '%s %s' % (j['plant'], j['gains']))]
Q = ('reading', 'node', 'elem', 'ware')
def run(j):
    pid = IDS['%d,%d,%d' % (j['rate'], j['H'], j['mins'])]
    ideal = (j['H'] - j['start']) / j['rate'] * 3600.0
    stop = int(ideal + j['mins'] * 60 + 1800 + 1500)
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, j['gfile'] + '.txt'), RX_START_C=str(j['start']), RX_SEED='5', RX_PROF=str(pid), RX_STOP_AT_S=str(stop), RX_MAX_H=str(stop // 3600 + 2))
    e.update({k: str(v) for k, v in PL[j['plant']].items() if k != 'RX_MAX_H'})
    e['RX_SHEATH_S'] = '60'
    cwd = tempfile.mkdtemp(prefix='cn_'); r = dict(j); r['ideal_s'] = int(ideal)
    e['RX_TRACE3'] = os.path.join(cwd, 't.csv'); e.update(XENV)
    try:
        t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500).stdout
        tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M)
        r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
        if 'START REFUSED' in t: r['trip'] = 'REFUSED'
        H = j['H']; st = {}
        for row in csv.DictReader(open(os.path.join(cwd, 't.csv'))):
            z = int(row['z']); tt = int(row['t']); sp = float(row['sp'])
            s = st.setdefault(z, dict(mx={q: -999.0 for q in Q}, ab={q: 0 for q in Q}, arr=None, minu=999.0, reached=False, done=False, peak_t={}))
            v = dict(reading=float(row['reading']), node=float(row['node']), elem=float(row['elem']), ware=float(row['ware']))
            if tt == 0: continue
            if sp >= H - 0.5: s['reached'] = True
            if s['reached'] and sp > H + 0.5: s['done'] = True
            if s['done']: continue
            for q in Q:
                if v[q] > s['mx'][q]: s['mx'][q] = v[q]; s['peak_t'][q] = tt
                if v[q] > 100.0 and not s['done']: s['ab'][q] += 1
            if s['arr'] is None and v['reading'] >= H - 4.0: s['arr'] = tt
            if s['arr'] is not None and not s['done'] and v['reading'] - H < s['minu']: s['minu'] = v['reading'] - H
        for z, s in sorted(st.items()):
            for q in Q: r['z%d_max_%s' % (z, q)] = '%.1f' % (s['mx'][q] - H)
            for q in Q: r['z%d_ab100_%s' % (z, q)] = s['ab'][q]
            r['z%d_arr' % z] = '' if s['arr'] is None else s['arr'] - int(ideal)
            r['z%d_under' % z] = '' if s['minu'] > 900 else '%.1f' % s['minu']
            r['z%d_peak_t' % z] = s['peak_t'].get('node', '')
    except Exception as ex: r['trip'] = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return r
with ThreadPoolExecutor(W) as ex: rs = list(ex.map(run, jobs))
keys = []
for r in rs:
    for k in r:
        if k not in keys: keys.append(k)
with open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, keys); w.writeheader(); w.writerows(rs)
print('done', len(rs))
