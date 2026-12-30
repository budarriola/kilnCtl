#!/usr/bin/env python3
"""COLDDRIVE runner. usage: cd_run.py <exe> <gdir> <mode> <out.csv> [workers] [KEY=VAL ...]   (trailing KEY=VAL go into every run's environment, e.g. the prototype switches)
mode survey: first two hours, CT on, one plain ramp (ids 940 960 1050 1150), per row max (node - plan) and (reading - plan) over the first 30 min / 2 h / the time the reading is under 200 C.
mode full:   whole firing of the cone 6 hold 10 profile with first ramp 40/60/150/250 (ids 340 360 350 325), no current sensor: trips, finish time, cone error."""
import sys, os, re, csv, subprocess, tempfile, shutil, itertools
from concurrent.futures import ThreadPoolExecutor
exe, G, mode, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3], sys.argv[4]
rest = sys.argv[5:]; W = 3
if rest and rest[0].isdigit(): W = int(rest[0]); rest = rest[1:]
XENV = dict(a.split('=', 1) for a in rest)
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'ok_3z': dict(OWN, RX_VARIANT=3), 'ok3_3z': dict(OWN, RX_VARIANT=5), 'own2_3z': dict(OWN, RX_VARIANT=4), 'nom_3z': dict(RX_PRESET='size_3h_3z', RX_MAX_H=40),
      'large_3z': dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'ok_1z': dict(OWN, RX_VARIANT=3, RX_ONEZONE=1), 'ok3_1z': dict(OWN, RX_VARIANT=5, RX_ONEZONE=1), 'large_1z': dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40)}
# (plant, gains label, gains file, nomodel mask)
GS = []
for p in ('ok3_3z',): GS += [(p, 'at', 'at_ok3', 0), (p, 'at_nomodel', 'at_ok3', 7), (p, 'L', 'L', 0), (p, 'B', 'B', 0)]
for p in ('ok_3z', 'own2_3z'): GS += [(p, 'L', 'L', 0), (p, 'L_nomodel', 'L', 7), (p, 'B', 'B', 0)]
for p in ('nom_3z', 'large_3z'): GS += [(p, 'at', 'at_large', 0), (p, 'at_nomodel', 'at_large', 7), (p, 'B', 'preset_large', 0)]
for p in ('ok_1z', 'ok3_1z'): GS += [(p, 'L', 'L_oz', 0), (p, 'L_nomodel', 'L_oz', 1), (p, 'B', 'B_oz', 0)]
GS += [('large_1z', 'at', 'at_large', 0), ('large_1z', 'at_nomodel', 'at_large', 1), ('large_1z', 'B', 'preset_large', 0)]
SURV = {40: 940, 60: 960, 150: 1050, 250: 1150}; FULL = {40: 340, 60: 360, 150: 350, 250: 325}
jobs = []
for (p, gl, gf, nm) in GS:
    for rate in (40, 60, 150, 250):
        for st in (5, 20, 60):
            for lag in (60, 0):
                jobs.append(dict(plant=p, gains=gl, gfile=gf, nm=nm, rate=rate, start=st, sheath=lag))
if mode == 'full': jobs = [j for j in jobs if j['start'] == 20 and j['sheath'] == 0 or (j['rate'] == 150 and j['start'] in (5, 60))]
if os.environ.get('CD_SUB'): jobs = [j for j in jobs if j['sheath'] == int(os.environ['CD_SUB']) and (j['start'] == 20 or (j['rate'] == 150 and j['start'] in (5, 60)))]
def run(j):
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, j['gfile'] + '.txt'), RX_START_C=str(j['start']), RX_SEED='5')
    e.update({k: str(v) for k, v in PL[j['plant']].items()})
    if j['nm']: e['RX_NOMODEL'] = str(j['nm'])
    e['RX_SHEATH_S'] = str(j['sheath'])
    cwd = tempfile.mkdtemp(prefix='cd_'); r = dict(j)
    try:
        if mode == 'survey':
            e.update(RX_PROF=str(SURV[j['rate']]), RX_STOP_AT_S='7200', RX_MAX_H='2', RX_TRACE3=os.path.join(cwd, 't.csv'))
        else:
            e.update(RX_PROF=str(FULL[j['rate']]), RX_NOCT='1')
        e.update(XENV)
        t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3500).stdout
        tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M)
        r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
        if mode == 'survey':
            mx = {}
            for row in csv.DictReader(open(os.path.join(cwd, 't.csv'))):
                tt = int(row['t']); rd = float(row['reading']); nd = float(row['node']); sp = float(row['sp'])
                for key, lim in (('a30', 1800), ('a2h', 7200)):
                    if tt <= lim:
                        for nme, v in (('node', nd - sp), ('read', rd - sp)):
                            k = nme + '_' + key
                            if v > mx.get(k, -999): mx[k] = v
                if rd < 200 and tt > 0:
                    v = nd - sp
                    if v > mx.get('node_c200', -999): mx['node_c200'] = v
                    if tt > 300 and (rd - sp) > mx.get('read_c200', -999): mx['read_c200'] = rd - sp
            for k, v in mx.items(): r[k] = '%.1f' % v
        else:
            m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
            r['end_s'] = m.group(1) if m else -1; r['hours'] = m.group(2) if m else ''; r['fin'] = m.group(3) if m else ''
            c = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M); r['cone'] = '/'.join(c.groups()) if c else ''
            r['refused'] = int('START REFUSED' in t)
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
