#!/usr/bin/env python3
"""Mean checkpoint hold (min) per plant class and mode, and the number of rows whose result changed against mode 0. usage: cphold_class_table.py out_dir mode ..."""
import csv, sys, os
d = sys.argv[1]; modes = sys.argv[2:]
cls = lambda p: "big / coupled / uneven / weak" if p.startswith(("big_", "asym_")) else ("small (tau15..60)" if p.startswith("small_") else ("hold_* (high hold duty)" if p.startswith("hold_") else "size_* (1 h .. 6 h, 1-3 zones)"))
D = {m: {(r["preset"], r["seed"]): r for r in csv.DictReader(open(os.path.join(d, "m%s.csv" % m)))} for m in modes}
cl = sorted({cls(k[0]) for k in D["0"]})
print("class | runs with hold | " + " | ".join("mode %s hold min (changed rows)" % m for m in modes))
for c in cl:
    ks = [k for k in D["0"] if cls(k[0]) == c and int(D["0"][k]["hold_s"]) > 0]
    cells = []
    for m in modes:
        h = [int(D[m][k]["hold_s"]) / 60 for k in ks if k in D[m]]
        ch = sum(1 for k in ks if k in D[m] and (D[m][k]["state"], D[m][k]["kinds"], D[m][k]["flags"], D[m][k]["T_test"]) != (D["0"][k]["state"], D["0"][k]["kinds"], D["0"][k]["flags"], D["0"][k]["T_test"]))
        cells.append("%.1f (%d)" % (sum(h) / len(h), ch))
    print("%s | %d | %s" % (c, len(ks), " | ".join(cells)))
