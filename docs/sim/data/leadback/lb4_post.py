#!/usr/bin/env python3
"""lb4_post.py <exe> <gains dir> <out.csv> [workers] : LEADBACK round 3 review: faults injected 0.5, 3 and 7 h after the deferral (the 270-row set of the review).
Configs: ownerkiln3 (variant 5) cone 6 at 90 % power, cone 10 at 100 % and 95 %. Per config the deferral second is read from the sim's 'LBDEFER t <s>' line of the healthy row; then 10 fault types x zones 0,1,2 x 3 delays = 270 rows,
each timed with RX_FAULT_T = deferral + delay. Types: detached, 30 C drop (tcstep -30), 15 C drop (tcstep -15), slides 0.3 / 0.2 / 0.1 / 0.05 C/min, dead element, frozen, a 60 s open reading. Columns as lb3_post.py."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
W = int(sys.argv[4]) if len(sys.argv) > 4 else 4
CFG = (('c6p90', '15', '0.9'), ('c10p100', '16', '1.0'), ('c10p95', '16', '0.95'))
FT = ('detached', 'drop30', 'drop15', 'slide03', 'slide02', 'slide01', 'slide005', 'dead', 'frozen', 'open60')
if os.environ.get('LB4_FT'): FT = tuple(os.environ['LB4_FT'].split(','))   # only these fault types (a re-run of some rows)
def env(prof, pwr):
    e = dict(os.environ, RX_QUIET='', RX_PROF=prof, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_VARIANT='5', RX_FILE=os.path.join(G, 'L.txt'))
    e.pop('RX_QUIET')
    for k in list(e):
        if k.startswith('RX_FAULT') or k in ('RX_STEP_C', 'RX_SLIDE_CPM', 'RX_PWR_X', 'RX_FAULT_DUR'): e.pop(k)
    if pwr != '1.0': e['RX_PWR_X'] = pwr
    return e
def sim(e):
    cwd = tempfile.mkdtemp(prefix='lb4_')
    try: return subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    finally: shutil.rmtree(cwd, ignore_errors=True)
defer = {}
for name, prof, pwr in CFG:
    m = re.search(r'^LBDEFER t (\d+) s', sim(env(prof, pwr)), re.M)
    defer[name] = int(m.group(1)) if m else None
    print('deferral', name, defer[name], flush=True)
jobs = [(n, p, w, ft, z, d) for (n, p, w) in CFG if defer[n] for ft in FT for z in (0, 1, 2) for d in (0.5, 3.0, 7.0)]
def run(j):
    name, prof, pwr, ft, zn, dl = j
    e = env(prof, pwr); e.update(RX_FAULT_ZONE=str(zn), RX_FAULT_T=str(int(defer[name] + dl * 3600)))
    if ft.startswith('slide'): e.update(RX_FAULT='slide', RX_SLIDE_CPM={'slide03': '0.3', 'slide02': '0.2', 'slide01': '0.1', 'slide005': '0.05'}[ft])
    elif ft.startswith('drop'): e.update(RX_FAULT='tcstep', RX_STEP_C='-' + ft[4:])
    elif ft == 'open60': e.update(RX_FAULT='open', RX_FAULT_DUR='60')
    else: e['RX_FAULT'] = ft
    e['RX_QUIET'] = '1'
    t = sim(e)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    st = 'FINSHORT' if fs else 'FAULT' if flt == 1 else 'FINISHED' if fin == 1 else 'UNFINISHED' if m else 'NORESULT'
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    return dict(key='%s_%s_z%d_d%.1f' % (name, ft, zn, dl), state=st, detail=(tr.group(4) if tr and st == 'FAULT' else ''), trip_h=(tr.group(2) if tr and st == 'FAULT' else ''), end_h=m.group(2) if m else '',
                cones='/'.join(rr.group(i) for i in (1, 2, 3)) if rr else '', peak='/'.join(rr.group(i) for i in (4, 5, 6)) if rr else '', inj=1 if re.search(r'^FAULT injected at', t, re.M) else 0)
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, ['key', 'state', 'detail', 'trip_h', 'end_h', 'cones', 'peak', 'inj'])
    w.writeheader()
    for r in ex.map(run, jobs): w.writerow(r); f.flush()
