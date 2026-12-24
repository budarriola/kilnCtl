#!/usr/bin/env python
"""SIZEPOW Q3/Q4 driver: estimate autotune run time (and flag no-result runs) from size, power and kiln maximum alone, against the stated-temperature-only estimate.
usage: sizepow_q3.py [athigh_dir]   (reads athigh_main.csv, athigh_real.csv; writes nothing, prints markdown)
Inputs of the owner's kiln: V=197 L, P=10.5 kW, Tmax=1300 C. Size and power are the SAME for every plant of the grids (only mass, variant and Top element differ)."""
import csv, sys, os, math, statistics as st, itertools
D = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "athigh")
sys.path.insert(0, D)
from athigh_tables import cls
main = list(csv.DictReader(open(os.path.join(D, "athigh_main.csv"))))
real = list(csv.DictReader(open(os.path.join(D, "athigh_real.csv"))))
P_KW, V_L, TMAX, AMB = 10.5, 197.0, 1300.0, 19.0
FH_K = 120.0   # BOOT_PI_FH_K_CPM_L_PER_KW
R = FH_K * P_KW / V_L            # C/min full power, cold
CAP_H, WARN85 = 16.0, 13.6

def phases(r):
    try: p = [float(x) for x in r["phase_start_s"].split("/")]
    except Exception: return None
    return p
def fnum(x):
    try: return float(x)
    except Exception: return float("nan")

def sched_h(T):
    """fixed, schedule-given part: candle (80 C/h to 120 C + 1 h) + ramp (150 C/h to T_cp = 19+0.75(T-19)) + 55 min hold"""
    tcp = AMB + 0.75 * (T - AMB)
    return (120 - AMB) / 80.0 + 1.0 + (tcp - 120) / 150.0 + 55 / 60.0, tcp

def e_sp(T, a_tau, dmax):
    """size/power/max estimate (h). q(T)=dmax*P*(T-20)/(Tmax-20) is the loss prior (rated power holds Tmax at duty dmax); C=P/R is the heat capacity from the expected first-heat rate;
    the climb runs at the net rate of the prior (capped 150 C/h, last 30 C at 30 C/h like autotune_az_estimate_s); settle + dwell + relay = a_tau * tau(T), tau = C (T-20)/q(T)."""
    fixed, tcp = sched_h(T)
    # climb: integrate T_cp -> T at min(150, 0.6*net rate); net rate (C/h) = R*60*(1 - q(T)/P)
    t, x = 0.0, tcp
    while x < T:
        q = dmax * (x - 20) / (TMAX - 20)
        net = max(R * 60 * (1 - q), 5.0)
        step = min(5.0, T - x)
        rate = min(150.0, 0.6 * net)
        if x > T - 30: rate = min(rate, 30.0)
        t += step / rate; x += step
    C = P_KW * 1000 / (R / 60)       # J/C
    UA = dmax * P_KW * 1000 / (TMAX - 20)
    tau_h = C / UA / 3600
    return fixed + t + a_tau * tau_h, tau_h

def table():
    rows = []
    for g, rs in (("main", main), ("real", real)):
        for r in rs:
            T = int(r["T_stated"]); c = cls(r); h = fnum(r["end_h"])
            rows.append(dict(g=g, v=r["v"], ct=int(r["ctot"]), top=r["top"], T=T, c=c, h=h, e0=fnum(r["start_est_h"]), fl=r.get("flag_names", ""), reason=r.get("reason", "")))
    return rows
rows = table()
# runs that "ran their course": result stored or finished blocked for a reason other than a forced stop (reach stop, checkpoint stop, relay trip)
def course(r):
    if r["c"] in ("A", "L"): return True
    if r["c"] == "B" and "REACH_STOP" not in r["fl"]: return True
    return False
def stat(errs):
    return (st.mean(errs), st.mean(abs(e) for e in errs), max(errs, key=abs), len(errs)) if errs else (float("nan"),) * 3 + (0,)
if __name__ == "__main__":
    print("R_est = %.2f C/min (120 x %.1f kW / %.0f L)" % (R, P_KW, V_L))
    print("classes:", {g: {c: sum(1 for r in rows if r["g"] == g and r["c"] == c) for c in "ALBSNR"} for g in ("main", "real")})
    # (1) stated-T-only estimate
    for g in ("main", "real"):
        rs = [r for r in rows if r["g"] == g and course(r)]
        m, ma, w, n = stat([r["e0"] - r["h"] for r in rs])
        print("today estimate, %s, ran-their-course n=%d: mean(est-actual) %+.2f h, mean abs %.2f, worst %+.2f" % (g, n, m, ma, w))
    # (2) best possible function of T alone (= any size/power/max estimator on these grids): per-T mean of the OTHER plants (leave one plant out)
    for g in ("main", "real"):
        rs = [r for r in rows if r["g"] == g and course(r)]
        errs = []
        for r in rs:
            o = [x["h"] for x in rs if x["T"] == r["T"] and x is not r]
            if o: errs.append(st.mean(o) - r["h"])
        m, ma, w, n = stat(errs)
        print("best T-only (leave-one-plant-out), %s n=%d: mean %+.2f mean abs %.2f worst %+.2f" % (g, n, m, ma, w))
    # (3) physical size/power estimate, a_tau and dmax scanned; calibrate a_tau on main, test on real
    best = None
    for dmax in (0.6, 0.7, 0.8):
        for a in [x / 20 for x in range(0, 61)]:
            rs = [r for r in rows if r["g"] == "main" and course(r)]
            e = [e_sp(r["T"], a, dmax)[0] - r["h"] for r in rs]
            ma = st.mean(abs(x) for x in e)
            if best is None or ma < best[0]: best = (ma, dmax, a)
    print("physical estimate calibrated on main (one constant a_tau, dmax): mean abs %.2f h at dmax %.1f a_tau %.2f" % best)
    _, dmax, a = best
    for g in ("main", "real"):
        rs = [r for r in rows if r["g"] == g and course(r)]
        m, ma, w, n = stat([e_sp(r["T"], a, dmax)[0] - r["h"] for r in rs])
        print("physical, %s n=%d: mean %+.2f mean abs %.2f worst %+.2f" % (g, n, m, ma, w))
    print("tau_h at dmax %.1f: %.2f h; example estimates:" % (dmax, e_sp(1000, a, dmax)[1]), {T: round(e_sp(T, a, dmax)[0], 1) for T in (910, 1000, 1100, 1200, 1250, 1290)})
    # (4) per-T outcome table (what a T-only warning can see)
    print("\nper stated T: class counts (A/L stored, B blocked, S checkpoint stop, N relay trip) and end_h of no-result runs")
    for g in ("main", "real"):
        for T in (910, 1000, 1100, 1200, 1220, 1250, 1290):
            rs = [r for r in rows if r["g"] == g and r["T"] == T]
            ok = sum(1 for r in rs if r["c"] in "AL"); bad = [r for r in rs if r["c"] not in "AL"]
            long_bad = [r for r in bad if r["h"] >= 10]
            print(g, T, "n=%d stored=%d nores=%d (>=10h: %d)" % (len(rs), ok, len(bad), len(long_bad)), "e0=%.1f" % st.mean(r["e0"] for r in rs), "e_sp=%.1f" % e_sp(T, a, dmax)[0])
    # (5) warn rule "estimate over X h": per grid. 'bad' = a run that ends with no stored result after 10 h or more; 'good' = a stored result (A/L)
    print("\nwarn if estimate > X, per grid (bad = no stored result and ended at 10 h or later; good = stored result)")
    for g in ("main", "real", "all"):
        rs = [r for r in rows if g == "all" or r["g"] == g]
        bad = [r for r in rs if r["c"] not in "AL" and r["h"] >= 10]; good = [r for r in rs if r["c"] in "AL"]
        for X in (12, 13, 13.6, 14, 14.5, 15):
            for name, f in (("size/power", lambda r: e_sp(r["T"], a, dmax)[0]), ("today", lambda r: r["e0"])):
                w = [r for r in rs if f(r) > X]
                print(g, "n=%d" % len(rs), "X=%.1f" % X, name, "warned=%d; bad caught %d of %d; good wrongly warned %d of %d" % (len(w), sum(1 for r in w if r in bad), len(bad), sum(1 for r in w if r in good), len(good)))
