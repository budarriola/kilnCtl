#!/usr/bin/env python3
"""stuckhold study: run every candidate over every row of a runs dir and write one csv line per (candidate, row, zone) hit.
Usage: stuckhold_report.py <runs_dir> <out.csv> [suffix]      (suffix '' or '_N' selects the plain or the noise 1.0 C + supply walk 0.03 sets)
Columns: cand,set,row,zone,t_det_s,delay_s,true_over_c   (delay and true_over only for the must-fire sets; true_over = true sensor-node temperature of
the zone minus the plan setpoint at the detection second)."""
import csv, glob, os, re, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from stuckhold_scan import load, stats

W = 15
G = dict(dmin=0.95, emin=2.0, rmax=1.0)
CANDS = {
    "E0_gate_only": dict(G),
    "X1_peers_vs_hold_start_0.02": dict(G, key="x1", thr=0.02),
    "X1_peers_vs_hold_start_0.00": dict(G, key="x1", thr=0.00),
    "X2_peers_vs_prev_window_0.02": dict(G, key="x2", thr=0.02),
    "X3_peers_below_model_0.00": dict(G, key="x3", thr=0.00),
    "X4_peers_since_windup_0.01": dict(G, key="x4", thr=0.01),
    "X4n_nobackoff_0.01": dict(G, key="x4", thr=0.01, nobo=True),
    "X4n_nobackoff_0.00": dict(G, key="x4", thr=0.00, nobo=True),
    "X4n_nobackoff_0.02": dict(G, key="x4", thr=0.02, nobo=True),
    "X4n_nobackoff_0.03": dict(G, key="x4", thr=0.03, nobo=True),
    "X1n_nobackoff_0.02": dict(G, key="x1", thr=0.02, nobo=True),
    "X1n_nobackoff_0.00": dict(G, key="x1", thr=0.00, nobo=True),
    "E0n_gate_nobackoff": dict(G, nobo=True),
    "X4_peers_since_windup_0.02": dict(G, key="x4", thr=0.02),
}
FIRE_SETS = ("stuck", "stuckdelay")
NF_SETS = ("matrix", "grid", "weak", "weakother", "drop", "stuckclean", "weakhold")

def files(runs, st):
    return [x for x in sorted(glob.glob(os.path.join(runs, st, "*.csv"))) if "summary" not in os.path.basename(x)]

def first_hit(d, s, cfg, after=None):
    g = s["inhold"] & (s["duty"] >= cfg["dmin"]) & (s["ct"] >= 1.5) & (s["err"] >= cfg["emin"]) & (s["rise"] < cfg["rmax"])
    if cfg.get("key"):
        with np.errstate(invalid="ignore"):
            g &= s[cfg["key"]] >= cfg["thr"]
    if cfg.get("nobo"): g &= s["nobo"]
    if after is not None: g &= d["t"] >= after
    idx = np.nonzero(g)[0]
    return int(idx[0]) if len(idx) else None

if __name__ == "__main__":
    runs, out = sys.argv[1], sys.argv[2]
    suf = sys.argv[3] if len(sys.argv) > 3 else ""
    rows = []
    for st in FIRE_SETS + NF_SETS:
        for f in files(runs, st + suf):
            name = os.path.basename(f)[:-4]
            d = load(f)
            injected = (d["inj"] > 0).any()
            inj = d["t"][np.argmax(d["inj"] > 0)] if injected else None
            zs = [int(re.search(r"__z(\d)", name).group(1))] if st in FIRE_SETS else [0, 1, 2]
            for z in zs:
                s = stats(d, z, W)
                for cn, cfg in CANDS.items():
                    i = first_hit(d, s, cfg, inj if st in FIRE_SETS else None)
                    if i is None: continue
                    t = d["t"][i]
                    if st in FIRE_SETS:
                        rows.append((cn, st, name, z, "%.0f" % t, "%.0f" % (t - inj), "%.1f" % (d["s%d" % z][i] - d["sp"][i])))
                    else:
                        rows.append((cn, st, name, z, "%.0f" % t, "", ""))
    with open(out, "w", newline="\n") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(["cand", "set", "row", "zone", "t_det_s", "delay_s", "true_over_c"])
        w.writerows(rows)
    print(len(rows), "hits written")
