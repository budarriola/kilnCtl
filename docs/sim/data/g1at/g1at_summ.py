#!/usr/bin/env python
"""Summarise a g1at heat-up fault CSV (relief on vs off). usage: g1at_summ.py faults_heatup.csv [detail]"""
import csv, sys, collections
R = list(csv.DictReader(open(sys.argv[1])))
on, off = {}, {}
for r in R:
    k = (r["v"], r["ct"], r["fault"], r["rate"], r["zone"], r["at"])
    (on if r["relief"] == "on" else off)[k] = r
def pk(r): return [int(x) for x in r["peakS"].split("/")] if r["peakS"] else [0, 0, 0]
def ended(r): return r["end"] == "fault"
def delay(r): return int(r["trip_s"]) - int(r["inject_s"]) if r["trip_s"] and r["inject_s"] else None
def row(k):
    a, b = on[k], off[k]
    da, db = delay(a), delay(b)
    pa, pb = pk(a), pk(b)
    flags = []
    if not ended(a) and ended(b): flags.append("ON_UNDETECTED")
    elif ended(a) and ended(b) and da is not None and db is not None and da - db > 600: flags.append("ON_LATER>600s")
    if max(pa[i] - pb[i] for i in range(3)) > 5: flags.append("ON_HOTTER>5C")
    if ended(a) and not ended(b): flags.append("OFF_UNDETECTED")
    return a, b, da, db, pa, pb, flags
if len(sys.argv) > 2:
    w = csv.writer(sys.stdout)
    w.writerow(["plant", "ctot", "fault", "rate", "zone", "at_c", "inject_s", "ON_end", "ON_guard", "ON_tripzone", "ON_delay_s", "ON_peakS", "OFF_end", "OFF_guard", "OFF_tripzone", "OFF_delay_s", "OFF_peakS", "flags"])
    for k in sorted(on, key=lambda k: (k[0], k[1], k[2], k[3], k[4], int(k[5]))):
        a, b, da, db, pa, pb, fl = row(k)
        w.writerow([k[0], k[1], k[2], k[3], k[4], k[5], a["inject_s"], a["end"], a["trip_guard"] or a["pico"], a["trip_zone"], da if da is not None else "", "/".join(map(str, pa)), b["end"], b["trip_guard"] or b["pico"], b["trip_zone"], db if db is not None else "", "/".join(map(str, pb)), "+".join(fl)])
    sys.exit()
agg = collections.OrderedDict()
for k in sorted(on, key=lambda k: (k[2], k[3], k[4])):
    a, b, da, db, pa, pb, fl = row(k)
    key = (k[2] + (" " + k[3] if k[3] else ""), "z" + k[4])
    g = agg.setdefault(key, dict(n=0, on_end=0, off_end=0, differ=0, undet=0, later=0, hot=0, worst_on=0, worst_off=0))
    g["n"] += 1; g["on_end"] += ended(a); g["off_end"] += ended(b)
    g["differ"] += (a["end"], a["trip_s"], a["peakS"]) != (b["end"], b["trip_s"], b["peakS"])
    g["undet"] += "ON_UNDETECTED" in fl; g["later"] += "ON_LATER>600s" in fl; g["hot"] += "ON_HOTTER>5C" in fl
    g["worst_on"] = max(g["worst_on"], max(pa)); g["worst_off"] = max(g["worst_off"], max(pb))
print("fault zone n | ended ON/OFF | rows differing | ON undetected (OFF ended) | ON later >600 s | ON hotter >5 C | worst true peak ON/OFF")
for key, g in agg.items():
    print("%-10s %s %2d | %2d/%2d | %2d | %2d | %2d | %2d | %d/%d" % (key[0], key[1], g["n"], g["on_end"], g["off_end"], g["differ"], g["undet"], g["later"], g["hot"], g["worst_on"], g["worst_off"]))
