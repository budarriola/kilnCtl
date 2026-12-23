#!/usr/bin/env python3
"""Summarise stuckhold_rt.py output. Usage: stuckhold_rt_summary.py <rt.csv>"""
import csv, sys, collections
import numpy as np
rows = list(csv.DictReader(open(sys.argv[1])))
def cones(s): return [float(x) for x in s.split()] if s else [np.nan] * 3
for c in sorted(set(r["cand"] for r in rows)):
    print(c)
    for st in ("stuck", "stuckdelay"):
        h = [r for r in rows if r["cand"] == c and r["set"] == st]
        if not h: continue
        b = [cones(r["base_cone"])[int(r["zone"])] for r in h]
        p = [cones(r["rt_cone"])[int(r["zone"])] for r in h]
        pk = [float(r["rt_peak"].split()[int(r["zone"])]) - float(r["base_peak"].split()[int(r["zone"])]) for r in h]
        wc = lambda v: sum(1 for x in v if abs(x) <= 0.35)
        print("  %-10s hits %2d: stuck-zone final cone without response median %+.2f max %+.2f (within +-0.35: %d) | with ride-through from detection median %+.2f min %+.2f max %+.2f (within +-0.35: %d); peak true change median %+.0f C" % (st, len(h), np.median(b), max(b), wc(b), np.median(p), min(p), max(p), wc(p), np.median(pk)))
        tr = [r for r in h if r["rt_trip"]]
        if tr: print("     rows with a trip after the response:", len(tr))
    for st in ("matrix", "grid", "weak", "weakother", "drop", "stuckclean", "weakhold"):
        h = [r for r in rows if r["cand"] == c and r["set"] == st]
        if not h: continue
        d = [cones(r["rt_cone"])[int(r["zone"])] - cones(r["base_cone"])[int(r["zone"])] for r in h]
        fin = collections.Counter((r["base_end"].split("/")[1:], r["rt_end"].split("/")[1:]) == "" for r in h)
        newtrip = sum(1 for r in h if r["rt_trip"] and not r["base_trip"])
        print("  false positive set %-10s rows %3d: cone change of the hit zone with ride-through (rt - base) median %+.2f min %+.2f max %+.2f; rows with a trip only after the response: %d" % (st, len(h), np.median(d), min(d), max(d), newtrip))
