#!/usr/bin/env python
"""atswing: compare candidate fault CSVs against dev. usage: atswing_faultcmp.py dev.csv cand.csv [window_s=900]
Prints per fault class: rows, ended (dev/cand), differing end text, later by more than a window, true peak more than 5 C higher, ended in dev but never in cand."""
import csv, sys, collections
dev = list(csv.DictReader(open(sys.argv[1]))); cand = list(csv.DictReader(open(sys.argv[2]))); W = float(sys.argv[3]) if len(sys.argv) > 3 else 900.0
key = lambda r: (r["v"], r["fault"], r["rate"], r["zone"], r["rlat"])
dm = {key(r): r for r in dev}
agg = collections.OrderedDict()
def ended(r): return r.get("state") in ("NOT DONE", "ABORTED")
for r in cand:
    d = dm[key(r)]; k = r["fault"] + (r["rate"] if r["fault"] == "slide" else "")
    a = agg.setdefault(k, collections.Counter())
    a["rows"] += 1
    a["dev_ended"] += ended(d); a["cand_ended"] += ended(r)
    if (d.get("rl_reason"), d.get("end_tick")) != (r.get("rl_reason"), r.get("end_tick")): a["differ"] += 1
    try:
        if ended(d) and not ended(r): a["never_ended"] += 1
        if ended(d) and ended(r) and float(r["end_tick"]) - float(d["end_tick"]) > W: a["later"] += 1
        pd, pc = float(d["peak_max"]), float(r["peak_max"])
        if pc - pd > 5: a["hotter5"] += 1
        a["maxdpeak"] = max(a["maxdpeak"], pc - pd)
        if ended(d) and ended(r): a["maxdelay"] = max(a["maxdelay"], float(r["end_tick"]) - float(d["end_tick"]))
    except (ValueError, KeyError): a["unparsed"] += 1
print("%-10s %5s %9s %9s %7s %6s %8s %7s %8s %9s" % ("fault", "rows", "dev_end", "cand_end", "differ", "later", "hot>5C", "never", "maxdelay", "maxdpeak"))
for k, a in agg.items():
    print("%-10s %5d %9d %9d %7d %6d %8d %7d %8.0f %9.0f" % (k, a["rows"], a["dev_ended"], a["cand_ended"], a["differ"], a["later"], a["hotter5"], a["never_ended"], a["maxdelay"], a["maxdpeak"]))
