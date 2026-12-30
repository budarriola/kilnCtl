#!/usr/bin/env python3
"""Compare a candidate sweep with the base sweep (parsed CSVs of atsettle_parse.py): hold and run time saved, rows whose result changed, presets whose cone excess got worse by > 0.05.
    python cphold_compare.py base.csv cand.csv [label]   (the *_presets.csv beside each is read too)"""
import csv, sys
def load(p): return list(csv.DictReader(open(p)))
b, c = load(sys.argv[1]), load(sys.argv[2])
bp, cp = load(sys.argv[1].replace(".csv", "_presets.csv")), load(sys.argv[2].replace(".csv", "_presets.csv"))
lab = sys.argv[3] if len(sys.argv) > 3 else c[0]["tag"]
bk = {(r["preset"], r["seed"]): r for r in b}
f = lambda x: float(x) if x not in ("", None) else float("nan")
hb = [(r, bk[(r["preset"], r["seed"])]) for r in c if (r["preset"], r["seed"]) in bk and r["settle_s"] not in ("","-1") and int(r["settle_s"]) > 0 and bk[(r["preset"], r["seed"])]["settle_s"] not in ("","-1") and int(bk[(r["preset"], r["seed"])]["settle_s"]) > 0]
print("== %s vs base: %d runs with a settle" % (lab, len(hb)))
if hb:
    sav = [(int(x["settle_s"]) - int(y["settle_s"])) / 60.0 for x, y in hb]
    print("settle: base mean %.1f min, cand mean %.1f min, saved mean %.1f min (min %.1f max %.1f); base over 1 h %d of %d, cand %d" % (
        sum(int(y["settle_s"]) for x, y in hb) / len(hb) / 60, sum(int(x["settle_s"]) for x, y in hb) / len(hb) / 60, -sum(sav) / len(sav), -max(sav), -min(sav),
        sum(1 for x, y in hb if int(y["settle_s"]) > 3600), len(hb), sum(1 for x, y in hb if int(x["settle_s"]) > 3600)))
    rs = [(int(y["run_s"]) - int(x["run_s"])) / 3600.0 for x, y in hb]
    print("total run: mean change %+.2f h (min %+.2f max %+.2f)" % (-sum(rs) / len(rs) * -1 if False else sum(-r for r in rs) / len(rs), min(-r for r in rs), max(-r for r in rs)))
chg = []
for r in c:
    y = bk.get((r["preset"], r["seed"]))
    if not y: continue
    d = []
    for k in ("state", "kinds", "T_test"):
        if r[k] != y[k]: d.append("%s %s -> %s" % (k, y[k], r[k]))
    if r["flags"] != y["flags"]: d.append("flags %s -> %s" % (y["flags"], r["flags"]))
    for k in ("m1_over", "m1_under"):
        if r.get(k) and y.get(k) and abs(f(r[k]) - f(y[k])) > 0.25: d.append("%s %s -> %s" % (k, y[k], r[k]))
    if r.get("reach") != y.get("reach") or r.get("trips") != y.get("trips"): d.append("reach/trips %s/%s -> %s/%s" % (y.get("reach"), y.get("trips"), r.get("reach"), r.get("trips")))
    if d: chg.append("%s seed %s: %s (settle %s -> %s s, run %d -> %d s)" % (r["preset"], r["seed"], "; ".join(d), y["settle_s"], r["settle_s"], int(y["run_s"]), int(r["run_s"])))
print("rows with a changed result (state, kinds, T_test, flags, closed loop over/under > 0.25 C, reach, trips): %d of %d" % (len(chg), len(c)))
for l in chg: print("  " + l)
bq = {p["preset"]: p for p in bp}
print("cone excess per preset (hi excess, lo shortfall; worse = larger hi excess or more negative lo shortfall by > 0.05):")
for p in cp:
    q = bq.get(p["preset"])
    if not q or not p.get("cone_hi_excess") or not q.get("cone_hi_excess"): continue
    dh = f(p["cone_hi_excess"]) - f(q["cone_hi_excess"]); dl = f(q["cone_lo_short"]) - f(p["cone_lo_short"])
    if dh > 0.05 or dl > 0.05: print("  WORSE %s: hi excess %s -> %s, lo shortfall %s -> %s" % (p["preset"], q["cone_hi_excess"], p["cone_hi_excess"], q["cone_lo_short"], p["cone_lo_short"]))
bf = {p["preset"]: set(p["fails"].split("; ")) for p in bp}
new = [(p["preset"], x) for p in cp for x in p.get("fails", "").split("; ") if x and x not in bf.get(p["preset"], set())]
print("gate FAIL lines not in the base run (single-preset runs print pooled-gate FAILs in the base too; only new ones count): %s" % ("; ".join("%s: %s" % n for n in new) if new else "none"))
