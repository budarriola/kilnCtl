#!/usr/bin/env python3
"""lb_trace.py <trace csv> <t0 h> <t1 h> <step min>: one line per step of the 10 s sim trace (shared setpoint, lock flag, readings, duty, back-off offset per zone)."""
import csv, sys
rows = list(csv.DictReader(open(sys.argv[1]))); t0, t1, st = float(sys.argv[2]) * 3600, float(sys.argv[3]) * 3600, float(sys.argv[4]) * 60
print('| t h | setpoint | reading bot/mid/top | duty bot/mid/top | back-off bot/mid/top |'); print('|---|---|---|---|---|')
last = -1e9
for r in rows:
    t = float(r['t'])
    if t0 <= t <= t1 and t - last >= st - 1: last = t; print('| %.2f | %.1f | %s / %s / %s | %s / %s / %s | %s / %s / %s |' % (t / 3600, float(r['sp']), r['m0'], r['m1'], r['m2'], r['d0'], r['d1'], r['d2'], r['bo0'], r['bo1'], r['bo2']))
