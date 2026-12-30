#!/usr/bin/env python3
"""ownerkiln rows (cphold_ok_table.py CSV): per candidate mode against mode 0, per (bracket, current sensors, level): hold, end of run, outcome class (storable: automatic > on request > no),
and the firing rows' cone errors. Prints the rows that got worse or better by outcome class, and the cone change of firing rows (worse = |cone error| larger by > 0.05 on any zone).
usage: ok_summary.py table.csv mode [mode ...]"""
import csv, re, sys
R = list(csv.DictReader(open(sys.argv[1])))
class _R(dict):
    def __missing__(self, k): return self[k.strip()] if k.strip() in self else -1
rank = _R({"automatic": 2, "on request": 1, "no": 0, "": -1})
def lvl(r):
    t = r["row"]
    if t.startswith("AUTOTUNE"):
        if "SHADOW" in t: return None
        return "cone6" if "cone 6" in t else "default"
    return None
def at(mode):
    d = {}
    for r in R:
        if r["mode"] == mode and lvl(r): d[(r["bracket"], r["ct"], lvl(r))] = r
    return d
def fire(mode):
    d = {}
    for r in R:
        if r["mode"] == mode and r["row"].startswith("FIRING") and r["cone"]: d[(r["bracket"], r["ct"])] = r
    return d
def mins(s):
    m = re.match(r"(\d+) h (\d+) min", s); return int(m.group(1)) * 60 + int(m.group(2)) if m else None
b, bf = at("0"), fire("0")
for m in sys.argv[2:]:
    c, cf = at(m), fire(m)
    hs = [(int(b[k]["hold_s"]) - int(c[k]["hold_s"])) / 60 for k in c if k in b and b[k]["hold_s"] and int(b[k]["hold_s"]) > 0 and int(c[k]["hold_s"]) > 0]
    rs = [(mins(b[k]["end"]) - mins(c[k]["end"])) for k in c if k in b and mins(b[k]["end"]) and mins(c[k]["end"])]
    print("== mode %s: %d autotune rows with a hold; mean hold saved %.1f min; mean end-of-run change %+.0f min (positive = shorter)" % (m, len(hs), sum(hs) / len(hs) if hs else 0, sum(rs) / len(rs) if rs else 0))
    for k in sorted(c):
        if k not in b: continue
        x, y = b[k], c[k]
        if rank[y["storable"]] != rank[x["storable"]] or y["kinds"] != x["kinds"]:
            print("   %s: %s -> %s  [%s] (hold %s -> %s s)" % ("/".join(k), x["kinds"] + " " + x["storable"], y["kinds"] + " " + y["storable"], "WORSE" if rank[y["storable"]] < rank[x["storable"]] else ("better" if rank[y["storable"]] > rank[x["storable"]] else "kind change"), x["hold_s"], y["hold_s"]))
    for k in sorted(cf):
        if k in bf:
            a = [float(v) for v in re.findall(r"[-+]?\d+\.\d+", bf[k]["cone"])]; z = [float(v) for v in re.findall(r"[-+]?\d+\.\d+", cf[k]["cone"])]
            if len(a) == 3 and len(z) == 3 and max(abs(q) - abs(p) for p, q in zip(a, z)) > 0.05: print("   FIRING %s: cone %s -> %s  [WORSE by > 0.05 cone]" % ("/".join(k), bf[k]["cone"], cf[k]["cone"]))
            elif len(a) == 3 and len(z) == 3: print("   firing %s: cone %s -> %s" % ("/".join(k), bf[k]["cone"], cf[k]["cone"]))
        else: print("   firing %s: %s (no base firing row: base result had no gains to fire)" % ("/".join(k), cf[k]["cone"]))
    for k in sorted(bf):
        if k not in cf: print("   firing %s: base fired (%s), this mode has no firing row (nothing to fire)  [WORSE]" % ("/".join(k), bf[k]["cone"]))
