#!/usr/bin/env python
"""ATEST measurement: the firmware's new start estimate (printed by test_autotune_engine_prestart with ATEST_TABLE=1, lines "ATESTROW T fit_h best_case_h")
joined with the ATHIGH grids' actual end times. usage: atest_measure.py <atest_table.txt> [athigh_dir]. Prints markdown tables; computes no estimate itself."""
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
for g, f in (("main", "athigh_main.csv"), ("real", "athigh_real.csv")):
    rows = list(csv.DictReader(open(os.path.join(D, f))))
    ev = [(cls(r), int(r["T_stated"]), fnum(r["end_h"]), r.get("flag_names", "")) for r in rows]
    for name, k in (("best case (today)", 1), ("new estimate", 0)):
        e = [tab[T][k] - h for c, T, h, fl in ev if course(c, fl)]
        print("%s %s: n=%d mean %+.2f h, mean abs %.2f h, worst %+.2f h" % (g, name, len(e), st.mean(e), st.mean(abs(x) for x in e), max(e, key=abs)))
    ref_before = sum(1 for c, T, h, fl in ev if tab[T][1] - SLACK > CAP)
    ref_after = sum(1 for c, T, h, fl in ev if tab[T][1] - SLACK > CAP)  # the refusal stays on the best case
    print("%s starts refused: before %d, after %d (of %d)" % (g, ref_before, ref_after, len(ev)))
    bad = [(T, h) for c, T, h, fl in ev if c not in ("A", "L") and h >= 10.0]
    good = [T for c, T, h, fl in ev if c in ("A", "L")]
    for name, k in (("new estimate", 0), ("best case (today)", 1)):
        bw = sum(1 for T, h in bad if tab[T][k] >= WARN); gw = sum(1 for T in good if tab[T][k] >= WARN)
        print("%s warning (%s >= %.1f h): no-result runs at 10 h or later: %d warned, %d not warned; stored-result runs: %d warned, %d not warned" % (g, name, WARN, bw, len(bad) - bw, gw, len(good) - gw))
