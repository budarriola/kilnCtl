#!/usr/bin/env python
"""ATLOW Q3 tables from atlow_q3.py output: usage atlow_q3_tables.py q3_raw.csv"""
import csv, sys, statistics as st
rows = list(csv.DictReader(open(sys.argv[1])))
def cs(T):  # the start estimate's first leg (candle, ramp to T_cp, expected checkpoint hold), seconds
    t_cp = 19 + 0.75 * (T - 19)
    return (120 - 19) / 80 * 3600 + 3600 + (t_cp - 120) / 240 * 3600 + 3300
def e0(T): return float([r for r in rows if int(r["T_stated"]) == T][0]["start_est_h"])
plants = {}
for r in rows:
    r["T"] = int(r["T_stated"]); r["act"] = float(r["ticks_h"]); r["E0"] = float(r["start_est_h"]); r["cp"] = float(r["cp_tick_h"])
    r["E1"] = float(r["cp_pred_total_h"])
    t1 = cs(r["T"]) / 3600
    r["E2"] = r["cp"] + (r["cp"] / t1) * (r["E0"] - t1)       # remaining model scaled by the measured slowness of the first leg
    plants.setdefault((r["v"], r["ctot"], r["top"]), []).append(r)
print("| plant (variant, mass, Top) | natural rows | start estimate error h (mean, min..max) | checkpoint estimate error h | first-leg-scaled estimate error h | rows where the run did not reach a natural end (cap bit) |")
print("|---|---|---|---|---|---|")
allE = {"E0": [], "E1": [], "E2": []}
for k, rs in sorted(plants.items()):
    nat = [r for r in rs if r["natural"] == "1"]
    def f(key):
        if not nat: return "-"
        e = [r[key] - r["act"] for r in nat]
        allE[key] += e
        return "%+.1f (%+.1f..%+.1f)" % (st.mean(e), min(e), max(e))
    print("| %s %s %s | %d | %s | %s | %s | %d of %d |" % (k[0], k[1], k[2], len(nat), f("E0"), f("E1"), f("E2"), len(rs) - len(nat), len(rs)))
print()
for key, nm in (("E0", "start estimate"), ("E1", "checkpoint estimate"), ("E2", "first-leg scaled")):
    e = allE[key]
    if e: print("%s: n %d, mean abs error %.2f h, worst under-estimate %.1f h, worst over-estimate %+.1f h" % (nm, len(e), st.mean(abs(x) for x in e), min(e), max(e)))
# does a stop at 16 h get predicted: rows that did not end naturally and ended at the cap or reach stop
print("\nRows that ended without a natural end, predicted total at the checkpoint (E1) against 16 h:")
n_over = n_under = 0
for r in rows:
    if r["natural"] == "0" and r["state"] == "5":
        if r["E1"] > 16: n_over += 1
        else: n_under += 1
print("  finished (state DONE) but blocked/lowered by budget or reach stop: E1 over 16 h on %d, under 16 h on %d" % (n_over, n_under))
