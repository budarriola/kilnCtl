#!/usr/bin/env python3
"""lb4_brtf.py <exe> <out.csv> [workers] : LEADBACK round 3 review: 38 rows of the BRTF6 slow plant (RX_ROW=brtf6slow, ramp ceiling 400 C/h), the pinned `finshort` / `g4follow` family.
Thermal mass x1.0 and x1.1 (the self-check's finshort row): healthy (2), slides of 0.05 / 0.1 / 0.2 / 0.3 C/min from 1000 C on zones 0, 1, 2 (24), slides of 0.1 / 0.3 C/min from the start of the hold (12). 2 + 24 + 12 = 38 rows."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, out = os.path.abspath(sys.argv[1]), sys.argv[2]
W = int(sys.argv[3]) if len(sys.argv) > 3 else 4
jobs = []
for cx in ('1.0', '1.1'):
    jobs.append((cx, '', 0, '', 0.0))
    for r in ('0.05', '0.1', '0.2', '0.3'):
        for z in (0, 1, 2): jobs.append((cx, 'slide', z, '1000', r))
    for r in ('0.1', '0.3'):
        for z in (0, 1, 2): jobs.append((cx, 'slide', z, 'hold', r))
def run(j):
    cx, fl, z, at, r = j
    e = dict(os.environ, RX_ROW='brtf6slow', RX_MAX_RAMP='400', RX_QUIET='1', RX_MAX_H='60', RX_CTOT_X=cx)
    for k in list(e):
        if k.startswith('RX_FAULT') or k == 'RX_SLIDE_CPM': e.pop(k)
    if fl:
        e.update(RX_FAULT=fl, RX_FAULT_ZONE=str(z), RX_SLIDE_CPM=str(r))
        if at == 'hold': e['RX_FAULT_HOLD'] = '1'
        else: e['RX_FAULT_AT'] = at
    cwd = tempfile.mkdtemp(prefix='lb4b_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    st = 'FINSHORT' if fs else 'FAULT' if flt == 1 else 'FINISHED' if fin == 1 else 'UNFINISHED' if m else 'NORESULT'
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    return dict(key='brtf6slow_x%s_%s%s_z%d_%s' % (cx, fl or 'healthy', r or '', z, at or '-'), state=st, detail=(tr.group(4) if tr and st == 'FAULT' else (fs.group(1) if fs and fs.group(1) else '')), trip_h=(tr.group(2) if tr and st == 'FAULT' else ''),
                end_h=m.group(2) if m else '', cones='/'.join(rr.group(i) for i in (1, 2, 3)) if rr else '', peak='/'.join(rr.group(i) for i in (4, 5, 6)) if rr else '')
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, ['key', 'state', 'detail', 'trip_h', 'end_h', 'cones', 'peak'])
    w.writeheader()
    for r in ex.map(run, jobs): w.writerow(r); f.flush()
