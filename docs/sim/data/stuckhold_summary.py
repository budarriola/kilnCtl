#!/usr/bin/env python3
"""Summarise stuckhold_report.py output: per candidate, hits and delay / true over-temperature in the must-fire sets, distinct rows hit in each must-not-fire set.
Usage: stuckhold_summary.py <cand.csv>"""
import csv, sys, collections
import numpy as np
rows = list(csv.DictReader(open(sys.argv[1])))
NFTOT = {"matrix": 48, "grid": 9, "weak": 108, "weakother": 48, "drop": 64, "stuckclean": 8, "weakhold": 144}
FIRETOT = {"stuck": 72, "stuckdelay": 36}
cands = sorted(set(r["cand"] for r in rows))
for c in cands:
    print(c)
    for st, tot in FIRETOT.items():
        h = [r for r in rows if r["cand"] == c and r["set"] == st]
        if h:
            dl = [float(r["delay_s"]) for r in h]; ov = [float(r["true_over_c"]) for r in h]
            print("  must-fire %-10s hits %2d/%d  delay s median %5.0f max %5.0f | true over plan at detection C median %+4.0f max %+4.0f" % (st, len(h), tot, np.median(dl), max(dl), np.median(ov), max(ov)))
        else:
            print("  must-fire %-10s hits  0/%d" % (st, tot))
    fp = []
    for st, tot in NFTOT.items():
        names = sorted(set(r["row"] for r in rows if r["cand"] == c and r["set"] == st))
        print("  not-fire  %-10s rows hit %3d/%d" % (st, len(names), tot))
