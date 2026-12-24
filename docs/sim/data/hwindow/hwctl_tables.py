"""HWINDOW-CTL tables: python hwctl_tables.py <csv>... (each csv has a tag column). Per tag x plant family x window:
failed rows (guards), hold ripple rms (median over done rows with hold>0), peak excursion above the cone peak target (median/max over done rows),
median and worst |cone error|, on-pulses per zone per firing (median)."""
import csv, sys, statistics as st
from collections import Counter
TGT = {"C04": 1060.0, "C6H": 1222.0, "C10": 1285.0}
rows = []
for f in sys.argv[1:]: rows += list(csv.DictReader(open(f)))
fam = lambda r: r["plant"].split("_")[0]
def f1(x): return "%.1f" % x
print("tag,family,window_s,failed,of,guards,hold_rms_med,hold_rms_max,peak_over_med,peak_over_max,cone_abs_med,cone_abs_max,ons_per_zone_med")
for tag in dict.fromkeys(r["tag"] for r in rows):
  for fm in ("nom", "x3", "oz"):
    for w in sorted(set(int(r["window_ms"]) for r in rows)):
        rr = [r for r in rows if r["tag"] == tag and fam(r) == fm and int(r["window_ms"]) == w]
        if not rr: continue
        bad = [r for r in rr if r["end"] != "done"]; ok = [r for r in rr if r["end"] == "done"]
        g = Counter(r["first_trip"].split(" ", 2)[-1].replace("z0 ", "").replace("z1 ", "").replace("z2 ", "") or r["end"] for r in bad)
        hs = [float(r["hold_S_rms"]) for r in ok if r.get("hold_S_rms")]
        po = [float(r["peakS"]) - TGT[r["profile"][:3]] for r in ok if r.get("peakS")]
        ce = [max(abs(float(r["cone_" + k])) for k in ("bot", "mid", "top")) for r in ok if r.get("cone_bot")]
        on = [float(r["ons_mean"]) for r in ok if r.get("ons_mean")]
        m = lambda x, fn=st.median: f1(fn(x)) if x else "-"
        print(",".join([tag, fm, str(w // 1000), str(len(bad)), str(len(rr)), "+".join("%sx%d" % kv for kv in g.items()) or "-", m(hs), m(hs, max), m(po), m(po, max), "%.2f" % st.median(ce) if ce else "-", "%.2f" % max(ce) if ce else "-", m(on)]))
