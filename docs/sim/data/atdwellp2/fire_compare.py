#!/usr/bin/env python3
"""ATDWELL-P2: firings (nominal supply, at3_run.py fire --fvar 0) of the newly accepted rows against the rows accepted before. Host simulation only.
usage: fire_compare.py <new_fire.jsonl> <old_fire.jsonl (at_ownerkiln3/results/fire_v0_at_rows.jsonl)>"""
import json, sys
new = [json.loads(l) for l in open(sys.argv[1])]; old = [json.loads(l) for l in open(sys.argv[2])]
lv = set(r["name"].split("|")[2] for r in new)
def summ(rows, label, filt=lambda r: True):
    for cl in ("04", "6", "10"):
        rs = [r for r in rows if r.get("cl") == cl and filt(r) and r.get("cone_err")]
        if not rs: continue
        e = list(zip(*[r["cone_err"] for r in rs])); h = [r["total_h"] for r in rs if r.get("total_h")]
        print("%s cone %s: %d firings, finished %d, with trips %d; error bottom %.2f..%.2f middle %.2f..%.2f top %.2f..%.2f; hours %.1f..%.1f" % (
            label, cl, len(rs), sum(r.get("finished", 0) for r in rs), sum(r.get("trips", 0) > 0 for r in rs), min(e[0]), max(e[0]), min(e[1]), max(e[1]), min(e[2]), max(e[2]), min(h), max(h)))
summ(new, "newly accepted"); summ(old, "accepted before (same levels)", lambda r: r["name"].startswith("base|cold|") and r["name"].split("|")[2] in lv)
