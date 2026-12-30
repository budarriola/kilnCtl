#!/usr/bin/env python3
"""Q2 table: the checkpoint hold duty u_cp (and the planning copy u_plan) shifted by a fixed error on every zone, against the unbiased run of the same presets and seeds (same noise, same hold).
    python cphold_bias_table.py base.csv out_dir_with_parsed_bias_csvs  (files bias<value>.csv)"""
import csv, glob, os, sys
def load(p): return list(csv.DictReader(open(p)))
base = {(r["preset"], r["seed"]): r for r in load(sys.argv[1])}
bp = {p["preset"]: p for p in load(sys.argv[1].replace(".csv", "_presets.csv"))}
f = lambda x: float(x) if x not in ("", None) else float("nan")
print("bias | rows | state/kinds changed | refused or stopped newly | T_test moved >1 C (mean abs / max C) | mismatch flag (0x400) set / cleared | run time change mean / min / max h | closed loop over/under moved >0.25 C | reach or trips changed | presets with cone worse >0.05")
for fn in sorted([x for x in glob.glob(os.path.join(sys.argv[2], "bias*.csv")) if not x.endswith("_presets.csv")], key=lambda x: float(os.path.basename(x)[4:-4])):
    b = os.path.basename(fn)[4:-4]
    rows = load(fn); cp = {p["preset"]: p for p in load(fn.replace(".csv", "_presets.csv"))}
    n = ch = newref = mm_set = mm_clr = cl = rt = 0; dT = []; dr = []
    for r in rows:
        y = base.get((r["preset"], r["seed"]))
        if not y: continue
        n += 1
        if r["state"] != y["state"] or r["kinds"] != y["kinds"]: ch += 1
        if ("4" in r["kinds"].split("/") and "4" not in y["kinds"].split("/")) or (r["state"] in ("5", "6") and r["state"] != y["state"]): newref += 1
        fr, fy = int(r["flags"], 16), int(y["flags"], 16)
        if fr & 0x400 and not fy & 0x400: mm_set += 1
        if fy & 0x400 and not fr & 0x400: mm_clr += 1
        if r["T_test"] != "nan" and y["T_test"] != "nan" and abs(f(r["T_test"]) - f(y["T_test"])) > 1.0: dT.append(abs(f(r["T_test"]) - f(y["T_test"])))
        dr.append((int(r["run_s"]) - int(y["run_s"])) / 3600.0)
        for k in ("m1_over", "m1_under"):
            if r.get(k) and y.get(k) and abs(f(r[k]) - f(y[k])) > 0.25: cl += 1; break
        if r.get("reach") != y.get("reach") or r.get("trips") != y.get("trips"): rt += 1
    worse = []
    for p, q in cp.items():
        o = bp.get(p)
        if not o or not q.get("cone_hi_excess") or not o.get("cone_hi_excess"): continue
        if f(q["cone_hi_excess"]) - f(o["cone_hi_excess"]) > 0.05 or f(o["cone_lo_short"]) - f(q["cone_lo_short"]) > 0.05: worse.append(p)
    print("%s | %d | %d | %d | %d (%.1f / %.1f) | %d / %d | %+.2f / %+.2f / %+.2f | %d | %d | %s" % (b, n, ch, newref, len(dT), (sum(dT) / len(dT)) if dT else 0, max(dT) if dT else 0, mm_set, mm_clr, sum(dr) / len(dr), min(dr), max(dr), cl, rt, ", ".join(worse) or "none"))
