#!/usr/bin/env python3
"""Replay of candidate A (second chance on the last W minutes) on the real run log (read only). usage: replay_A.py LOG_READINGS_CSV
Zones in the log: z0 = top, z1 = middle, z2 = bottom (as in the ATDWELL study). Local time = UTC - 8 h. Today's dwell clock starts 12:24 AM local (08:24 UTC).
Today's rule = fit.today() (a port of the firmware's fit, stationarity and convergence tests, 10 s samples, ATDWELL fit.py); the full history from the dwell clock start is fitted at every 10 min check from 90 min."""
import sys, csv, datetime as dt, numpy as np
sys.path.insert(0, __file__.rsplit("/", 1)[0] if "/" in __file__ else ".")
from fit import today
def f(x):
    try: return float(x)
    except: return None
rows = []
for r in csv.DictReader(open(sys.argv[1])):
    if r["at_phase"] != "dwell": continue
    t = dt.datetime.strptime(r["time_iso"], "%Y-%m-%dT%H:%M:%SZ")
    rows.append((t, [f(r["z%d_duty" % z]) for z in range(3)], f(r["ch2_temp_c"])))
t0 = dt.datetime(2026, 12, 26, 8, 24, 0)
rows = [r for r in rows if r[0] >= t0 and all(v is not None for v in r[1])]
T = [r[0] for r in rows]; D = np.array([r[1] for r in rows]); raw = np.array([r[2] if r[2] is not None else np.nan for r in rows]); N = len(rows)
loc = lambda t: (t - dt.timedelta(hours=8)).strftime("%I:%M %p").lstrip("0")
print("log read: dwell samples from dwell clock start %s to %s local (%d samples, %.0f min)" % (loc(T[0]), loc(T[-1]), N, N / 6.0))
# disturbed mask of the top zone (the study's rule: 5 min mean |step| of the raw reading over 1.4 C, 2 min margin)
st = np.abs(np.diff(raw, prepend=raw[0])); ma = np.convolve(np.nan_to_num(st), np.ones(30) / 30, "same"); bad = np.convolve(ma > 1.4, np.ones(25), "same") > 0
def final_ref(win_min):
    w = win_min * 6; out = []
    for z in range(3):
        a = N - w; y = D[a:, z]; m = ~bad[a:] if z == 0 else np.ones(len(y), bool)
        out.append(y[m].mean())
    return out
fin30, fin60 = final_ref(30), final_ref(60)
names = ["top", "middle", "bottom"]
print("final values in the log now (mean of last 30 min / last 60 min, top without disturbed samples):")
for z in range(3): print("  %-6s %.4f / %.4f" % (names[z], fin30[z], fin60[z]))
def trend_ok(y, W, tol=3.0, tau_cp=1000.0):
    S = int(min(max(0.3 * tau_cp / 10.0, 90), W * 6 / 2))
    m2 = y[-S:].mean(); m1 = y[-2 * S:-S].mean()
    ex = (m2 - m1) / (S * 10.0) * 7200.0
    return abs(ex) <= 0.01 * tol * m2, 100 * ex / m2
def check(b, D_min, W_min):
    """verdict at a check with b samples of the dwell store: (accepted by today's rule, accepted by A, per-zone u, source)"""
    full = [today(D[:b, z]) for z in range(3)]
    fa = [x is not None and x["acc"] for x in full]
    if all(fa): return True, True, [x["u"] for x in full], ["full"] * 3, None
    if b < D_min * 6 or b < 2 * W_min * 6: return False, False, None, None, None
    us, src, info = [], [], []
    for z in range(3):
        if fa[z]: us.append(full[z]["u"]); src.append("full"); continue
        wy = D[b - W_min * 6:b, z]
        x = today(wy)
        ok, tr = trend_ok(D[:b, z], W_min)
        info.append((names[z], x is not None and x["acc"], round(tr, 2), ok))
        if x is not None and x["acc"] and ok: us.append(x["u"]); src.append("window")
        else: us.append(None); src.append("none")
    return False, all(s != "none" for s in src), us, src, info
print("\nreplay: first 10 min check at which each rule accepts (clock = local time of the check)")
for D_min in (120, 150):
    for W_min in (60, 90):
        res = None
        for b in range(540, N + 1, 60):
            ta, aa, us, src, info = check(b, D_min, W_min)
            if aa: res = (b, ta, us, src); break
        if res is None: print("  A D=%d W=%d: not accepted within the log (%d min of dwell)" % (D_min, W_min, N // 6)); continue
        b, ta, us, src = res
        print("  A D=%d W=%d: accepts at %s (%d min of dwell, %d min after the 1:52 AM disturbance end), today's rule at the same check: %s; duties top/mid/bot %s, sources %s; error against final(30 min): %s %%"
              % (D_min, W_min, loc(T[b - 1]), b // 6, round((T[b - 1] - dt.datetime(2026, 12, 26, 9, 52, 0)).total_seconds() / 60), "accepts" if ta else "refuses",
                 "/".join("%.4f" % u for u in us), "/".join(src), "/".join("%+.1f" % (100 * (us[z] / fin30[z] - 1)) for z in range(3))))
print("\ntoday's rule alone: first accepting check:")
for b in range(540, N + 1, 60):
    full = [today(D[:b, z]) for z in range(3)]
    if all(x is not None and x["acc"] for x in full): print("  accepts at %s with %s" % (loc(T[b - 1]), "/".join("%.4f" % x["u"] for x in full))); break
else: print("  no acceptance within the log; last check %s: per zone accepted %s" % (loc(T[(N // 60) * 60 - 1]), [bool(x and x["acc"]) for x in [today(D[:(N // 60) * 60, z]) for z in range(3)]]))
