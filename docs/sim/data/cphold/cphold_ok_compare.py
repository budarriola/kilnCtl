#!/usr/bin/env python3
"""Compare ownerkiln rows of a candidate mode with mode 0 (CSV of cphold_ok_table.py). usage: cphold_ok_compare.py table.csv cand_mode"""
import csv, sys
R = list(csv.DictReader(open(sys.argv[1]))); cm = sys.argv[2]
def key(r): return (r["bracket"], r["ct"], r["row"][:60])
b = {key(r): r for r in R if r["mode"] == "0"}
saved = []
for r in R:
    if r["mode"] != cm: continue
    y = b.get(key(r))
    if not y: print("NO BASE", key(r)); continue
    d = []
    for k in ("state", "T_test", "flags", "kinds", "gains", "storable", "cone"):
        if r[k] != y[k]: d.append("%s: %s -> %s" % (k, y[k], r[k]))
    h = ""
    if r["hold_s"] != "" and y["hold_s"] != "": h = " hold %s -> %s s" % (y["hold_s"], r["hold_s"]); saved.append((int(y["hold_s"]) - int(r["hold_s"])) / 60.0)
    print("%s %s %s: end %s -> %s%s%s" % (key(r)[0], key(r)[1], key(r)[2][:48], y["end"], r["end"], h, ("  CHANGED " + "; ".join(d)) if d else "  same"))
if saved: print("mean hold saved %.1f min over %d autotune rows" % (sum(saved) / len(saved), len(saved)))
