#!/usr/bin/env python
"""ATCANDLE H1: when would the settled-hold rule have ended the candle hold on the owner's 2026-12-24 log?
usage: real_log_h1.py <readings.csv> ; rule = band_c, slope_c_per_min, window_min, min_hold_min counted from the dwell entry (setpoint at 120 C: 85.1 min)"""
import csv, sys
from datetime import datetime
r = list(csv.DictReader(open(sys.argv[1])))
T = lambda x: datetime.strptime(x["time_iso"], "%Y-%m-%dT%H:%M:%SZ")
t0 = datetime(2026, 12, 24, 18, 2, 21)
rows = [((T(x) - t0).total_seconds() / 60.0, [float(x["z%d_temp_c" % k]) for k in range(3)]) for x in r if x["z0_temp_c"] != "" and x["z1_temp_c"] != "" and x["z2_temp_c"] != ""]
entry = 85.1; end_real = 157.3
def first_end(band, slope, win, mn):
    for i, (m, t) in enumerate(rows):
        if m < entry + mn: continue
        w = [(mm, tt) for mm, tt in rows[:i + 1] if mm >= m - win]
        if not w or w[0][0] > m - win + 0.5: continue
        ok = all(abs(v - 120.0) <= band for _, tt in w for v in tt) and all(abs(t[k] - w[0][1][k]) / win <= slope for k in range(3))
        if ok: return m
    return None
print("rule (band C, slope C/min, window min, min hold min) -> hold would end at minute (saved vs 157.3)")
for rule in [(3.5, 0.15, 5, 10), (4, 0.2, 5, 10), (5, 0.3, 5, 10), (3, 0.2, 5, 10), (2, 0.2, 5, 10), (4, 0.2, 5, 20), (4, 0.2, 5, 30)]:
    m = first_end(*rule)
    print(rule, "never (the 60 min dwell and the arrival gate run on)" if m is None else "%.1f min  saves %.0f min" % (m, end_real - m))
