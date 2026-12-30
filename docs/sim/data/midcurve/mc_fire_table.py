#!/usr/bin/env python3
"""MIDCURVE: table of firings by autotune level, candidate and cone: finished count, runs with guard trips, cone error per zone (min..max, bottom / middle / top) and hours.
usage: mc_fire_table.py <fire.jsonl> [more.jsonl ...]"""
import json, sys, collections
rows = [json.loads(l) for f in sys.argv[1:] for l in open(f)]
g = collections.OrderedDict()
for r in rows:
    tag, mode, lv, seed, br, cand = r["name"].split("|")
    lv = "1000" if tag == "t1000" else lv
    g.setdefault((lv, cand, r["cl"]), []).append(r)
def rng(v): return "%+.2f..%+.2f" % (min(v), max(v)) if v else "-"
print("%-8s %-22s %-4s %3s %4s %4s | %-15s %-15s %-15s | hours" % ("level", "candidate", "cone", "n", "fin", "trip", "bottom", "middle", "top"))
for (lv, cand, cl), rs in sorted(g.items(), key=lambda x: (x[0][0], x[0][2], x[0][1])):
    ce = [r["cone_err"] for r in rs if r.get("cone_err")]; h = [r["total_h"] for r in rs if r.get("total_h")]
    print("%-8s %-22s %-4s %3d %4d %4d | %-15s %-15s %-15s | %s" % (lv, cand, cl, len(rs), sum(r.get("finished", 0) for r in rs), sum(1 for r in rs if r.get("trips", 0) > 0),
          rng([c[0] for c in ce]), rng([c[1] for c in ce]), rng([c[2] for c in ce]), "%.1f..%.1f" % (min(h), max(h)) if h else "-"))
