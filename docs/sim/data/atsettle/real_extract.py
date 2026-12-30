#!/usr/bin/env python3
"""Copy the settle rows of the real run (read only source) to real_settle.csv: elapsed s, per zone reading / duty, setpoint, engine phase. No addresses, no credentials.
usage: real_extract.py <readings.csv> <out.csv>   (rows from the first row whose target is the test level)"""
import csv, sys
R = list(csv.DictReader(open(sys.argv[1])))
tt = None
for r in R:
    try:
        if abs(float(r["target_c"]) - float(r["t_test_stated_c"] or 948.5)) < 0.05 and r["at_phase"] in ("dwell", "settle"): tt = float(r["elapsed_s"]); break
    except ValueError: pass
out = [r for r in R if tt is not None and float(r["elapsed_s"]) >= tt]
w = csv.writer(open(sys.argv[2], "w", newline=""))
w.writerow(["t_since_arrival_s", "setpoint_c", "z0_c", "z1_c", "z2_c", "z0_duty", "z1_duty", "z2_duty", "at_phase", "safety_tc_c"])
for r in out: w.writerow([round(float(r["elapsed_s"]) - tt, 1), r["target_c"], r["z0_temp_c"], r["z1_temp_c"], r["z2_temp_c"], r["z0_duty"], r["z1_duty"], r["z2_duty"], r["at_phase"], r["safety_tc_c"]])
print(len(out), "rows from", tt)
