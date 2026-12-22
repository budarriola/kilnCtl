# Aggregates rtclosed_matrix.csv (+ rtclosed_undisturbed.csv) into the tables of docs/sim/RTCLOSED_STUDY.md.
# Usage: python rtclosed_agg.py rtclosed_matrix.csv rtclosed_undisturbed.csv
# Cone deviations are reported relative to the same plant and profile fired undisturbed (the plants themselves are off +/-0.7 cone).
import csv, sys, collections
rows = list(csv.DictReader(open(sys.argv[1])))
base = {(r["plant"], r["profile"]): r for r in csv.DictReader(open(sys.argv[2]))}
names = {"0": "open-loop follow (as built)", "1": "estimated reading, additive offset", "2": "estimated reading, ratio above ambient", "3": "learned duty ratio (open loop)", "4": "learned duty ratio x model ratio change", "5": "as built + end rule on the working zones (rtclosed firmware change)"}
zn = {"0": "bottom", "1": "mid(J7)", "2": "top"}
cc = ["cone_bot", "cone_mid", "cone_top"]
f = lambda x: float(x)
for r in rows:
    if r["end"] == "done":
        b = base[(r["plant"], r["profile"])]; z = int(r["zone"])
        d = [f(r[c]) - f(b[c]) for c in cc]
        r["d_dead"] = d[z]; r["d_live"] = max(abs(d[i]) for i in range(3) if i != z)
        r["pk_dead"] = f(r["dead_over_plan_c"]) - (max(f(b["peak_bot"]), 0) * 0 + (f(b["peak_" + ["bot", "mid", "top"][z]]) - (1212.79 if r["profile"] == "c6h10" else 1285.0)))
def stats(sel):
    inj = [r for r in sel if r["end"] != "NOINJECT"]; done = [r for r in inj if r["end"] == "done"]
    dd = [r["d_dead"] for r in done]; lv = [r["d_live"] for r in done]; pk = [f(r["dead_over_plan_c"]) for r in done]
    return dict(n=len(inj), ni=len(sel) - len(inj), done=len(done), trip=sum(1 for r in inj if r["end"] == "fault"),
                pk_min=min(pk) if pk else None, pk_mean=sum(pk) / len(pk) if pk else None, pk_max=max(pk) if pk else None,
                dd_min=min(dd) if dd else None, dd_max=max(dd) if dd else None, dd_abs=sum(abs(x) for x in dd) / len(dd) if dd else None,
                ok=sum(1 for x in dd if abs(x) <= 0.35), live_max=max(lv) if lv else None, live_ok=sum(1 for x in lv if x <= 0.35), pk_abs=sum(abs(x) for x in pk) / len(pk) if pk else None)
def line(label, s):
    g = lambda k, fm="%.1f": (fm % s[k]) if s[k] is not None else "-"
    return "| %s | %d | %d | %d | %s / %s / %s (mean abs %s) | %s / %s | %s | %d of %d | %s, %d of %d within 0.35 |" % (label, s["n"], s["done"], s["trip"], g("pk_min"), g("pk_mean"), g("pk_max"), g("pk_abs"), g("dd_min", "%+.2f"), g("dd_max", "%+.2f"), g("dd_abs", "%.2f"), s["ok"], s["done"], g("live_max", "%.2f"), s["live_ok"], s["done"])
hdr = "| %s | injected rows | finished | tripped | dead zone true peak over plan C, min / mean / max | dead zone cone vs undisturbed, min / max | mean abs | within +/-0.35 | worst live zone abs cone change, rows within 0.35 |\n|---|---|---|---|---|---|---|---|---|"
print("## All rows (finished rows for the peak and cone columns)\n"); print(hdr % "mode")
for m in "012345": print(line("%s %s" % (m, names[m]), stats([r for r in rows if r["mode"] == m])))
print("\n## By zone lost\n"); print(hdr % "mode / zone")
for v in "012":
    for m in "012345": print(line("%s / %s" % (m, zn[v]), stats([r for r in rows if r["mode"] == m and r["zone"] == v])))
print("\n## By profile\n"); print(hdr % "mode / profile")
for v in ("c6h10", "c10h0"):
    for m in "012345": print(line("%s / %s" % (m, v), stats([r for r in rows if r["mode"] == m and r["profile"] == v])))
print("\n## By loss time (1 early ramp 600 C, 2 1000 C, 3 near the peak, 4 in the hold)\n"); print(hdr % "mode / when")
order = {p: sorted(set(float(r["at_c"]) for r in rows if r["profile"] == p)) for p in ("c6h10", "c10h0")}
for k in range(4):
    for m in "012345": print(line("%s / loss %d" % (m, k + 1), stats([r for r in rows if r["mode"] == m and float(r["at_c"]) == order[r["profile"]][k]])))
print("\n## By plant\n"); print(hdr % "mode / plant")
for pl in sorted(set(r["plant"] for r in rows)):
    for m in "012345": print(line("%s / %s" % (m, pl), stats([r for r in rows if r["mode"] == m and r["plant"] == pl])))
print("\n## Run faults by mode (first fault: zone and guard)\n")
for m in "012345":
    c = collections.Counter(" ".join(r["first_trip"].split()[1:]) for r in rows if r["mode"] == m and r["end"] == "fault")
    print("- mode %s: %s" % (m, ", ".join("%s x%d" % kv for kv in sorted(c.items())) if c else "none"))
