#!/usr/bin/env python
"""ATEST measurement: the firmware's start estimate (printed by test_autotune_engine_prestart with ATEST_TABLE=1, lines "ATESTROW T fit_h best_case_h")
joined with the ATHIGH grids' actual end times. usage: atest_measure.py <atest_table.txt> [athigh_dir]. Prints markdown tables; computes no estimate itself.
The main grid is scored on current dev outcomes: the rows rerun by package atswing (athigh/atswing_grid_c7.csv) replace the athigh_main.csv rows, and
the 1290 C rows are left out of the warning tables (the start now refuses a stated level above the lowest tuned maximum minus 20 C). Plant mass: ctot 22000 is
the fit plant (x1), 33000 is 1.5 times heavier (x1.5). The warning compares the estimate itself with 13.6 h (the firmware compares the predicted total, which
swaps the flat relay allowance for the stored-model relay time; with no stored model the two are equal)."""
import csv, sys, os, statistics as st
tab = {}
for ln in open(sys.argv[1]):
    p = ln.split()
    if len(p) == 4 and p[0] == "ATESTROW": tab[int(p[1])] = (float(p[2]), float(p[3]))
D = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "athigh")
sys.path.insert(0, D)
from athigh_tables import cls
CAP, SLACK, WARN = 16.0, 1.5, 0.85 * 16.0
def fnum(x):
    try: return float(x)
    except Exception: return float("nan")
def course(c, fl): return c in ("A", "L") or (c == "B" and "REACH_STOP" not in fl)
main = list(csv.DictReader(open(os.path.join(D, "athigh_main.csv"))))
c7 = {(r["v"], r["ctot"], r["top"], r["T_stated"]): r for r in csv.DictReader(open(os.path.join(D, "atswing_grid_c7.csv")))}
cur = [c7.get((r["v"], r["ctot"], r["top"], r["T_stated"]), r) for r in main]
print("main grid rows %d, replaced by atswing rows %d, class changed %d" % (len(main), sum(1 for r in main if (r["v"], r["ctot"], r["top"], r["T_stated"]) in c7),
      sum(1 for a, b in zip(main, cur) if cls(a) != cls(b))))
real = list(csv.DictReader(open(os.path.join(D, "athigh_real.csv"))))
for g, rows in (("main (current dev outcomes, all levels)", cur), ("main (current dev outcomes, 1290 C excluded)", [r for r in cur if int(r["T_stated"]) != 1290]), ("real", real)):
    ev = [(cls(r), int(r["T_stated"]), fnum(r["end_h"]), r.get("flag_names", ""), r) for r in rows]
    for name, k in (("best case", 1), ("firmware estimate", 0)):
        e = [tab[T][k] - h for c, T, h, fl, r in ev if course(c, fl)]
        print("%s %s: n=%d mean %+.2f h, mean abs %.2f h, worst %+.2f h" % (g, name, len(e), st.mean(e), st.mean(abs(x) for x in e), max(e, key=abs)))
    refused = sum(1 for c, T, h, fl, r in ev if tab[T][1] - SLACK > CAP)
    print("%s: starts the refusal expression (the best case, unchanged by ATEST) would refuse: %d of %d" % (g, refused, len(ev)))
    bad = [(T, h) for c, T, h, fl, r in ev if c not in ("A", "L") and h >= 10.0]
    good = [T for c, T, h, fl, r in ev if c in ("A", "L")]
    for name, k in (("firmware estimate", 0), ("best case", 1)):
        bw = sum(1 for T, h in bad if tab[T][k] >= WARN); gw = sum(1 for T in good if tab[T][k] >= WARN)
        print("%s warning (%s >= %.1f h): no-result runs at 10 h or later: %d warned, %d not warned; stored-result runs: %d warned, %d not warned" % (g, name, WARN, bw, len(bad) - bw, gw, len(good) - gw))
print()
print("Per stated level and plant mass (main grid, current dev outcomes, 1290 C excluded). stored = result stored (class A or L); none = run of 10 h or more without a result; warn = estimate at or over 13.6 h")
print("| level C | estimate h | warns | x1 stored | x1 none | x1.5 stored | x1.5 none |")
print("|---|---|---|---|---|---|---|")
for T in sorted(set(int(r["T_stated"]) for r in cur if int(r["T_stated"]) != 1290)):
    cell = []
    for ct in ("22000", "33000"):
        rs = [r for r in cur if int(r["T_stated"]) == T and r["ctot"] == ct]
        cell.append(sum(1 for r in rs if cls(r) in ("A", "L")))
        cell.append(sum(1 for r in rs if cls(r) not in ("A", "L") and fnum(r["end_h"]) >= 10.0))
    print("| %d | %.2f | %s | %d | %d | %d | %d |" % (T, tab[T][0], "yes" if tab[T][0] >= WARN else "no", cell[0], cell[1], cell[2], cell[3]))
