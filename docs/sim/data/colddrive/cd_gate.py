#!/usr/bin/env python3
"""COLDDRIVE gate runner. usage: cd_gate.py <exe> <gdir> <set> <out.csv> [workers] [KEY=VAL ...]
sets: healthy  (whole firings: ids 101 111 121 and cone 6 first ramp 40/60/150/250 = 340 360 350 325; plants ok3_3z ok2 ok_3z nom large 1z; no sensor and with sensor)
      weld     (relay welded / element dead / weak element at reading points, one zone, cone 6 h10, found-time compare)
columns: state (DONE / SHORT / FAULT / REFUSED / RUNNING), guard, trip_s, hours, end_s, cone (bot/mid/top), peakS."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, which, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], sys.argv[4]
rest = sys.argv[5:]; W = 3
if rest and rest[0].isdigit(): W = int(rest[0]); rest = rest[1:]
XENV = dict(a.split('=', 1) for a in rest)
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'ok_3z': dict(OWN, RX_VARIANT=3), 'ok3_3z': dict(OWN, RX_VARIANT=5), 'own2_3z': dict(OWN, RX_VARIANT=4), 'nom_3z': dict(RX_PRESET='size_3h_3z', RX_MAX_H=40),
      'large_3z': dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'ok_1z': dict(OWN, RX_VARIANT=3, RX_ONEZONE=1), 'ok3_1z': dict(OWN, RX_VARIANT=5, RX_ONEZONE=1), 'large_1z': dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40)}
G3 = {'ok3_3z': [('at', 'at_ok3', 0), ('B', 'B', 0), ('L', 'L', 0)], 'own2_3z': [('L', 'L', 0), ('B', 'B', 0)], 'ok_3z': [('L', 'L', 0), ('B', 'B', 0)],
      'nom_3z': [('at', 'at_large', 0), ('B', 'preset_large', 0)], 'large_3z': [('at', 'at_large', 0), ('B', 'preset_large', 0)],
      'ok_1z': [('L', 'L_oz', 0), ('B', 'B_oz', 0)], 'ok3_1z': [('L', 'L_oz', 0), ('B', 'B_oz', 0)], 'large_1z': [('at', 'at_large', 1), ('B', 'preset_large', 0)]}
jobs = []
PROFS = [('c04', 101, 20), ('c6', 111, 20), ('c10', 121, 20), ('r60', 360, 20), ('r150', 350, 20), ('r250', 325, 20)]
if which == 'healthy':
    for pl, gs in G3.items():
        for gl, gf, nm in gs:
            for pn, pid, st in PROFS:
                for ct in (0, 1):
                    if ct and pn not in ('c6', 'r250', 'c10'): continue
                    jobs.append(dict(plant=pl, gains=gl, gfile=gf, nm=nm, prof=pn, pid=pid, start=st, ct=ct, extra=''))
            for st in (5, 60):
                jobs.append(dict(plant=pl, gains=gl, gfile=gf, nm=nm, prof='c6', pid=111, start=st, ct=0, extra=''))
elif which == 'weld':
    for pl, gs in G3.items():
        for gl, gf, nm in gs:
            for z in ((0,) if pl.endswith('1z') else (0, 1, 2)):
                for fault, at in (('weld', 100), ('weld', 300), ('dead', 300), ('dead', 700), ('weak', 100)):
                    ex = 'RX_FAULT=%s;RX_FAULT_ZONE=%d;RX_FAULT_AT=%d' % (fault, z, at)
                    if fault == 'weak': ex = 'RX_FAULT=weak;RX_FAULT_ZONE=%d;RX_FAULT_FRAC=0.5;RX_FAULT_AT=%d' % (z, at)
                    jobs.append(dict(plant=pl, gains=gl, gfile=gf, nm=nm, prof='c6', pid=111, start=20, ct=0, extra=ex))
def run(j):
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, j['gfile'] + '.txt'), RX_PROF=str(j['pid']), RX_START_C=str(j['start']), RX_SEED='5')
    e.update({k: str(v) for k, v in PL[j['plant']].items()})
    if j['nm']: e['RX_NOMODEL'] = str(j['nm'])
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
    r['state'] = st; r['end_s'] = end_s; r['hours'] = '%.2f' % (end_s / 3600) if end_s >= 0 else ''
    r['guard'], r['trip_s'] = (tr.group(4), tr.group(1)) if tr and st.startswith('FAULT') else ('', '')
    c = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    r['cone'] = '/'.join(c.group(1, 2, 3)) if c else ''; r['peakS'] = '/'.join(c.group(4, 5, 6)) if c else ''
    return r
with ThreadPoolExecutor(W) as ex: rs = list(ex.map(run, jobs))
keys = list(rs[0].keys())
with open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, keys); w.writeheader(); w.writerows(rs)
print('done', len(rs))
