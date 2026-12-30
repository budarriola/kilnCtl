import csv, statistics, sys, os
"""usage: g1q_m4_sweep_summary.py <dir with sw_{base,m4}_<phase>.csv> <m3 dir with sw_{dev,m3}_<phase>.csv (the M3 numbers, data/g1quick/m3_build)>
Prints the 36-case injection-phase table (300 C ramp, own QUICK gains, CT off): detection second and true field at detection, dev / M3 / M4."""
D4, D3 = sys.argv[1], sys.argv[2]
PH = (0, 100, 200, 300, 450, 600)
PL = ("3z-bare", "3z-tube0", "3z-tubeT", "3z-fixed60", "1z-bare", "1z-tube0")
def load(path, ct="off"):
    out = {}
    if not os.path.exists(path): return out
    for r in csv.DictReader(open(path, encoding="utf-8-sig")):
        if r["ct"] != ct or not r["row"].startswith("300"): continue
        out[r["plant"]] = (int(r["time_s"]) if r["time_s"] else None, int(r["true_field_c"]) if r["true_field_c"] else None, r["guard"])
    return out
def hm(s): return "%d h %02d min" % (s // 3600, (s % 3600) // 60) if s >= 3600 else "%d min" % (s // 60)
cols = {"dev": [], "M3": [], "M4": []}
print("| phase (s) | plant | dev s | M3 s | M4 s | M4 true C | M4 guard |\n|---|---|---|---|---|---|---|")
for ph in PH:
    d = load(os.path.join(D4, "sw_base_%d.csv" % ph)); m = load(os.path.join(D4, "sw_m4_%d.csv" % ph))
    d3 = load(os.path.join(D3, "sw_dev_%d.csv" % ph)); m3 = load(os.path.join(D3, "sw_m3_%d.csv" % ph))
    for pl in PL:
        a, b, c = d.get(pl), m3.get(pl), m.get(pl)
        for k, v in (("dev", a), ("M3", b), ("M4", c)): cols[k].append(v)
        print("| %d | %s | %s | %s | %s | %s | %s |" % (ph, pl, a[0] if a else "-", b[0] if b else "-", c[0] if c else "NOT DETECTED", c[1] if c else "-", c[2] if c else "-"))
print()
for k in ("dev", "M3", "M4"):
    t = [v[0] for v in cols[k] if v and v[0]]; f = [v[1] for v in cols[k] if v and v[1]]
    if t: print("%s: %d of 36 detect, worst %d s (%s), median %d s (%s), worst true %d C, median true %d C" % (k, len(t), max(t), hm(max(t)), statistics.median(t), hm(int(statistics.median(t))), max(f), statistics.median(f)))
