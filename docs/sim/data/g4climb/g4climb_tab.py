#!/usr/bin/env python3
"""Tables of the g4climb study from the CSV files of g4climb_rows.py / g4climb_at.py (docs/sim/G4CLIMB_STUDY.md).
  python g4climb_tab.py DIR   (reads dev_fire.csv, m1_fire.csv, m2_fire.csv, m4_fire.csv, dev_flt.csv, m*_flt.csv, dev_at.csv; prints the tables)"""
import csv, collections, os, sys
D = sys.argv[1]


def load(n):
    p = os.path.join(D, n)
    return list(csv.DictReader(open(p))) if os.path.exists(p) else None


def key(r):
    return (r["plant"], r["strength"], r["ct"], r["cone"], r["ramp"], r["fault"])


def cls(r):
    return r["state"] + ("/" + (r["guard"].split() or ["?"])[0] if r["state"] == "FAULT" else "")


def worst(r):
    v = [abs(float(r[c])) for c in ("cone0", "cone1", "cone2") if r[c] not in ("", "nan", "-nan")]
    return max(v) if v else float("nan")


dev = load("dev_fire.csv")
print("== healthy matrix: outcome counts, dev ==")
c = collections.Counter((r["plant"], r["state"]) for r in dev)
for pl in ("z3_nom", "z3_low", "z3_asrun", "z1_nom", "small"):
    print("%-9s" % pl, {s: n for (p, s), n in sorted(c.items()) if p == pl})
print("by strength", {s: dict(collections.Counter(r["state"] for r in dev if r["strength"] == s)) for s in ("1.0", "0.9", "0.8", "0.7", "0.6")})
print("by guard of the fault", dict(collections.Counter(r["guard"] for r in dev if r["state"] == "FAULT")))
print("by ct x state", {ct: dict(collections.Counter(r["state"] for r in dev if r["ct"] == ct)) for ct in ("1", "0")})
fl = [r for r in dev if r["state"] == "FAULT" and r["climb_cpm"]]
print("fault rows with climb in [0,0.6) C/min at the end: %d of %d; mean climb %.2f" % (sum(1 for r in fl if -1 < float(r["climb_cpm"]) < 0.6), len(fl), sum(float(r["climb_cpm"]) for r in fl) / max(1, len(fl))))
for m in ("m1", "m2", "m4"):
    cand = load(m + "_fire.csv")
    if not cand:
        continue
    cd = {key(r): r for r in cand}
    chg = collections.Counter(); wor = 0; improved = 0; worse = []
    for r in dev:
        n = cd[key(r)]
        a, b = cls(r), cls(n)
        if a != b:
            chg[(a, b)] += 1
        if r["state"] == n["state"] == "FINISHED" and abs(worst(r) - worst(n)) > 0.01:
            worse.append(("FINISHED row changed", key(r)))
    print("\n== candidate %s vs dev (healthy matrix, %d rows): changed rows ==" % (m, len(dev)))
    for k, v in sorted(chg.items()):
        print("  %s -> %s: %d" % (k[0], k[1], v))
    print("  outcome totals", dict(collections.Counter(cls(r) for r in cand)))
    print("  finished rows whose cone changed:", len(worse))
    # cone effect on changed fault -> short rows
    d_ = [(worst(r), worst(cd[key(r)])) for r in dev if r["state"] == "FAULT" and cd[key(r)]["state"] == "FINSHORT"]
    print("  fault->short rows: %d; mean worst cone error dev %.2f -> cand %.2f (the same: the run ends at the same moment)" % (len(d_), sum(a for a, b in d_) / max(1, len(d_)), sum(b for a, b in d_) / max(1, len(d_))))
print("\n== real faults: dev vs candidates (state, minutes from injection to end) ==")
fd = load("dev_flt.csv")
if fd:
    fm = {m: {key(r): r for r in (load(m + "_flt.csv") or [])} for m in ("m1", "m2", "m4")}
    print("plant strength ct fault: dev | m1 | m2 | m4")
    for r in fd:
        k = key(r)
        row = [cls(r) + " %s" % r["delay_min"]] + [(cls(fm[m][k]) + " %s" % fm[m][k]["delay_min"]) if k in fm[m] else "-" for m in ("m1", "m2", "m4")]
        print(r["plant"], r["strength"], r["ct"], r["fault"].replace("RX_FAULT=", "").replace(",RX_FAULT_AT=", "@"), "|", " | ".join(row))
at = load("dev_at.csv")
if at:
    print("\n== autotune matrix (dev) ==")
    print(dict(collections.Counter((r["state"], r["who"] and r["trip"].split()[0]) for r in at)))
    for r in at:
        if r["state"] != "DONE":
            print(" ", r["plant"], r["strength"], "ct", r["ct"], "cone", r["cone"], r["state"], r["who"], r["trip_h"], r["trip"][:70], r["node_c"])

# ---- compact grid: per plant and sensor setting, per strength: finished / finished short / faulted(guard 4 + guard 1) / unfinished over the 6 rows (cone 6, 10 x slow, med, fast)
def grid(rows, title):
    print("\n== %s: finished/short/fault g4+g1/unfinished per 6 rows ==" % title)
    for pl in ("z3_nom", "z3_low", "z3_asrun", "z1_nom", "small"):
        for ct in ("1", "0"):
            cells = []
            for s in ("1.0", "0.9", "0.8", "0.7", "0.6"):
                sel = [r for r in rows if r["plant"] == pl and r["ct"] == ct and r["strength"] == s]
                n = collections.Counter(r["state"] for r in sel)
                g4 = sum(1 for r in sel if r["state"] == "FAULT" and r["guard"].startswith("g4")); g1 = sum(1 for r in sel if r["state"] == "FAULT" and r["guard"].startswith("g1"))
                cells.append("%d/%d/%d+%d/%d" % (n["FINISHED"], n["FINSHORT"], g4, g1, n["UNFINISHED"]))
            print("%-9s ct%s  %s" % (pl, ct, "   ".join(cells)))
grid(dev, "dev")
for m in ("m1", "m2", "m4"):
    cr = load(m + "_fire.csv")
    if cr:
        grid(cr, m)
print("\n== fault rows (healthy-plant faults injected, both tables) whose label changed from FAULT ==")
for m in ("m1", "m2", "m4"):
    n = tot = 0; delay = []
    for fn in ("flt", "plt"):
        d0 = load("dev_%s.csv" % fn) or []; c0 = {key(r): r for r in (load("%s_%s.csv" % (m, fn)) or [])}
        for r in d0:
            if not r["fault"]:
                continue
            tot += 1
            x = c0.get(key(r))
            if x and x["state"] == "FINSHORT" and r["state"] == "FAULT":
                n += 1
            if x and r["delay_min"] and x["delay_min"]:
                delay.append(float(x["delay_min"]) - float(r["delay_min"]))
    print("%s: %d of %d injected-fault rows end finished short instead of faulted; largest end-time change vs dev %.1f min, smallest %.1f min" % (m, n, tot, max(delay) if delay else 0, min(delay) if delay else 0))
