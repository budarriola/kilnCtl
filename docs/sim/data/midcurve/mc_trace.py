#!/usr/bin/env python3
"""MIDCURVE Q1: per autotune run, the checkpoint point (T_cp, u_cp) and the dwell point (T_test, u_inf) of each zone as the engine saw them, against the
plant's true steady duty at those temperatures (steady.exe, all three readings at T), and the two-point test of the middle zone.
usage: mc_trace.py <steady.exe> <run_dir> [bracket]   (run_dir holds at_*.txt written by at3_run.py with KILN_MIDCURVE=1)"""
import re, sys, glob, subprocess, json, os
STEADY, RD = sys.argv[1], sys.argv[2]; BR = sys.argv[3] if len(sys.argv) > 3 else "nom"
TA = 23.2
def k4(t): return (t + 273.15) ** 4
def truth(ts):
    o = subprocess.run([STEADY, BR] + ["%.1f" % t for t in ts], capture_output=True, text=True, env=dict(os.environ, PSCALE="1")).stdout
    out = []
    for l in o.splitlines():
        m = re.search(r"duty ([-\d.]+) ([-\d.]+) ([-\d.]+) pW ([-\d.]+) ([-\d.]+) ([-\d.]+) tot ([-\d.]+)", l)
        out.append([float(m.group(i)) for i in (1, 2, 3, 7)] if m else None)
    return out
def two_pt(t1, u1, t2, u2):
    a1, b1 = t1 - TA, (k4(t1) - k4(TA)) * 1e-9; a2, b2 = t2 - TA, (k4(t2) - k4(TA)) * 1e-9
    det = a1 * b2 - a2 * b1
    return (u1 * b2 - u2 * b1) / det, (a1 * u2 - a2 * u1) / det * 1e-9
rows = []
for f in sorted(glob.glob(os.path.join(RD, "at_*.txt"))):
    txt = open(f).read(); mc = [l for l in txt.splitlines() if l.startswith("MC ") and " ph 4 " in l]
    if not mc: continue
    l = mc[-1]; m = re.search(r"t_cp ([\d.]+) t_test ([\d.]+)", l)
    zs = re.findall(r"z(\d) rd ([\d.]+) u_cp ([-\d.na]+) uinf ([-\d.na]+) wmean ([-\d.na]+) ok (\d) conv (\d) two_pt (\d)", l)
    res = re.findall(r"result zone (\d) \(\w+\): kind \d+ flags 0x\w+ K ([\d.]+) C", txt)
    tcp, tt = float(m.group(1)), float(m.group(2))
    uinf = [(tt - TA) / float(k) for _, k in res] if len(res) == 3 else [float(z[3]) for z in zs]
    ucp = [float(z[2]) for z in zs]; tr = truth([tcp, tt])
    name = os.path.basename(f)[3:-4]
    r = dict(run=name, t_cp=tcp, t_test=tt, u_cp=ucp, u_inf=uinf, two_pt=[int(z[7]) for z in zs], true_cp=tr[0][:3], true_test=tr[1][:3], true_tot_cp=tr[0][3], true_tot_test=tr[1][3])
    # middle ratio test (two-point needs radiative bound <= u_cp/u_inf <= linear bound)
    a1, b1 = tcp - TA, k4(tcp) - k4(TA); a2, b2 = tt - TA, k4(tt) - k4(TA)
    r["lin_bound"] = a1 / a2; r["rad_bound"] = b1 / b2
    r["ratio_engine"] = ucp[1] / uinf[1]; r["ratio_true"] = tr[0][1] / tr[1][1]
    rows.append(r)
json.dump(rows, open(os.path.join(RD, "mc_trace.json"), "w"), indent=1)
print("%-28s %6s %6s | %-22s %-22s | %-21s %-21s | mid ratio engine / true / bounds(rad..lin)" % ("run", "T_cp", "T_test", "u_cp b/m/t", "u_inf b/m/t", "true@cp", "true@test"))
for r in rows:
    f3 = lambda v: "/".join("%.3f" % x for x in v)
    print("%-28s %6.0f %6.0f | %-22s %-22s | %-21s %-21s | %.2f / %.2f / %.2f..%.2f" % (r["run"], r["t_cp"], r["t_test"], f3(r["u_cp"]), f3(r["u_inf"]), f3(r["true_cp"]), f3(r["true_test"]), r["ratio_engine"], r["ratio_true"], r["rad_bound"], r["lin_bound"]))
