#!/usr/bin/env python
"""ATLOW Q4 tables: usage atlow_q4_tables.py name=csv [name=csv ...]  (first = baseline)"""
import csv, sys, statistics as st
BLOCK_NOW = 0x4000 | 0x80 | 0x800 | 0x1 | 0x2000 | 0x10000 | 0x20000 | 0x80000 | 0x100000 | 0x200000 | 0x400000 | 0x800000 | 0x1000000
BLOCK_PROP = 0x4000 | 0x80 | 0x800 | 0x1 | 0x2000 | 0x20000 | 0x80000 | 0x100000 | 0x200000 | 0x1000000   # drops RELAY_SKIPPED, RELAY_TIME, T_TEST_BUDGET
def fnum(s):
    try: return float(s)
    except: return float("nan")
def cones(s): return [fnum(x) for x in s.replace("+", "").split("/")] if s.strip() else []
def worst(r, k):
    c = cones(r.get(k, "")); return max((abs(x) for x in c), default=float("nan"))
def herr(r):
    e = [abs(fnum(r["z%d_hold%d_model" % (z, t)]) - fnum(r["z%d_hold%d_true" % (z, t)])) for z in range(3) for t in (1200, 1285)]
    return max(e) if all(x == x for x in e) else float("nan")
print("| config | rows | done today-accepted | accepted if relay-skipped / relay-time / budget are not blockers | of those cone 6 within 0.35 | cone 10 within 0.35 | max hold-duty error of the loss model (median / worst) | rows ending at the cap or reach stop |")
print("|---|---|---|---|---|---|---|---|")
for a in sys.argv[1:]:
    name, path = a.split("=")
    rows = list(csv.DictReader(open(path)))
    f = lambda r: int(r.get("flags", "0x0"), 16) if r.get("flags") else 0
    today = [r for r in rows if r["state"] == "DONE" and not (f(r) & BLOCK_NOW)]
    prop = [r for r in rows if r["state"] == "DONE" and not (f(r) & BLOCK_PROP) and (f(r) & 0x100) and r.get("c6h10_cone", "").strip()]   # a result with gains (NOT_SOAKED dwells end without gains)
    c6 = sum(1 for r in prop if worst(r, "c6h10_cone") <= 0.35); c10 = sum(1 for r in prop if worst(r, "c10h10_cone") <= 0.35)
    he = [herr(r) for r in rows if (f(r) & 0x100) and herr(r) == herr(r)]
    capd = sum(1 for r in rows if f(r) & 0x4000 or fnum(r.get("end_h", "0")) >= 16.0)
    print("| %s | %d | %d | %d | %d | %d | %s | %d |" % (name, len(rows), len(today), len(prop), c6, c10, ("%.2f / %.2f" % (st.median(he), max(he))) if he else "-", capd))
