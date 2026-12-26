#!/usr/bin/env python3
"""TCFILT part B closed loop (SIMULATED). usage: guard_faults.py <exe dir> <out.jsonl> <gains.txt>
Real faults injected in the one-zone ownerkiln cone 6 firing (real executor, real thermal_guard.c and safety_guards.c), with the reading filtered BEFORE everything (executor, guards, Pico model: worst case for detection time).
Same gains file for every row. Fault kinds: weld (relay stuck on), dead element, frozen reading, open, tcstep, slide. Filters: none, lp:10, lp:20, lp:30, ma:60.
Also false-trip rows: a constant raw offset H (while the zone's own relay is closed) of 0, 8, 30 C at kiln max 1355 / 1240 / 1225 (peak 1213 C)."""
import os, re, sys, json, subprocess
from concurrent.futures import ThreadPoolExecutor
exe = os.path.join(sys.argv[1], 'kilnctl_host_tests_sim_realexec.exe'); out = sys.argv[2]; gains = sys.argv[3]
base = {'KILN_OWNERKILN_BRACKET': 'nom', 'RX_VARIANT': '3', 'RX_MAX_H': '48', 'RX_QUIET': '1', 'RX_ONEZONE': '1', 'KILN_ONEZONE': '1', 'KILN_OWNERKILN_ONEZ_TC': 'top', 'RX_FILE': gains, 'RX_PROF': '15', 'RX_FAULT_ZONE': '0'}
def run(env):
    e = dict(os.environ); e.update(base); e.update(env); o = subprocess.run([exe], capture_output=True, text=True, env=e).stdout
    row = re.search(r'^ROW .*end of run ([\d.]+) s = ([\d.]+) h .*finished (\d) faulted (\d)', o, re.M)
    res = re.search(r'^RESULT .*peakS (\S+) \S+ \S+ trips (\d+)', o, re.M)
    trips = re.findall(r'^TRIP (.*)$', o, re.M)
    return dict(end_s=float(row.group(1)) if row else None, finished=bool(row and row.group(3) == '1'), faulted=bool(row and row.group(4) == '1'), peakS=res.group(1) if res else None, ntrips=int(res.group(2)) if res else None, trips=[t[:150] for t in trips[:3]])
FILT = ['none', 'lp:10', 'lp:20', 'lp:30', 'ma:60']
jobs = []
for f in FILT:
    fe = {} if f == 'none' else {'KILN_TCFILT': f}
    for name, ev in [('weld from 36500 s (1190 C, climbing), kiln max 1225', {'RX_FAULT': 'weld', 'RX_FAULT_T': '36500', 'RX_KILN_MAX': '1225'}),
                     ('weld from 20000 s (about 800 C), kiln max 1355', {'RX_FAULT': 'weld', 'RX_FAULT_T': '20000', 'RX_KILN_MAX': '1355'}),
                     ('dead element from 36500 s', {'RX_FAULT': 'dead', 'RX_FAULT_T': '36500', 'RX_KILN_MAX': '1355'}),
                     ('frozen reading from 36500 s', {'RX_FAULT': 'frozen', 'RX_FAULT_T': '36500', 'RX_KILN_MAX': '1355'}),
                     ('frozen reading from 20000 s', {'RX_FAULT': 'frozen', 'RX_FAULT_T': '20000', 'RX_KILN_MAX': '1355'}),
                     ('thermocouple open (permanent) from 36500 s', {'RX_FAULT': 'open', 'RX_FAULT_T': '36500', 'RX_KILN_MAX': '1355'}),
                     ('reading step -60 C from 36500 s', {'RX_FAULT': 'tcstep', 'RX_FAULT_T': '36500', 'RX_STEP_C': '-60', 'RX_KILN_MAX': '1355'}),
                     ('reading slides 3 C/min from 36500 s', {'RX_FAULT': 'slide', 'RX_FAULT_T': '36500', 'RX_SLIDE_CPM': '3', 'RX_KILN_MAX': '1355'})]:
        jobs.append(('fault', name, f, dict(fe, **ev)))
    for H in (0, 8, 30):
        for km in ('1355', '1240', '1225'):
            ev = dict(fe, RX_KILN_MAX=km)
            if H: ev['KILN_TCNOISE_LEVEL'] = '0,%d,%d,1,940,77' % (H, H)
            jobs.append(('false', 'offset %d C, kiln max %s' % (H, km), f, ev))
with ThreadPoolExecutor(6) as ex, open(out, 'w') as fo:
    for (kind, name, f, ev), r in zip(jobs, ex.map(lambda j: run(j[3]), jobs)):
        fo.write(json.dumps(dict(kind=kind, name=name, filt=f, **r)) + '\n'); fo.flush()
