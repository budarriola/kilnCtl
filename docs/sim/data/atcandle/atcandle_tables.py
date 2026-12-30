#!/usr/bin/env python
"""ATCANDLE tables: compare candidate CSVs (from atcandle_grid.sh) with the dev CSV of the same grid.
usage: atcandle_tables.py <runs_dir> <grid> <cand> [<cand> ...]    (dev is read from <runs_dir>/dev_<grid>.csv)"""
import csv, sys, statistics as st
d, grid, cands = sys.argv[1], sys.argv[2], sys.argv[3:]
def load(n): return list(csv.DictReader(open("%s/%s_%s.csv" % (d, n, grid))))
def f(x):
    try: return float(x)
    except: return float("nan")
def cones(r):
    out = []
    for k in ("c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10"):
        for v in (r.get(k + "_cone") or "").split("/"):
            v = v.strip()
            if v: out.append(f(v))
    return out
def maxcone(r):
    c = [abs(x) for x in cones(r) if x == x]
    return max(c) if c else float("nan")
def fin(r):
    return all((r.get(k + "_fin") == "yes") for k in ("c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10") if r.get(k + "_fin") is not None)
def trips(r): return sum(1 for k in ("c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10") if (r.get(k + "_trips") or "0").strip() not in ("0", "", "-"))
def saveable(r): return r["start"] == "accepted" and r.get("state") == "DONE" and r.get("accept_block_flags") == "no"
def ckpt(r):
    try: return float(r["phase_start_s"].split("/")[1])
    except: return float("nan")
def gains(r): return [f(r.get("z%d_Kp" % z)) for z in range(3)] + [f(r.get("z%d_Ti" % z)) for z in range(3)]
def differs(a, b, tol=0.02):
    ga, gb = gains(a), gains(b)
    for x, y in zip(ga, gb):
        if (x != x) != (y != y): return True
        if x == x and abs(x - y) > tol * max(abs(x), 1e-9): return True
    return False
base = load("dev")
print("grid %s, %d rows. dev: %d accepted-start, %d saveable, %d with a max cone over 0.35 (any), %d rows with a firing trip, %d firings unfinished" % (grid, len(base), sum(r["start"] == "accepted" for r in base), sum(saveable(r) for r in base), sum(maxcone(r) > 0.35 for r in base), sum(trips(r) > 0 for r in base), sum(not fin(r) for r in base)))
print("| cand | rows | saveable | newly blocked | newly saveable | gains differ (>2%%) | T taken differs | flags differ | rows both saveable: mean of the max abs cone error over the 6 firings, cand/dev, worst row increase | worse cone (>+0.1 vs dev) | firing trips | mean ckpt start saved min | mean end saved h (median) | rows end >=15.9 h (dev %d) | detail |" % (sum(f(r["end_h"]) >= 15.9 for r in base),))
print("|" + "---|" * 15)
for c in cands:
    rows = load(c)
    n = len(rows)
    ns = sum(saveable(r) for r in rows)
    nb = sum(saveable(a) and not saveable(b) for a, b in zip(base, rows))
    nn = sum((not saveable(a)) and saveable(b) for a, b in zip(base, rows))
    gd = sum(differs(a, b) for a, b in zip(base, rows) if saveable(a) and saveable(b))
    td = sum(abs(f(a["T_taken"]) - f(b["T_taken"])) > 0.5 for a, b in zip(base, rows) if a["T_taken"] and b["T_taken"])
    fd = sum(a["flags"] != b["flags"] for a, b in zip(base, rows))
    both = [(a, b) for a, b in zip(base, rows) if saveable(a) and saveable(b) and maxcone(a) == maxcone(a) and maxcone(b) == maxcone(b)]
    c35 = "%.2f/%.2f (n %d), worst +%.2f" % (st.mean([maxcone(b) for a, b in both] or [float("nan")]), st.mean([maxcone(a) for a, b in both] or [float("nan")]), len(both), max([maxcone(b) - maxcone(a) for a, b in both] or [0]))
    worse = sum(maxcone(b) > maxcone(a) + 0.1 for a, b in both)
    tr = sum(trips(b) > 0 for b in rows)
    sv = [(ckpt(a) - ckpt(b)) / 60 for a, b in zip(base, rows) if ckpt(a) == ckpt(a) and ckpt(b) == ckpt(b) and ckpt(a) > 0 and ckpt(b) > 0]
    ev = [f(a["end_h"]) - f(b["end_h"]) for a, b in zip(base, rows) if f(a["end_h"]) == f(a["end_h"]) and f(b["end_h"]) == f(b["end_h"])]
    cap = sum(f(b["end_h"]) >= 15.9 for b in rows)
    same = [(a, b) for a, b in zip(base, rows) if a["flags"] == b["flags"] and a["T_taken"] == b["T_taken"] and a["state"] == b["state"] and f(a["end_h"]) == f(a["end_h"]) and f(b["end_h"]) == f(b["end_h"])]
    sv_same = st.mean(f(a["end_h"]) - f(b["end_h"]) for a, b in same) if same else float("nan")
    def lowered(r): return r["start"] == "accepted" and ("T_TEST_BUDGET" in (r.get("flag_names") or "") or "T_TEST_PLANNED" in (r.get("flag_names") or ""))
    resc = sum(lowered(a) and (f(b["T_taken"]) > f(a["T_taken"]) + 1.0) for a, b in zip(base, rows))
    lowmore = sum((f(b["T_taken"]) < f(a["T_taken"]) - 1.0) for a, b in zip(base, rows) if a["T_taken"] and b["T_taken"])
    extra = "%d same-outcome rows, end saved %.2f h; dev budget-lowered %d, higher T taken %d, lower T taken %d; REACH_STOP rows %d (dev %d); autotune count-mode trips rows %d (dev %d); not DONE %d" % (len(same), sv_same, sum(lowered(a) for a in base), resc, lowmore, sum("REACH_STOP" in (b.get("flag_names") or "") for b in rows), sum("REACH_STOP" in (a.get("flag_names") or "") for a in base), sum((b.get("autotune_trips") or "0") not in ("0", "") for b in rows), sum((a.get("autotune_trips") or "0") not in ("0", "") for a in base), sum(b["start"] == "accepted" and b.get("state") != "DONE" for b in rows))
    print("| %s | %d | %d | %d | %d | %d | %d | %d | %s | %d | %d | %.1f | %.2f (%.2f) | %d |" % (c, n, ns, nb, nn, gd, td, fd, c35, worse, tr, st.mean(sv) if sv else float("nan"), st.mean(ev), st.median(ev), cap) + " " + extra + " |")
