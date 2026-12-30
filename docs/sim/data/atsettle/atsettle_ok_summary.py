#!/usr/bin/env python3
"""ownerkiln rows of ATSETTLE modes against mode 0. usage: atsettle_ok_summary.py ok_all.csv mode [mode ...]
Per (bracket, current sensors, level): settle h, end of run (min), kinds, storable class; names rows that got worse (storable class lower, or end later by > 5 min, or peak over today's by > 1 C)
and the firing rows' cone error change (worse = any zone's |cone error| larger by > 0.05)."""
import csv, sys, re
R = list(csv.DictReader(open(sys.argv[1])))
rank = {"automatic": 2, "on request": 1, "no": 0}
def lvl(r):
    t = r["row"]
    if t.startswith("AUTOTUNE") and "SHADOW" not in t: return "cone6" if "cone 6" in t else "default"
def at(m):
    d = {}
    for r in R:
        if r["mode"] == m and lvl(r) and (r["bracket"], r["ct"], lvl(r)) not in d: d[(r["bracket"], r["ct"], lvl(r))] = r
    return d
def fire(m):
    d = {}
    for r in R:
        if r["mode"] == m and r["row"].startswith("FIRING") and r["cone"]:
            k = (r["bracket"], r["ct"]); d.setdefault(k, r)
    return d
b, bf = at("0"), fire("0")
cn = lambda s: [float(x) for x in re.findall(r"[-+]?\d+\.?\d*", s)]
for m in sys.argv[2:]:
    c, cf = at(m), fire(m)
    print("== mode %s against 0 (rows: bracket ct level: settle h, end min, kinds, storable)" % m)
    sv = []; worse = []
    for k in sorted(b):
        if k not in c: continue
        x, y = b[k], c[k]
        e0, e1 = x["end_min"], y["end_min"]
        d = (int(e1) - int(e0)) if e0 and e1 else None
        if d is not None and x["state"] == "DONE" and y["state"] == "DONE" and x["kinds"] != "NONE/NONE/NONE": sv.append(d)
        flag = []
        if rank.get(y["storable"], 0) < rank.get(x["storable"], 0): flag.append("WORSE storable %s -> %s" % (x["storable"], y["storable"]))
        elif rank.get(y["storable"], 0) > rank.get(x["storable"], 0): flag.append("better storable %s -> %s" % (x["storable"], y["storable"]))
        if d is not None and d > 5: flag.append("later by %d min" % d)
        try:
            if float(y["peak"]) > float(x["peak"]) + 1: flag.append("peak %s -> %s" % (x["peak"], y["peak"]))
        except ValueError: pass
        if flag and any(f.startswith(("WORSE", "later", "peak")) for f in flag): worse.append(k)
        print("  %-5s %-3s %-7s settle %-5s -> %-5s end %s -> %s (%s) T_test %s -> %s kinds %s -> %s [%s -> %s] %s" % (k[0], k[1], k[2], x["settle_h"], y["settle_h"], e0, e1, ("%+d" % d) if d is not None else "?", x["T_test"], y["T_test"], x["kinds"][:7], y["kinds"][:7], x["storable"], y["storable"], "; ".join(flag)))
    if sv: print("  mean end change over rows with a result in both: %+.0f min (%d rows)" % (sum(sv) / len(sv), len(sv)))
    for k in sorted(bf):
        if k in cf:
            a1, a2 = cn(bf[k]["cone"]), cn(cf[k]["cone"])
            if len(a1) == 3 and len(a2) == 3:
                w = max(abs(q) - abs(p) for p, q in zip(a1, a2))
                print("  fire %-5s %-3s cone %s -> %s%s" % (k[0], k[1], bf[k]["cone"], cf[k]["cone"], "  WORSE by %.2f" % w if w > 0.05 else ""))
        elif k in bf: print("  fire %s %s: today %s, mode %s has no firing (nothing stored)" % (k[0], k[1], bf[k]["cone"], m))
    for k in cf:
        if k not in bf: print("  fire %s %s: only in mode %s: %s" % (k[0], k[1], m, cf[k]["cone"]))
