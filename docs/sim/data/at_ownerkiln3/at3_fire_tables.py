#!/usr/bin/env python3
"""Firing tables from fire_at_rows.jsonl. usage: at3_fire_tables.py <fire_rows.jsonl>"""
import json, sys, collections
rows = [json.loads(l) for l in open(sys.argv[1])]
order = ["default", "022", "018", "010", "06", "04", "1", "5", "6", "8", "10"]
def lvl(n): return n.split("|")[2] if n.count("|") >= 4 else n
def f(v): return "%+.2f" % v
def cell(g):
    ok = [r for r in g if "cone_err" in r]
    if not ok: return "no data"
    fin = sum(r.get("finished", 0) for r in g); tr = sum(r.get("trips", 0) for r in ok); flt = sum(r.get("faulted", 0) for r in g)
    worst = [max((r["cone_err"][z] for r in ok), key=abs) if True else 0 for z in range(3)]
    worst = [max([r["cone_err"][z] for r in ok], key=lambda x: abs(x)) for z in range(3)]
    h = [r["total_h"] for r in ok if "total_h" in r]
    return "%d of %d done, %d faulted; worst %s / %s / %s; %.1f to %.1f h; trips %d" % (fin, len(g), flt, f(worst[0]), f(worst[1]), f(worst[2]), min(h), max(h), tr)
groups = collections.defaultdict(list)
for r in rows:
    n = r["name"]; key = (n if n in ("setL", "benchB") else lvl(n), r["cl"], r["bracket"] if n in ("setL", "benchB") else "all")
    groups[key].append(r)
print("| gains | cone | bracket | outcome (worst case over the rows) |"); print("|---|---|---|---|")
for lv in order + ["setL", "benchB"]:
    for cone in ("04", "6", "10"):
        for br in (("nom", "low", "high") if lv in ("setL", "benchB") else ("all",)):
            g = groups.get((lv, cone, br))
            if g: print("| %s | %s | %s | %s |" % (lv, cone, br, cell(g)))
