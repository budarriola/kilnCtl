#!/usr/bin/env python3
"""G3COAST gate (docs/sim/G3COAST_STUDY.md). usage: g3coast_compare.py <base_dir> <new_dir>
Healthy sets (grid h40 n3p41 n3): guard 3 trips before 3 h, rows that change. Weld sets (weld160 rweld14 rweld15 g3n_weld): a weld lost, or found later than 120 s / 10 C (true), listed row by row. Host simulation only."""
import sys, csv, os
b, n = sys.argv[1:3]
def rd(d, f):
    p = os.path.join(d, f)
    return list(csv.DictReader(open(p))) if os.path.exists(p) else []
def g3(r):
    try: return r["trip_guard"] == "guard 3" and float(r["trip_h"]) < 3.0
    except Exception: return False
tot = [0, 0, 0, 0]
for f in ("grid", "h40", "n3p41", "n3"):
    B = {r["key"]: r for r in rd(b, f + ".csv")}; N = {r["key"]: r for r in rd(n, f + ".csv")}
    cb = sum(g3(r) for r in B.values()); cn = sum(g3(r) for r in N.values())
    gone = [k for k in B if g3(B[k]) and k in N and not g3(N[k])]
    new = [k for k in N if g3(N[k]) and k in B and not g3(B[k])]
    other = [k for k in B if k in N and (B[k]["trip_guard"], B[k]["trip_zone"]) != (N[k]["trip_guard"], N[k]["trip_zone"]) and k not in gone and k not in new]
    print("%-6s rows %3d  guard3<3h base %3d new %3d  | no longer guard3: %d  newly guard3: %d  other change: %d" % (f, len(B), cb, cn, len(gone), len(new), len(other)))
    for k in new: print("   NEW   ", k, N[k]["trip_h"], N[k]["trip_text"][:60])
    for k in other[:5]: print("   other ", k, B[k]["trip_guard"], B[k]["trip_h"], "->", N[k]["trip_guard"], N[k]["trip_h"])
    if os.environ.get("LIST"): [print("   gone  ", k) for k in gone]
def num(x):
    try: return float(x)
    except Exception: return None
keys = {"weld160": ("plant", "inj", "ct", "seed"), "rweld14": ("plant", "scen", "inj", "zone", "ct"), "rweld15": ("plant", "scen", "inj", "zone", "ct"), "g3n_weld": ("grp", "v", "inj", "noise", "seed")}
for f, kc in keys.items():
    B = {tuple(r[c] for c in kc): r for r in rd(b, f + ".csv")}; N = {tuple(r[c] for c in kc): r for r in rd(n, f + ".csv")}
    lost = []; later = []; same = 0
    for k, rb in B.items():
        rn = N.get(k)
        if rn is None: continue
        tb, tn = num(rb.get("trip_s")), num(rn.get("trip_s"))
        if tb is None: continue
        if tn is None: lost.append(k); continue
        cb_ = num(rb.get("trip_trueC") or rb.get("trip_C")); cn_ = num(rn.get("trip_trueC") or rn.get("trip_C"))
        dt = tn - tb; dc = (cn_ - cb_) if cb_ is not None and cn_ is not None else 0.0
        if rb["trip_guard"] != rn["trip_guard"] or dt > 0 or abs(dc) > 0: later.append((k, rb["trip_guard"], tb, cb_, rn["trip_guard"], tn, cn_, dt, dc))
        else: same += 1
    bad = [x for x in later if x[7] > 120 or x[8] > 10]
    print("%-8s rows %3d  base detected %3d  identical %3d  changed %d  LOST %d  over 120 s or 10 C: %d" % (f, len(B), same + len(later) + len(lost), same, len(later), len(lost), len(bad)))
    for k in lost: print("   LOST ", k)
    for x in later: print("   later", x)
