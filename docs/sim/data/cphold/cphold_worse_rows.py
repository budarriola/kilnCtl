#!/usr/bin/env python3
"""Rows (preset, seed) a candidate made worse than mode 0 by a hard criterion: newly refused (kind 4) or no result (kind 0), newly stopped (flags CP_STOP 0x1, TEST_STOP 0x80, REACH_STOP 0x4000),
the closed loop lost its reach (1 -> none) or tripped more, or the MISMATCH flag (0x400) newly set; plus per preset the cone excess worse by > 0.05.
usage: cphold_worse_rows.py out_dir mode ..."""
import csv, os, sys
d = sys.argv[1]
L = lambda m, s="": list(csv.DictReader(open(os.path.join(d, "m%s%s.csv" % (m, s)))))
b = {(r["preset"], r["seed"]): r for r in L("0")}
bp = {p["preset"]: p for p in L("0", "_presets")}
f = lambda x: float(x) if x not in ("", None) else float("nan")
for m in sys.argv[2:]:
    c = L(m); cp = {p["preset"]: p for p in L(m, "_presets")}
    hard, mm = [], []
    for r in c:
        y = b.get((r["preset"], r["seed"]))
        if not y: continue
        why = []
        kb, kc = y["kinds"].split("/"), r["kinds"].split("/")
        if "4" in kc and "4" not in kb: why.append("newly REFUSED")
        if "0" in kc and "0" not in kb: why.append("no result")
        fb, fc = int(y["flags"], 16), int(r["flags"], 16)
        for bit, nm in ((0x1, "CP_STOP"), (0x80, "TEST_STOP"), (0x4000, "REACH_STOP")):
            if fc & bit and not fb & bit: why.append("newly " + nm)
        if y.get("reach") == "1" and r.get("reach") != "1": why.append("closed loop lost reach")
        if y.get("trips", "0") in ("0", "") and r.get("trips", "0") not in ("0", ""): why.append("closed loop trips")
        if fc & 0x400 and not fb & 0x400: mm.append("%s s%s" % (r["preset"], r["seed"]))
        if why: hard.append("%s seed %s: %s" % (r["preset"], r["seed"], ", ".join(why)))
    worse = [p for p, q in cp.items() if p in bp and q.get("cone_hi_excess") and bp[p].get("cone_hi_excess") and (f(q["cone_hi_excess"]) - f(bp[p]["cone_hi_excess"]) > 0.05 or f(bp[p]["cone_lo_short"]) - f(q["cone_lo_short"]) > 0.05)]
    print("== mode %s: %d hard-worse rows; MISMATCH newly set in %d rows; presets with cone excess worse > 0.05: %s" % (m, len(hard), len(mm), ", ".join(worse) or "none"))
    for h in hard: print("   " + h)
