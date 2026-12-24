#!/usr/bin/env python
"""SIZEPOW Q4 driver: a no-stored-model firing warning from size, power and kiln maximum, on the 48-row capg4 firing matrix (capg4_matrix_dev.csv).
usage: sizepow_q4.py [data_dir]   The prior is the same for every plant (size and power are the same), so the verdict is a function of the schedule only."""
import csv, os, sys
D = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
P_KW, V_L, TMAX = 10.5, 197.0, 1300.0
R = 120.0 * P_KW / V_L
# schedules {rate C/h, target C, hold s}, from g1slow_plants/R_*.txt RXPROF (C10RPL: the 0 C/h drops read 500 and 150 C/h)
PROF = {
 "C10COOL60": [(100, 600, 0), (60, 1285, 0), (60, 1000, 0)],
 "C10COOL150": [(100, 600, 0), (60, 1285, 0), (150, 1000, 0)],
 "C10RPL": [(10, 120, 0), (50, 550, 0), (100, 980, 0), (50, 1300, 0), (500, 1280, 1800), (150, 30, 0)],
 "C6DHSC": [(60, 121, 3600), (194, 1148, 900), (60, 1204, 600), (500, 1148, 1800), (83, 760, 0)],
 "C5DHSC": [(60, 104, 3600), (194, 1128, 600), (60, 1183, 600), (500, 1128, 1800), (83, 760, 0)],
 "QICA": [(138, 121, 3600), (111, 518, 1800), (41, 629, 1800), (111, 1148, 0), (55, 1204, 900), (83, 629, 1800), (41, 518, 1800), (83, 121, 0)],
 "C6IRED": [(138, 121, 3600), (194, 1148, 0), (60, 1204, 600), (555, 1148, 1800), (555, 960, 3000)],
 "FSCG1": [(100, 250, 0), (200, 500, 0), (500, 1270, 0), (999, 1100, 0), (10, 1075, 0)],
}
def net_cph(x, dmax):
    """sustainable climb rate (C/h) at temperature x from the size/power prior: full-power rate times (1 - loss share), loss share = dmax (x-20)/(Tmax-20)"""
    return max(R * 60 * (1 - dmax * (x - 20) / (TMAX - 20)), 1.0)
def demand(prof, dmax, frac=0.8):
    """worst over heating segments of plan rate / (frac x sustainable rate), sampled every 5 C; also the peak temperature and the plan's heating time"""
    worst, x, peak, t = 0.0, 20.0, 20.0, 0.0
    for rate, tgt, hold in prof:
        if tgt > x:
            y = x
            while y < tgt:
                step = min(5.0, tgt - y); worst = max(worst, rate / (frac * net_cph(y + step / 2, dmax))); y += step
            t += (tgt - x) / rate
        else:
            t += (x - tgt) / rate
        x = tgt; peak = max(peak, tgt); t += hold / 3600.0
    return worst, peak, t
rows = list(csv.DictReader(open(os.path.join(D, "capg4_matrix_dev.csv"))))
def problem(r):
    c = [abs(float(r["cone_" + z])) for z in ("bot", "mid", "top")]
    if r["end"] != "done": return "no end"
    if max(c) > 0.35: return "cone %.2f" % max(c)
    return ""
if __name__ == "__main__":
    print("R_est %.2f C/min" % R)
    for dmax in (0.6, 0.7):
        print("\ndmax", dmax, "profile: worst plan/capability, peak C, plan hours")
        for n, p in PROF.items():
            w, pk, t = demand(p, dmax); print("  %-11s demand %.2f  peak %d  plan %.1f h" % (n, w, pk, t))
    for dmax in (0.6, 0.7):
        for thr in (0.8, 1.0, 1.2, 1.5):
            warned = {n: demand(p, dmax)[0] > thr for n, p in PROF.items()}
            tp = fp = fn = tn = 0; fa = []
            for r in rows:
                pb = problem(r); w = warned[r["profile"]]
                if pb and w: tp += 1
                elif pb: fn += 1
                elif w: fp += 1; fa.append(r["plant"])
                else: tn += 1
            print("dmax %.1f threshold %.1f: warned profiles %s | problem rows caught %d missed %d | healthy rows wrongly warned %d, not warned %d" % (dmax, thr, sorted(n for n, w in warned.items() if w), tp, fn, fp, tn))
    print("\nproblem rows:"); [print("  ", r["plant"], problem(r), r["hours"]) for r in rows if problem(r)]
