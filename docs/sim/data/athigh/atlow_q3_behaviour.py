#!/usr/bin/env python
"""ATLOW Q3 decision point: (a) refuse at the start with a perfect pre-start estimate (upper bound), (b) today, (c) planned lowering at the first checkpoint
(spliced from the grid rows, NOT a new simulation): the run continues from its own checkpoint to the highest grid level T' whose predicted total (the
checkpoint estimate scaled by the measured slowness of the first leg) fits 16 h - 0.5 h; the outcome is the outcome of the T' row (class, firing) and the time
is cp_tick(T) + (end(T') - cp_tick(T')) + the extra climb. usage: atlow_q3_behaviour.py main.csv real.csv q3_raw.csv"""
import csv, sys
main, real, q3 = sys.argv[1:4]
rows = [dict(r, grid="real" if p == real else "main") for p in (main, real) for r in csv.DictReader(open(p))]
raw = {(r["v"], r["ctot"], r["top"], int(r["T_stated"])): r for r in csv.DictReader(open(q3))}
def fnum(s):
    try: return float(s)
    except: return float("nan")
def cones(s): return [fnum(x) for x in s.replace("+", "").split("/")] if s.strip() else []
def acc(r): return r["state"] == "DONE" and r["accept_block_flags"] == "no"
def ok_fire(r):
    c6 = cones(r.get("c6h10_cone", "")); c10 = cones(r.get("c10h10_cone", ""))
    return bool(c6) and max(abs(x) for x in c6) <= 0.35, bool(c10) and max(abs(x) for x in c10) <= 0.35
def key(r): return (r["v"], r["ctot"], r["top"])
plants = {}
for r in rows: plants.setdefault(key(r), {})[int(r["T_stated"])] = r
def e0_climb_s(at, T, rate=195.0):   # the engine's climb term from the temperature 'at' to T (autotune_az_estimate_s)
    bulk_end = max(at, T - 100.0)
    return (bulk_end - at) / rate * 3600 + (T - bulk_end) / min(rate, 150.0) * 3600
TAIL = 2700 + 5400 + 3600
def first_leg_s(T):
    t_cp = 19 + 0.75 * (T - 19)
    return (120 - 19) / 80 * 3600 + 3600 + (t_cp - 120) / 240 * 3600 + 3300
res = {"a": [], "b": [], "c": []}
for k, d in plants.items():
    for T, r in sorted(d.items()):
        end = fnum(r["end_h"]); cls_acc = acc(r)
        res["b"].append((r, cls_acc, end, ok_fire(r) if cls_acc else (False, False), None))
        res["a"].append((r, cls_acc, 0.0 if not cls_acc else end, ok_fire(r) if cls_acc else (False, False), None))
        if cls_acc:
            res["c"].append((r, True, end, ok_fire(r), None)); continue
        q = raw.get((k[0], k[1], k[2], T))
        if q is None or not q["cp_tick_h"]:
            res["c"].append((r, False, end, (False, False), "no checkpoint")); continue
        cp = float(q["cp_tick_h"]) * 3600; t1 = first_leg_s(T); s = cp / t1
        tcp = 19 + 0.75 * (T - 19)
        best = None
        for T2 in sorted((t for t in d if t < T), reverse=True):
            pred = cp + s * (e0_climb_s(tcp, T2) + TAIL)
            if pred <= 16 * 3600 - 1800:
                best = T2; break
        if best is None:
            res["c"].append((r, False, cp / 3600, (False, False), "no level fits at the checkpoint (stopped there)")); continue
        r2 = d[best]; q2 = raw.get((k[0], k[1], k[2], best))
        if not acc(r2) or q2 is None:
            res["c"].append((r, False, fnum(r2["end_h"]) if q2 is None else (cp + (fnum(r2["end_h"]) * 3600 - float(q2["cp_tick_h"]) * 3600)) / 3600, (False, False), "aimed at %d, no result" % best)); continue
        tcp2 = 19 + 0.75 * (best - 19)
        t = cp + (fnum(r2["end_h"]) * 3600 - float(q2["cp_tick_h"]) * 3600) + (e0_climb_s(tcp, best) - e0_climb_s(tcp2, best))
        res["c"].append((r, t <= 16 * 3600, t / 3600 if t <= 16 * 3600 else 16.0, ok_fire(r2) if t <= 16 * 3600 else (False, False), "aimed at %d" % best))
for grid in ("main", "real"):
    n = sum(1 for r in rows if r["grid"] == grid)
    print("\n### %s grid, %d rows\n" % (grid, n))
    print("| behaviour | rows ending with an accepted result | of those at the stated level | cone 6 within 0.35 | cone 10 within 0.35 | rows with no result | hours spent on rows with no result |")
    print("|---|---|---|---|---|---|---|")
    for b, nm in (("b", "(b) start anyway, lower by measurement (today)"), ("a", "(a) refuse at the start (perfect estimate, upper bound)"), ("c", "(c) planned lowering at the first checkpoint (spliced)")):
        sel = [x for x in res[b] if x[0]["grid"] == grid]
        accd = [x for x in sel if x[1]]
        at_stated = [x for x in accd if (b != "c" or x[4] is None) and "HR_FIRED" not in x[0]["flag_names"]]
        c6 = sum(1 for x in accd if x[3][0]); c10 = sum(1 for x in accd if x[3][1])
        noacc = [x for x in sel if not x[1]]
        hrs = sum(x[2] for x in noacc)
        print("| %s | %d | %d | %d | %d | %d | %.0f h |" % (nm, len(accd), len(at_stated), c6, c10, len(noacc), hrs))
import collections
print("\n(c) reasons for rows without a result, by grid:")
for grid in ("main", "real"):
    cnt = collections.Counter()
    for x in res["c"]:
        if x[0]["grid"] == grid and not x[1]:
            n = x[4] or "ended without a checkpoint estimate (relay guard, relay, reach)"
            cnt[("no level fits" if "no level fits" in n else "aimed at a level, run did not end accepted" if "aimed" in n else n)] += 1
    print(" ", grid, dict(cnt))
