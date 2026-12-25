#!/usr/bin/env python3
"""Accepted hold duty against the plant truth (detail.py outputs). an_hold_err.py FILE...
truth(T_test) = linear inter/extrapolation of the 'HOLD true at T C: ok' points (NOCONV points are not used; above about 900 C on ownerkiln the truth is extrapolated from the 800 and 900 C points)."""
import re, sys
for f in sys.argv[1:]:
    t = open(f).read()
    pts = {}
    for m in re.finditer(r"HOLD true at (\d+) C: (ok|NOCONV) ([\d.]+) ([\d.]+) ([\d.]+)", t):
        if m.group(2) == "ok": pts[int(m.group(1))] = [float(m.group(i)) for i in (3, 4, 5)]
    ks = sorted(pts)
    m = re.search(r"DWELL_FINISH soaked (\d) dwell_n (\d+) t_test ([\d.]+)", t)
    if not m: print(f, "no dwell"); continue
    tt = float(m.group(3))
    lo, hi = (ks[-2], ks[-1]) if tt > ks[-1] else max(((a, b) for a, b in zip(ks, ks[1:]) if a <= tt <= b), key=lambda x: 0)
    tru = [pts[lo][z] + (pts[hi][z] - pts[lo][z]) * (tt - lo) / (hi - lo) for z in range(3)]
    zs = re.findall(r"zone (\d) dz_ok (\d) dz_soaked (\d) dz_conv (\d) u_inf ([\d.]+) wmean ([\d.]+)", t)
    s = "%s soaked %s dwell %d min T_test %.1f truth(%d-%d C pts) %s |" % (f.split("atp3b_det_")[-1], m.group(1), int(m.group(2)) * 10 // 60, tt, lo, hi, " ".join("%.3f" % x for x in tru))
    for z in zs:
        u, wm = float(z[4]), float(z[5]); k = int(z[0])
        s += " z%s u_inf %.4f (%+.4f, %+.1f%%) wmean %.4f (%+.4f) |" % (z[0], u, u - tru[k], 100 * (u - tru[k]) / tru[k], wm, wm - tru[k])
    print(s)
