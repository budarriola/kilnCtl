#!/usr/bin/env python3
"""Per mode (parsed e3q CSVs against the base m0): runs, settle (mean / median min over runs that have one), run time, states, closed-loop trips, T_test offset, kinds worse, new gate FAIL lines.
usage: atsettle_stats.py base.csv cand.csv [cand.csv ...]"""
import csv, statistics as st, sys
def load(p): return list(csv.DictReader(open(p)))
base = load(sys.argv[1]); bk = {(r["preset"], r["seed"]): r for r in base}
def f(x):
    try: return float(x)
    except (TypeError, ValueError): return float("nan")
for p in sys.argv[2:]:
    c = load(p)
    both = [(r, bk[(r["preset"], r["seed"])]) for r in c if (r["preset"], r["seed"]) in bk]
    s_b = [int(y["settle_s"]) for x, y in both if y["settle_s"] not in ("", "-1") and int(y["settle_s"]) > 0 and x["settle_s"] not in ("", "-1") and int(x["settle_s"]) > 0]
    s_c = [int(x["settle_s"]) for x, y in both if y["settle_s"] not in ("", "-1") and int(y["settle_s"]) > 0 and x["settle_s"] not in ("", "-1") and int(x["settle_s"]) > 0]
    runs = [(int(x["run_s"]) - int(y["run_s"])) / 3600.0 for x, y in both if x["state"] == "5" and y["state"] == "5"]
    off = [f(x["T_test"]) - f(y["T_test"]) for x, y in both if x["state"] == "5" and y["state"] == "5" and f(x["T_test"]) == f(x["T_test"])]
    nst = sum(1 for x, y in both if x["state"] != y["state"]); trips = sum(1 for x, y in both if f(x["trips"]) > 0 and not f(y["trips"]) > 0)
    kw = [(x, y) for x, y in both if x["kinds"] != y["kinds"]]
    print("%s: %d runs; settle mean %.0f -> %.0f min, median %.0f -> %.0f (%d runs with a settle); total run mean %+.2f h (min %+.2f max %+.2f); T_test offset to base mean %+.1f C, min %+.1f, max %+.1f;"
          " state changes %d; new closed-loop trips %d; kinds changed %d (%s)" % (c[0]["tag"], len(c), st.mean(s_b) / 60, st.mean(s_c) / 60, st.median(s_b) / 60, st.median(s_c) / 60, len(s_b), st.mean(runs), min(runs), max(runs),
          st.mean(off), min(off), max(off), nst, trips, len(kw), "; ".join("%s s%s %s->%s" % (x["preset"], x["seed"], y["kinds"], x["kinds"]) for x, y in kw)))
