#!/usr/bin/env python3
"""lb3_extra.py <rows dir> <suffix base> <suffix new>: zones (slipped one included) over +0.35 that were not before, rows that no longer end by themselves in the harness limit (UNFINISHED), and the added time of the rows that finish short anyway."""
import sys, os, importlib.util
spec = importlib.util.spec_from_file_location('t', __file__.replace('lb3_extra', 'lb_tab')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
d, sb, sn = sys.argv[1:4]
for s in ('width', 'seed1', 'slipz', 'fault', 'new', 'nosensor'):
    fb, fn = os.path.join(d, '%s_%s.csv' % (s, sb)), os.path.join(d, '%s_%s.csv' % (s, sn))
    if not (os.path.exists(fb) and os.path.exists(fn)): continue
    B = {r['key']: r for r in t.load(fb)}
    for r in t.load(fn):
        b = B[r['key']]; cb, cn = t.cones(b), t.cones(r)
        if r['state'] in ('FINISHED', 'FINSHORT') and cn and (not cb or b['state'] not in ('FINISHED', 'FINSHORT') or max(cn) > 0.35 >= max(cb)) and max(cn) > 0.35 and not (cb and max(cb) > 0.35):
            print('OVER   %-9s %-34s %s %s %s h | base %s %s' % (s, r['key'], r['state'], r['cones'], r['end_h'], b['state'], b['cones']))
        if r['state'] == 'UNFINISHED' and b['state'] != 'UNFINISHED': print('UNFIN  %-9s %-34s base %s %s h %s -> %s %s h' % (s, r['key'], b['state'], b['end_h'], b['cones'], r['state'], r['end_h']))
        if b['state'] == 'FINSHORT' and r['state'] == 'FINSHORT' and r['end_h'] != b['end_h']: print('SHORT+ %-9s %-34s +%.2f h (%s -> %s h) %s -> %s' % (s, r['key'], float(r['end_h']) - float(b['end_h']), b['end_h'], r['end_h'], b['cones'], r['cones']))
