#!/usr/bin/env python3
"""CANDLE gate. usage: cn_gate.py <exe> <gdir> <set> <out.csv> [workers] [KEY=VAL ...]
sets: fire  whole firings with a candling hold (ids 14 cone 04 60 C/h to 90 C 1 h, 16 cone 10 80 C/h to 120 C 1 h, 2500 cone 6 100 C/h to 93 C 2 h, 2501 cone 6 150 C/h to 82 C 1 h) and without (15 cone 6, 951/952 cone 04 plain ramps)
      fault weld/dead/open (TC fallen out) at true 20/60/90 C on profile 2500, zones, with and without current sensors, stop at 30000 s
columns: state, guard, trip_s, hours, end_s, cone, peakS, trip text"""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, which, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], sys.argv[4]
rest = sys.argv[5:]; W = 3
if rest and rest[0].isdigit(): W = int(rest[0]); rest = rest[1:]
XENV = dict(a.split('=', 1) for a in rest)
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'ok_3z': dict(OWN, RX_VARIANT=3), 'ok3_3z': dict(OWN, RX_VARIANT=5), 'own2_3z': dict(OWN, RX_VARIANT=4), 'nom_3z': dict(RX_PRESET='size_3h_3z', RX_MAX_H=40),
      'large_3z': dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'ok_1z': dict(OWN, RX_VARIANT=3, RX_ONEZONE=1), 'ok3_1z': dict(OWN, RX_VARIANT=5, RX_ONEZONE=1),
      'large_1z': dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'small_3z': dict(RX_PRESET='size_90min_3z', RX_MAX_H=40)}
G3 = {'ok3_3z': [('at', 'at_ok3'), ('B', 'B')], 'own2_3z': [('L', 'L'), ('B', 'B')], 'ok_3z': [('L', 'L'), ('B', 'B')],
      'nom_3z': [('at', 'at_large'), ('B', 'preset_large')], 'large_3z': [('at', 'at_large'), ('B', 'preset_large')], 'small_3z': [('at', 'at_small'), ('B', 'preset_small')],
      'ok_1z': [('L', 'L_oz'), ('B', 'B_oz')], 'ok3_1z': [('L', 'L_oz'), ('B', 'B_oz')], 'large_1z': [('at', 'at_large'), ('B', 'preset_large')]}
jobs = []
if which == 'fire':
    for pl, gs in G3.items():
        for gl, gf in gs:
            for pid in (14, 16, 2500, 2501, 15, 951):
                jobs.append(dict(plant=pl, gains=gl, gfile=gf, pid=pid, ct=0, extra=''))
            jobs.append(dict(plant=pl, gains=gl, gfile=gf, pid=2500, ct=1, extra=''))
elif which == 'fault':
    for pl, gs in G3.items():
        for gl, gf in gs:
            for z in ((0,) if pl.endswith('1z') else (0, 1, 2)):
                for fault, at in (('weld', 20), ('weld', 60), ('weld', 90), ('dead', 60), ('dead', 90), ('open', 60), ('open', 90)):
                    for ct in (0, 1):
                        jobs.append(dict(plant=pl, gains=gl, gfile=gf, pid=2500, ct=ct, extra='RX_FAULT=%s;RX_FAULT_ZONE=%d;RX_FAULT_AT=%d;RX_STOP_AT_S=30000' % (fault, z, at)))
def run(j):
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, j['gfile'] + '.txt'), RX_PROF=str(j['pid']), RX_START_C='20', RX_SEED='5')
    e.update({k: str(v) for k, v in PL[j['plant']].items()})
    if not j['ct']: e['RX_NOCT'] = '1'
    for kv in filter(None, j['extra'].split(';')): k, v = kv.split('=', 1); e[k] = v
    e.update(XENV)
    cwd = tempfile.mkdtemp(prefix='cg_'); r = dict(j)
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    end_s, fin, flt = (int(m.group(1)), int(m.group(3)), int(m.group(4))) if m else (-1, -1, -1)
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M)
    fs = re.search(r"^FINSHORT ([^(]*)\(finished short, no trip\)", t, re.M)
    if 'START REFUSED' in t: st = 'REFUSED'
    elif flt == 1 and tr: st = 'FAULT'
    elif flt == 1: st = 'FAULT?'
    elif fin == 1 and fs: st = 'SHORT'
    elif fin == 1: st = 'DONE'
    elif fin == 0: st = 'RUNNING'
    else: st = 'ERR'
    r['state'] = st; r['end_s'] = end_s; r['hours'] = '%.3f' % (end_s / 3600) if end_s >= 0 else ''
    r['guard'], r['trip_s'] = (tr.group(4), tr.group(1)) if tr and st.startswith('FAULT') else ('', '')
    c = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    r['cone'] = '/'.join(c.group(1, 2, 3)) if c else ''; r['peakS'] = '/'.join(c.group(4, 5, 6)) if c else ''
    return r
with ThreadPoolExecutor(W) as ex: rs = list(ex.map(run, jobs))
keys = list(rs[0].keys())
with open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, keys); w.writeheader(); w.writerows(rs)
print('done', len(rs))
