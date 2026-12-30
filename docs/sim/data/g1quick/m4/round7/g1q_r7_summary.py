#!/usr/bin/env python
"""Summarises the grid_*.csv files of g1q_r7_grid.py: rows moved, finished-on-dev rows that end in a fault, detection delay of the stuck rows (trip second minus injection second, per build)."""
import csv, re, sys, glob, os
D = os.path.dirname(os.path.abspath(__file__))
def trip(s):
    m = re.search(r" at (\d+) s", s); return int(m.group(1)) if m else None
for f in sorted(glob.glob(os.path.join(D, "grid_*.csv"))):
    rows = list(csv.DictReader(open(f, encoding="utf-8")))
    mv = [r for r in rows if r["changed"]]
    fin2fault = [r for r in rows if r["dev state"].startswith("finished") and r["now state"].startswith("FAULT")]
    fault2fin = [r for r in rows if r["dev state"].startswith("FAULT") and r["now state"].startswith("finished")]
    print("%-22s rows %3d moved %3d | dev finished -> now FAULT %d | dev FAULT -> now finished %d" % (os.path.basename(f), len(rows), len(mv), len(fin2fault), len(fault2fin)))
    for r in fin2fault: print("     FIN->FAULT:", r["row"][:100], "|", r["dev state"][:40], "->", r["now state"][:50])
    if "stuck" in f or "l3" in f:
        dd, nd, late = [], [], []
        for r in rows:
            td, tn = trip(r["dev state"]), trip(r["now state"])
            if td is None or tn is None or not r["dev inject s"] or not r["inject s"]: continue
            a, b = td - int(r["dev inject s"]), tn - int(r["inject s"]); dd.append(a); nd.append(b)
            if b > a: late.append((b - a, a, b, r["row"][:90]))
        if dd:
            print("     detection after injection: dev worst %d median %d | now worst %d median %d | rows later than dev %d (worst +%d)" % (max(dd), sorted(dd)[len(dd)//2], max(nd), sorted(nd)[len(nd)//2], len(late), max([x[0] for x in late] or [0])))
            for x in sorted(late, reverse=True)[:8]: print("       later +%d s (dev %d, now %d): %s" % x)
