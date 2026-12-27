#!/usr/bin/env python3
"""MIDCURVE Q2: candidate loss curves for the middle zone formed from data the engine already has (per zone u_cp at T_cp and u_inf at T_test, the end zones' accepted two-point curves),
against the plant's true steady duty of the middle zone at 450..1186 C. usage: mc_cand.py <steady.exe> <run_dir> [bracket]   (needs mc_trace.json from mc_trace.py)"""
import json, os, re, subprocess, sys
STEADY, RD = sys.argv[1], sys.argv[2]; BR = sys.argv[3] if len(sys.argv) > 3 else "nom"; TA = 23.2
LV = [586, 715, 950, 1000, 1186]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mclib import *
def truth():
    o = subprocess.run([STEADY, BR] + [str(t) for t in LV[:4]], capture_output=True, text=True, env=dict(os.environ, PSCALE="1")).stdout
    return [float(re.search(r"duty [-\d.]+ ([-\d.]+) ", l).group(1)) for l in o.splitlines()]
o2 = subprocess.run([STEADY, BR] + ["1186"], capture_output=True, text=True, env=dict(os.environ, PSCALE="2")).stdout
TR = truth() + [0.0]; TR[4] = float(re.search(r"duty [-\d.]+ ([-\d.]+) ", o2).group(1))
rows = json.load(open(os.path.join(RD, "mc_trace.json")))
print("true middle duty at", LV, ["%.3f" % x for x in TR])
CAND = ["today_K_const", "C1_total_shape", "C2_total_minus_ends", "C3_ends_mean_shape", "C4_radiative", "C5_true_cp_2pt(oracle)"]
print("%-26s %-6s | cand | relative error of the middle duty at %s (negative = candidate too low = feed-forward too weak)" % ("run", "level", LV))
agg = {c: [] for c in CAND}
for r in rows:
    tcp, tt, ucp, uinf = r["t_cp"], r["t_test"], r["u_cp"], r["u_inf"]
    curves = {}
    curves["today_K_const"] = ((1.0, 0.0), anchor((1.0, 0.0), tt, uinf[1]))[1]
    Ut = (tcp, sum(ucp), tt, sum(uinf))
    ct, how = clampfit(*Ut)
    curves["C1_total_shape"] = anchor(ct, tt, uinf[1])
    # ends' own two-point curves (engine accepted them: two_pt flags); fall back to clamped fit
    ce = []
    for k in (0, 2):
        c, _ = clampfit(tcp, ucp[k], tt, uinf[k]); ce.append(c)
    res = (ct[0] - ce[0][0] - ce[1][0], ct[1] - ce[0][1] - ce[1][1])
    res = (max(res[0], 0.0), max(res[1], 0.0))
    curves["C2_total_minus_ends"] = anchor(res, tt, uinf[1]) if ev(res, tt) > 0 else curves["today_K_const"]
    mean_e = ((ce[0][0] / ev(ce[0], tt) + ce[1][0] / ev(ce[1], tt)) / 2, (ce[0][1] / ev(ce[0], tt) + ce[1][1] / ev(ce[1], tt)) / 2)
    curves["C3_ends_mean_shape"] = anchor(mean_e, tt, uinf[1])
    curves["C4_radiative"] = anchor((0.0, 1.0), tt, uinf[1])
    c5, _ = clampfit(tcp, r["true_cp"][1], tt, uinf[1]); curves["C5_true_cp_2pt(oracle)"] = c5
    for c in CAND:
        err = [ev(curves[c], t) / TR[i] - 1 for i, t in enumerate(LV)]; agg[c].append(err)
        print("%-26s %-6d | %-24s | %s" % (r["run"], tt, c, " ".join("%+6.0f%%" % (100 * e) for e in err)))
print("\nmean over the %d runs (relative error of the middle duty, %s):" % (len(rows), LV))
for c in CAND:
    m = [sum(e[i] for e in agg[c]) / len(rows) for i in range(len(LV))]
    print("%-26s %s" % (c, " ".join("%+6.0f%%" % (100 * x) for x in m)))

# grouped by the test level of the run (low = under 800 C, hot = the rest)
for nm, sel in (("low test level (586 / 715 C)", lambda r: r["t_test"] < 800), ("hot test level (883 to 1000 C)", lambda r: r["t_test"] >= 800)):
    idx = [i for i, r in enumerate(rows) if sel(r)]
    print("\n%s: %d runs" % (nm, len(idx)))
    for c in CAND:
        m = [sum(agg[c][i][j] for i in idx) / len(idx) for j in range(len(LV))]
        print("%-26s %s" % (c, " ".join("%+6.0f%%" % (100 * x) for x in m)))
