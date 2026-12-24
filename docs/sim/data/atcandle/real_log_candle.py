#!/usr/bin/env python
"""ATCANDLE: the bring-up of the owner's 2026-12-24 all-zones autotune from the read-only run log.
usage: real_log_candle.py <readings.csv>"""
import csv, sys, statistics as st
from datetime import datetime
r = list(csv.DictReader(open(sys.argv[1])))
T = lambda x: datetime.strptime(x["time_iso"], "%Y-%m-%dT%H:%M:%SZ")
t0 = datetime(2026, 12, 24, 18, 2, 21)   # events.log: run state idle to running
rows = [((T(x) - t0).total_seconds() / 60, x) for x in r if x["z0_temp_c"] != ""]
seg1 = next(m for m, x in rows if x["segment"] == "1")
sp120 = next(m for m, x in rows if float(x["z0_setpoint_c"]) >= 120.0)
print("setpoint reaches 120 C at %.1f min; segment 0 -> 1 (candle hold ends) at %.1f min; hold span %.1f min (the dwell is 60 min: %.1f min is the arrival wait)" % (sp120, seg1, seg1 - sp120, seg1 - sp120 - 60))
for k in range(3):
    ts = [(m, float(x["z%d_temp_c" % k])) for m, x in rows if sp120 <= m <= seg1]
    f2 = next((m for m, v in ts if abs(v - 120) <= 2), None)
    f3 = next((m for m, v in ts if abs(v - 120) <= 3), None)
    o2 = max((m for m, v in ts if abs(v - 120) > 2), default=None)
    o3 = max((m for m, v in ts if abs(v - 120) > 3), default=None)
    late = [(m, v) for m, v in ts if m > sp120 + 15]
    d = [float(x["z%d_duty" % k]) for m, x in rows if sp120 + 15 < m <= seg1]
    a = [float(x["z%d_amps" % k]) for m, x in rows if sp120 + 15 < m <= seg1 and x["z%d_amps" % k]]
    print("zone %d: first within 2 C at %s, within 3 C at %s; last outside 2 C at %s, outside 3 C at %s; mean reading after +15 min %.2f C (sd %.2f); mean duty %.3f; mean amps %.2f" % (k, "%.1f" % f2 if f2 else "never", "%.1f" % f3 if f3 else "never", "%.1f" % o2 if o2 else "never", "%.1f" % o3 if o3 else "never", st.mean(v for m, v in late), st.pstdev(v for m, v in late), st.mean(d), st.mean(a) if a else float("nan")))
print("ramp tracking (setpoint - reading) at the end of the ramp, minute %.1f: %s" % (sp120 - 0.5, [round(float(x["z%d_setpoint_c" % k]) - float(x["z%d_temp_c" % k]), 1) for k in range(3) for m, x in rows if abs(m - (sp120 - 0.5)) < 0.2][:3]))
for mm in (30, 60, 80):
    x = min(rows, key=lambda p: abs(p[0] - mm))[1]
    print("minute %d: setpoint %.1f readings %s duty %s" % (mm, float(x["z0_setpoint_c"]), [x["z%d_temp_c" % k] for k in range(3)], [x["z%d_duty" % k] for k in range(3)]))
