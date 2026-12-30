"""Tables for the HWINDOW-G3 section: python hwg3_tables.py base|candA  (reads <tag>_{nom,x3,oz}*.csv in this folder)."""
import csv, glob, sys, statistics as st
from collections import Counter
tag = sys.argv[1]
rows = []
for f in sorted(glob.glob("%s_*.csv" % tag)):
    if "fault" in f: continue
    rows += list(csv.DictReader(open(f)))
fam = lambda r: r["plant"].split("_")[0]
def med(x): return "%.2f" % st.median(x) if x else "-"
print("window s | plant | failed | guards of the failed rows | hold ripple rms med / max | |cone err| med (done H10 rows)")
for fm in ("nom", "x3", "oz"):
    for w in sorted(set(int(r["window_ms"]) for r in rows)):
        rr = [r for r in rows if fam(r) == fm and int(r["window_ms"]) == w]
        if not rr: continue
        bad = [r for r in rr if r["end"] != "done"]; ok = [r for r in rr if r["end"] == "done"]
        g = Counter(r["first_trip"].split(" ", 2)[-1].replace("z0 ", "").replace("z1 ", "").replace("z2 ", "") for r in bad)
        hs = [float(r["hold_S_rms"]) for r in ok if r["profile"].endswith("H10") and r.get("hold_S_rms")]
        ce = [max(abs(float(r["cone_" + k])) for k in ("bot", "mid", "top")) for r in ok if r["profile"].endswith("H10") and r.get("cone_bot")]
        print("%d | %s | %d/%d | %s | %s / %s | %s" % (w // 1000, fm, len(bad), len(rr), ", ".join("%s x%d" % kv for kv in g.items()) or "-", med(hs), "%.1f" % max(hs) if hs else "-", med(ce)))
