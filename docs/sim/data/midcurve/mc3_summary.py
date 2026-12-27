#!/usr/bin/env python3
"""MIDCURVE-3 summary: arm a (unscaled K, tau) against arm b (stored scaled) per row and cone. usage: mc3_summary.py fire.jsonl [more.jsonl ...]"""
import json, sys, collections
rows = [json.loads(l) for f in sys.argv[1:] for l in open(f)]
by = collections.defaultdict(dict)
for d in rows:
    parts = d["name"].split("|")
    key = "|".join(parts[:5]); arm = parts[5] if len(parts) > 5 else "?"; fault = parts[6] if len(parts) > 6 else ""
    by[(key, d["cl"], fault)][arm] = d
def cell(d):
    if d is None: return "same as a (inside the bounds)"
    if d.get("refused"): return "REFUSED"
    ce = d.get("cone_err"); return "%s%s %s trips %s %.1fh%s" % ("fin" if d.get("finished") else "NOFIN", "", ("%+.2f/%+.2f/%+.2f" % tuple(ce)) if ce else "-", d.get("trips"), d.get("total_h") or 0, " [" + (d.get("trip_text") or [""])[0][:40] + "]" if d.get("trips") else "")
over = 0
for (key, cone, fault), arms in sorted(by.items()):
    print("%-28s cone %-3s %-8s a: %-70s b: %s" % (key.replace("base|cold|", ""), cone, fault, cell(arms.get("a")), cell(arms.get("b"))))
    for arm, d in arms.items():
        if d.get("cone_err") and not fault and max(d["cone_err"]) > 0.35: over += 1; print("   OVER +0.35 in arm", arm)
print("arm rows over +0.35:", over)
