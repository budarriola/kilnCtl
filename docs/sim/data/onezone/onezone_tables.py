#!/usr/bin/env python
"""Tables for ONEZONE_STUDY.md from onezone_run.py CSVs. usage: onezone_tables.py main.csv [real.csv ...]"""
import csv, sys, collections
def cls(r):
    f = r.get("flag_names", "")
    if r["start"] == "REFUSED": return "refused"
    if "CP_STOP" in f: return "checkpoint stop (no result)"
    if r.get("autotune_trips", "0") not in ("0", ""): return "tripped"
    if r["blocked"] == "yes": return "finished, blocked (flags)"
    try:
        if float(r["T_taken"]) < float(r["T_stated"]) - 0.5: return "accepted, test lower than stated"
    except ValueError: pass
    return "accepted at stated level"
for path in sys.argv[1:]:
    rows = list(csv.DictReader(open(path)))
    print("##", path, len(rows), "rows")
    c = collections.Counter((r["ct"], cls(r)) for r in rows)
    for k in sorted(c): print("  ct", k[0], k[1], c[k])
    c = collections.Counter(cls(r) for r in rows if r["ct"] == "0")
    print("  by stated T (ct 0):")
    for T in sorted({int(r["T_stated"]) for r in rows}):
        sub = [r for r in rows if int(r["T_stated"]) == T and r["ct"] == "0"]
        cc = collections.Counter(cls(r) for r in sub)
        hrs = [float(r["end_h"]) for r in sub if r.get("end_h") and "CP_STOP" not in r.get("flag_names", "")]
        print("   %5d: %s | hours of completed runs min %.1f max %.1f | start est %s h engine est %s h" % (T, dict(cc), min(hrs) if hrs else 0, max(hrs) if hrs else 0, sub[0]["start_est_h"] if "CP_STOP" not in sub[0].get("flag_names", "") else "", sub[0]["engine_est_h"]))
    diff = 0
    byk = {}
    for r in rows: byk.setdefault((r["plant"], r["ctot"], r["power"], r["T_stated"]), {})[r["ct"]] = r
    for k, d in byk.items():
        if "0" in d and "1" in d:
            a, b = d["0"], d["1"]
            if any(a.get(x) != b.get(x) for x in ("flags", "end_h", "T_taken", "Kp", "Ti", "autotune_trips")): diff += 1
    print("  autotune result differs between no-CT and CT rows in", diff, "of", sum(1 for d in byk.values() if len(d) == 2), "pairs")
    print("  firings (accepted/saved runs only: accepted at stated, lower-test, blocked-with-gains)")
    for ct in ("0", "1"):
        n = 0; out = 0; trips = 0; nf = 0; worst = 0.0; worst_over = 0.0
        for r in rows:
            if r["ct"] != ct or "c6h0_cone" not in r: continue
            n += 1
            for k in ("c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10"):
                if k + "_cone" not in r: continue
                nf += 1
                if r[k + "_cone"] == "": continue
                v = float(r[k + "_cone"])
                if abs(v) > 0.35: out += 1
                worst = max(worst, abs(v))
                if r[k + "_trips"] not in ("0", ""): trips += 1
        print("   ct %s: %d rows with firings, %d firings, %d outside 0.35 cone, worst |cone| %.2f, %d firings with a count-mode trip" % (ct, n, nf, out, worst, trips))

# ---- compact matrix (ct 0; ct 1 identical): per plant, power and mass the outcome at each stated temperature ----
def matrix(path):
    rows = [r for r in csv.DictReader(open(path)) if r["ct"] == "0"]
    Ts = sorted({int(r["T_stated"]) for r in rows})
    print("\n## matrix", path, "(A = accepted at stated level, L = test lower than stated (T taken), B = finished but blocked by a flag, S = checkpoint stop (no result); hours of the run)")
    print("plant | mass J/C | power | " + " | ".join(str(T) for T in Ts))
    keys = sorted({(r["plant"], int(r["ctot"]), r["power"]) for r in rows})
    for k in keys:
        cells = []
        for T in Ts:
            r = [x for x in rows if (x["plant"], int(x["ctot"]), x["power"], int(x["T_stated"])) == (k[0], k[1], k[2], T)][0]
            c = cls(r)
            tag = {"accepted at stated level": "A", "accepted, test lower than stated": "L%s" % r["T_taken"], "finished, blocked (flags)": "B", "checkpoint stop (no result)": "S", "tripped": "X", "refused": "R"}[c]
            cells.append("%s %s h" % (tag, r["end_h"]))
        print("%s | %d | %s | %s" % (k[0], k[1], k[2], " | ".join(cells)))
for p in sys.argv[1:]:
    matrix(p)
