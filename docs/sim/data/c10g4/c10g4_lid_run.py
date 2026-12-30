#!/usr/bin/env python3
"""C10G4 common-cause rows (docs/sim/C10G4_STUDY.md section 11.4): every zone loses extra heat from a given second (a lid or door left open), cone 6, gains L, ok2 / ok3 / size_6h_3z, current sensors on and off,
lid at 50 % and 85 % of the control run's length, extra loss 0.15 and 0.30 of the element power at 1100 C. Needs a sim_realexec with RX_PRESET / RX_LID_AT_S / RX_LID_FRAC.
usage: c10g4_lid_run.py <exe> <gains dir> <out.csv> --set repro [--workers 4]   (the same gains dir as c10g4_run.py)"""
import sys, os, csv
from concurrent.futures import ThreadPoolExecutor
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'c10g4_run.py')).read()
head = src[:src.index('js = list(jobs())')]
head = head.replace("e.update(EXTRA)", "e.update(EXTRA); e.update(j.get('envx', {}))")
head = head.replace("+ ('_' + j['fault'].replace(':', '') if j['fault'] else '')", "+ ('_' + j['fault'].replace(':', '') if j['fault'] else '') + ('_' + j['tag'] if 'tag' in j else '')")
exec(compile(head, 'c10g4_run_head', 'exec'))
def jb(pl, ct, tag='', envx=None):
    d = dict(plant=pl, cone='6', pwr='1.0', ct=ct, model=1, fault='', seed=0, br='nom')
    if tag: d['tag'] = tag; d['envx'] = envx
    return d
PLANTS = ['ok2', 'ok3', 'large_3z']
with ThreadPoolExecutor(W) as ex:
    ctl = list(ex.map(run, [jb(p, c) for p in PLANTS for c in (1, 0)]))
    print('control', [(r['key'], r['state'], r['end_h']) for r in ctl], flush=True)
    jobs2 = []
    for r in ctl:
        if r['state'] not in ('FINISHED', 'FINSHORT'): continue
        end_s = float(r['end_h']) * 3600.0
        for at in (0.5, 0.85):
            for fr in (0.15, 0.3):
                jobs2.append(jb(r['plant'], r['ct'], 'lid%d_f%s' % (int(at * 100), fr), dict(RX_LID_AT_S='%.0f' % (at * end_s), RX_LID_FRAC=str(fr))))
    res = ctl + list(ex.map(run, jobs2))
COLS = ['key', 'plant', 'ct', 'state', 'detail', 'zone', 'trip_h', 'end_h', 'cones', 'peak']
with open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in res: w.writerow(r)
print('done')
