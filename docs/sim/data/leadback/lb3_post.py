#!/usr/bin/env python3
"""lb3_post.py <exe> <gains dir> <out.csv> : faults injected AFTER a deferral could have happened (round 3): ownerkiln3 (variant 5) cone 10 and cone 6 at 90 %, no slip, the fault injected on zone 0 or 2 when the true reading first reaches AT C
(RX_FAULT_AT). One row per fault type x zone x AT. Columns as lb_run.py."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
W = int(sys.argv[4]) if len(sys.argv) > 4 else 4
jobs = []
for cone, prof, pwr, ats in (('10', '16', '1.0', (1100, 1150, 1200)), ('6', '15', '0.9', (1050, 1085, 1110))):
    for fl in ('dead', 'frozen', 'slide03', 'slide01', 'detached', 'pulled', 'weld'):
        for zn in (0, 2):
            for at in ats: jobs.append((cone, prof, pwr, fl, zn, at))
def run(j):
    cone, prof, pwr, fl, zn, at = j
    e = dict(os.environ, RX_QUIET='1', RX_PROF=prof, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_VARIANT='5', RX_FILE=os.path.join(G, 'L.txt'), RX_FAULT_ZONE=str(zn), RX_FAULT_AT=str(at))
    if pwr != '1.0': e['RX_PWR_X'] = pwr
    f = fl
    if fl.startswith('slide'): e['RX_SLIDE_CPM'] = {'slide03': '0.3', 'slide01': '0.1'}[fl]; f = 'slide'
    e['RX_FAULT'] = f
    cwd = tempfile.mkdtemp(prefix='lbp_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    st = 'FINSHORT' if fs else 'FAULT' if flt == 1 else 'FINISHED' if fin == 1 else 'UNFINISHED' if m else 'NORESULT'
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    return dict(key='%s_%s_z%d_at%d' % (cone, fl, zn, at), state=st, detail=(tr.group(4) if tr and st == 'FAULT' else ''), trip_h=(tr.group(2) if tr and st == 'FAULT' else ''), end_h=m.group(2) if m else '', cones='/'.join(rr.group(i) for i in (1, 2, 3)) if rr else '', peak='/'.join(rr.group(i) for i in (4, 5, 6)) if rr else '', inj=1 if re.search(r'^FAULT injected at', t, re.M) else 0)
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, ['key', 'state', 'detail', 'trip_h', 'end_h', 'cones', 'peak', 'inj'])
    w.writeheader()
    for r in ex.map(run, jobs): w.writerow(r); f.flush()
