#!/usr/bin/env python3
"""G3EARLY review 2 comparison (docs/sim/G3EARLY_STUDY.md section 10). usage: review2_compare.py <datadir> ; reads {grid,h40,n3,rweld14,rweld15,weld14,weld15}_{base,tip,now}.csv
base = origin/dev without G3EARLY, tip = the build of the first review round (the second review's tip), now = this round. Host simulation only."""
import csv, sys, os, collections
D = sys.argv[1]
def L(k, n):
    p = os.path.join(D, "%s_%s.csv" % (k, n))
    return list(csv.DictReader(open(p)))
def hrow(r): return (r["trip_guard"] or "-", r["trip_h"] or "", r["finished"], r["faulted"])
print("== healthy rows: grid (432), h40 (40 C/h plan), n3 (3 C noise)")
for k in ("grid", "h40", "n3", "n3p41"):
    if not os.path.exists(os.path.join(D, "%s_base.csv" % k)) or not os.path.exists(os.path.join(D, "%s_now.csv" % k)): print(k, "(not run)"); continue
    B, T, N = L(k, "base"), L(k, "tip"), L(k, "now")
    for nm, R in (("base", B), ("tip", T), ("now", N)):
        g3 = sum(1 for r in R if r["trip_guard"] == "guard 3" and float(r["trip_h"]) < 3)
        any3 = sum(1 for r in R if r["trip_guard"] and float(r["trip_h"]) < 3)
        sg3 = sum(1 for r in R if r["trip_guard"] == "guard 3" and float(r["trip_h"]) < 3 and r["ct"] == "1")
        ok3 = sum(1 for r in R if r["plant"] == "ownerkiln3" and r["ct"] == "1" and r["trip_guard"] == "guard 3" and float(r["trip_h"]) < 3)
        g3any = sum(1 for r in R if r["trip_guard"] == "guard 3")
        print(k, nm, "rows", len(R), "g3<3h", g3, "(with sensor %d)" % sg3, "any guard<3h", any3, "g3 any time", g3any, "ownerkiln3+sensor g3<3h", ok3, "finished", sum(1 for r in R if r["finished"] == "1"))
    newly = [(a["key"], hrow(b), hrow(a)) for a, b in zip(N, T) if hrow(a) != hrow(b)]
    print(k, "now vs tip: rows that differ", len(newly), "| newly tripping (now trips, tip none):", sum(1 for x in newly if x[2][0] != "-" and x[1][0] == "-"))
    for x in newly[:12]: print("   ", x)
    newly = [(a["key"], hrow(b), hrow(a)) for a, b in zip(N, B) if hrow(a) != hrow(b)]
    print(k, "now vs base: rows that differ", len(newly), "| now trips, base none:", sum(1 for x in newly if x[2][0] != "-" and x[1][0] == "-"), "| base trips, now none:", sum(1 for x in newly if x[1][0] != "-" and x[2][0] == "-"))
    if k != "grid":
        for x in newly[:8]: print("   ", x)
def v(r):
    if r["trip_guard"]: return [r["trip_guard"].replace("guard ", "g").replace("Pico ", "P"), int(r["delay_s"]) if r["delay_s"] != "" else -1, float(r.get("trip_trueC") or "nan")]
    return ["none", 10 ** 9, float("nan")]
print("== review weld rows (684 per plan)")
for p in (14, 15):
    B, T, N = L("rweld%d" % p, "base"), L("rweld%d" % p, "tip"), L("rweld%d" % p, "now")
    S = collections.Counter(); late = collections.Counter(); late600 = collections.Counter(); nog = collections.Counter(); rows = []
    for b, t, n in zip(B, T, N):
        vb, vt, vn = v(b), v(t), v(n)
        if vb[1] < 0: S["base false trip before the weld"] += 1; continue
        S["comparable"] += 1
        sc = b["scen"]
        for nm, x in (("tip", vt), ("now", vn)):
            if x[1] > vb[1]: S[nm + " later than base"] += 1
            if x[1] > vb[1] + 600: S[nm + " over 600 s later"] += 1
            if x[0] == "none": S[nm + " no guard"] += 1
            if x[1] < vb[1]: S[nm + " earlier than base"] += 1
        if vn[1] > vb[1]: late[sc] += 1
        if vn[1] < vt[1]: S["now earlier than tip"] += 1
        if vn[1] > vt[1]: S["now later than tip"] += 1
        if vn[1] > vb[1]: rows.append((b["plant"], sc, b["inj"], b["zone"], b["ct"], vb, vt, vn))
    print("plan", p, dict(S)); print("  later than base by scenario (now):", dict(late))
    nf = sum(1 for b, n in zip(B, N) if v(n)[1] < 0)
    print("  rows with a false trip before the weld: base %d tip %d now %d" % (sum(1 for b in B if v(b)[1] < 0), sum(1 for t in T if v(t)[1] < 0), nf))
    # zero-sensor, no-sensor-later rows and ownerkiln3 zone 1 zero-sensor
    for b, t, n in zip(B, T, N):
        if b["scen"] == "zero" and b["plant"] == "ok3L" and b["zone"] == "1" and b["inj"] == "t2400" and b["ct"] == "1": print("  ok3L zero zone1 t2400 ct1: base %s | tip %s | now %s" % (v(b), v(t), v(n)))
    with open(os.path.join(D, "rweld%d_later_rows.txt" % p), "w") as f:
        for r in rows: f.write(" | ".join(str(x) for x in r) + "\n")
print("== author weld rows (160)")
for p in (14, 15):
    B, T, N = L("weld%d" % p, "base"), L("weld%d" % p, "tip"), L("weld%d" % p, "now")
    def w(r): return (r["trip_guard"] or "-", r["delay_s"] if r["trip_guard"] else "-", r["trip_s"] if r["trip_guard"] else "-")
    print("plan", p, "rows", len(B), "now differs from base", sum(1 for a, b in zip(N, B) if w(a) != w(b)), "tip differs from base", sum(1 for a, b in zip(T, B) if w(a) != w(b)), "now differs from tip", sum(1 for a, b in zip(N, T) if w(a) != w(b)),
          "false trip before the weld: base %d now %d" % (sum(1 for r in B if r["delay_s"] and int(r["delay_s"]) < 0), sum(1 for r in N if r["delay_s"] and int(r["delay_s"]) < 0)))
    for a, b in zip(N, B):
        if w(a) != w(b): print("   ", a["plant"], a["inj"], a["ct"], a["seed"], "base", w(b), "now", w(a))
