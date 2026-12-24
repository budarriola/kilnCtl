#!/usr/bin/env python
"""Summaries of the onezone_rx.py CSVs. usage: onezone_rx_tables.py plants.csv plants3.csv"""
import csv, sys, collections
one = [r for r in csv.DictReader(open(sys.argv[1])) if r["ct"] == "1"]
one0 = [r for r in csv.DictReader(open(sys.argv[1])) if r["ct"] == "0"]
three = list(csv.DictReader(open(sys.argv[2])))
def key(r): return (r["v"], r["ctot"], r["power"], r["prof"])
d1 = {key(r): r for r in one}; d0 = {key(r): r for r in one0}
print("current sensor vs none, one zone: pairs", len(d1), "differing", sum(1 for k in d1 if any(d1[k].get(x) != d0[k].get(x) for x in ("end_h", "cone", "peakS", "first_trip", "finished"))))
def summ(rows, label):
    print("##", label)
    for pw in ("1.0", "0.9", "0.8"):
        sub = [r for r in rows if r["power"] == pw]
        fl = [r for r in sub if r.get("faulted") == "1"]
        fin = [r for r in sub if r.get("finished") == "1"]
        over = [r for r in fin if abs(float(r["cone"])) > 0.35 and float(r["cone"]) > 0]
        under = [r for r in fin if abs(float(r["cone"])) > 0.35 and float(r["cone"]) < 0]
        ok = [r for r in fin if abs(float(r["cone"])) <= 0.35]
        print("  power %s: %d firings: %d within 0.35 cone, %d over-fire (> +0.35), %d under-fire (< -0.35), %d faulted (guards: %s)" % (pw, len(sub), len(ok), len(over), len(under), len(fl),
              dict(collections.Counter((r["first_trip"].split("h ")[1] if "h " in r["first_trip"] else r["first_trip"]) for r in fl))))
        if over: print("     worst over %+.2f  (%s)" % (max(float(r["cone"]) for r in over), [ (r["v"], r["ctot"], r["prof"]) for r in over if float(r["cone"]) == max(float(x["cone"]) for x in over)][0]))
        if under: print("     worst under %+.2f" % min(float(r["cone"]) for r in under))
summ([r for r in one if r["ctot"] in ("22000", "33000")], "one zone, x1 and x1.5 (current sensor)")
summ([r for r in three if r["ctot"] in ("22000", "33000")], "same plants as three zones (control)")
summ([r for r in one if r["ctot"] == "44000"], "one zone, x2")
print("## by profile, one zone x1/x1.5, power 1.0:")
for p in ("c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10"):
    for lab, rows in (("one", one), ("three", three)):
        v = [float(r["cone"]) for r in rows if r["prof"] == p and r["power"] == "1.0" and r["ctot"] in ("22000", "33000") and r.get("finished") == "1"]
        print("  %-7s %-5s n %d cone min %+.2f max %+.2f" % (p, lab, len(v), min(v), max(v)))
