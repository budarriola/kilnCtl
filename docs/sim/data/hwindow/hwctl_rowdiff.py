"""python hwctl_rowdiff.py base.csv cand.csv [window_ms...]: rows that differ between two runs (end, hours, cone, ons, hold rms) and by how much."""
import csv, sys
a = {(r["window_ms"], r["plant"], r["profile"]): r for r in csv.DictReader(open(sys.argv[1]))}
b = {(r["window_ms"], r["plant"], r["profile"]): r for r in csv.DictReader(open(sys.argv[2]))}
ws = sys.argv[3:]
for w in ws:
    ks = [k for k in a if k[0] == w and k in b]
    dif = [k for k in ks if any(a[k][c] != b[k][c] for c in ("end", "hours", "cone_bot", "cone_mid", "cone_top", "ons_mean", "hold_S_rms"))]
    dh = [float(b[k]["hold_S_rms"]) - float(a[k]["hold_S_rms"]) for k in ks if a[k].get("hold_S_rms") and b[k].get("hold_S_rms")]
    dc = [max(abs(float(b[k]["cone_" + c])) for c in ("bot", "mid", "top")) - max(abs(float(a[k]["cone_" + c])) for c in ("bot", "mid", "top")) for k in ks if a[k].get("cone_bot") and b[k].get("cone_bot")]
    dp = [float(b[k]["peakS"]) - float(a[k]["peakS"]) for k in ks if a[k].get("peakS") and b[k].get("peakS")]
    do = [float(b[k]["ons_mean"]) / float(a[k]["ons_mean"]) - 1 for k in ks if a[k].get("ons_mean") and b[k].get("ons_mean")]
    f = lambda x: "%.2f..%.2f" % (min(x), max(x)) if x else "-"
    print("window %s s: %d/%d rows differ; d_hold_rms %s C; d_|cone| %s; d_peak %s C; d_pulses %s" % (int(w) // 1000, len(dif), len(ks), f(dh), f(dc), f(dp), "%.1f%%..%.1f%%" % (100 * min(do), 100 * max(do))))
