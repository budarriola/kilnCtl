#!/usr/bin/env python
"""atswing: the athigh main grid for one swing-bar candidate. Only rows whose dev run reached the relay are run (the others cannot change).
usage: ATSW_CAND=<n> KILN_TUBE_CT=1 atswing_grid.py <sim_tube_study.exe> <out_dir> <out.csv> <dev_main.csv>"""
import sys, os, csv, itertools
exe, out, csvp, dev = sys.argv[1:5]
sys.argv = ["athigh_run.py", exe, out, csvp, "--grid", "main"]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import athigh_run as A
from concurrent.futures import ThreadPoolExecutor
devrows = {(r["v"], r["ctot"], r["top"], r["T_stated"]): r for r in csv.DictReader(open(dev))}
def reach(j):
    r = devrows[(A.VN[j["v"]], str(j["ct"]), j["top"], str(j["T"]))]
    p = r["phase_start_s"].split("/")
    return len(p) >= 6 and p[5] not in ("", "0")
jobs = [j for j in A.grid() if reach(j)]
rows = []
with ThreadPoolExecutor(A.JOBS) as ex:
    for j, t in ex.map(A.run, jobs): rows.append(A.parse(j, t))
keys = []
for r in rows:
    for k in r:
        if k not in keys: keys.append(k)
with open(csvp, "w", newline="") as f:
    w = csv.DictWriter(f, fieldnames=keys); w.writeheader(); w.writerows(rows)
print("rows", len(rows))
