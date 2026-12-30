#!/usr/bin/env python3
"""Tables from at_rows*.jsonl (at3_run.py at). usage: at3_tables.py <rows.jsonl> [mode]"""
import json, sys, collections
rows = [json.loads(l) for l in open(sys.argv[1])]
mode = sys.argv[2] if len(sys.argv) > 2 else "cold"
rows = [r for r in rows if r["mode"] == mode]
order = ["default", "022", "018", "010", "06", "04", "1", "5", "6", "8", "10"]
def rng(v, f="%.1f"):
    v = [x for x in v if x is not None]
    if not v: return "-"
    lo, hi = min(v), max(v)
    return f % lo if f % lo == f % hi else (f + " to " + f) % (lo, hi)
print("| level | bracket | outcomes (3 seeds) | T_test taken C | hours | peak C | settle h | dwell h | energy kWh | main reason |")
print("|---|---|---|---|---|---|---|---|---|---|")
for lv in order:
    for br in ("nom", "low", "high"):
        g = [r for r in rows if r["level"] == lv and r["bracket"] == br]
        if not g: continue
        c = collections.Counter(r["class"] for r in g)
        oc = ", ".join("%d %s" % (n, k) for k, n in sorted(c.items()))
        reason = collections.Counter(r.get("reason", "")[:70] for r in g).most_common(1)[0][0]
        print("| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (lv, br, oc, rng([r.get("t_test") for r in g], "%.0f"), rng([r.get("hours") for r in g]), rng([r.get("peak") for r in g], "%.0f"),
              rng([r.get("phase_h", {}).get("SETTLE") for r in g]), rng([r.get("phase_h", {}).get("DWELL") for r in g]), rng([r.get("energy_kwh") for r in g], "%.0f"), reason))
