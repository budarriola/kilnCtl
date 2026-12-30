#!/usr/bin/env python
"""atplan tables: usage plan_tables.py before.csv after.csv  -- outcome per row before and after, firing scores, bars.
Class: A accepted at the stated level, L accepted lowered (taken more than 10 C under stated; HR_FIRED or T_TEST_PLANNED), B finished but blocked by a flag, S checkpoint stop, N not done, R refused at the start."""
import csv, sys
def fnum(s):
    try: return float(s)
    except: return float("nan")
def cones(s): return [fnum(x) for x in s.replace("+", "").split("/")] if s and s.strip() else []
def cls(r):
    if r["start"] == "REFUSED": return "R"
    fl = r.get("flag_names", "").split("|")
    if r["state"] != "DONE": return "N"
    if "CP_STOP" in fl: return "S"
    if r["accept_block_flags"] == "yes": return "B"
    low = fnum(r["T_stated"]) - fnum(r["T_taken"]) > 10
    return "L" if low else "A"
def key(r): return (r["v"], r["ctot"], r["top"])
def load(p): return list(csv.DictReader(open(p)))
b, a = load(sys.argv[1]), load(sys.argv[2])
ctrl = {key(r): r for r in a if r["T_stated"] == "910"}
def worse(r, c, col):
    x, y = cones(r.get(col, "")), cones(c.get(col, "")) if c else []
    if not x or not y or len(x) != len(y): return float("nan")
    return max(abs(p) - abs(q) for p, q in zip(x, y))
import collections
print("| class | before | after |\n|---|---|---|")
cb = collections.Counter(cls(r) for r in b); ca = collections.Counter(cls(r) for r in a)
for k, n in (("A", "accepted at the stated level"), ("L", "accepted, taken lower"), ("B", "finished, blocked by a flag"), ("S", "checkpoint stop (no result)"), ("N", "not done"), ("R", "refused at the start")):
    print("| %s %s | %d | %d |" % (k, n, cb[k], ca[k]))
print("| accepted total | %d | %d |" % (cb["A"] + cb["L"], ca["A"] + ca["L"]))
bad = []
for rb, ra in zip(b, a):
    assert key(rb) == key(ra) and rb["T_stated"] == ra["T_stated"]
print("\nrows whose outcome class changed:")
chg = collections.Counter()
for rb, ra in zip(b, a):
    if cls(rb) != cls(ra): chg[(cls(rb), cls(ra))] += 1
for k, n in sorted(chg.items()): print("  %s -> %s: %d" % (k[0], k[1], n))
# bar 1: A rows unchanged
n_a = n_same = 0
for rb, ra in zip(b, a):
    if cls(rb) == "A":
        n_a += 1
        same = cls(ra) == "A" and all(rb.get(c) == ra.get(c) for c in ("T_taken", "flags", "end_h", "z0_Kp", "z1_Kp", "z2_Kp", "z0_Ti", "z1_Ti", "z2_Ti", "z0_alpha", "z1_alpha", "z2_alpha", "dwell_s"))
        n_same += same
        if not same: print("  BAR1 FAIL", key(rb), rb["T_stated"], cls(ra))
print("\nbar 1: rows accepted at the stated level before: %d, unchanged (class, T_taken, flags, end, gains): %d" % (n_a, n_same))
# bar 2: accepted after, not worse than the same plant at 910 by > 0.25 cone
print("\nrows accepted after the change (A and L), cone firing against the same plant at 910 C (after run):")
mx6 = mx10 = -9; nfail = 0; n = 0
for ra in a:
    if cls(ra) in ("A", "L"):
        n += 1
        c = ctrl.get(key(ra))
        w6, w10 = worse(ra, c, "c6h10_cone"), worse(ra, c, "c10h10_cone")
        if w6 == w6: mx6 = max(mx6, w6)
        if w10 == w10: mx10 = max(mx10, w10)
        if (w6 == w6 and w6 > 0.25) or (w10 == w10 and w10 > 0.25):
            nfail += 1; print("  worse than 910:", key(ra), ra["T_stated"], "taken", ra["T_taken"], "c6 %+.2f c10 %+.2f" % (w6, w10), ra["c6h10_cone"], "|", ra["c10h10_cone"], "ctrl", c["c6h10_cone"] if c else None, "|", c["c10h10_cone"] if c else None)
print("  accepted rows %d; largest worsening against the 910 control: cone 6 %+.2f, cone 10 %+.2f; rows over 0.25: %d" % (n, mx6, mx10, nfail))
# within 0.35 counts
def inb(r, col):
    c = cones(r.get(col, "")); return bool(c) and max(abs(x) for x in c) <= 0.35
for nm, rows in (("before", b), ("after", a)):
    acc = [r for r in rows if cls(r) in ("A", "L")]
    print("  %s: accepted %d, cone 6 within 0.35 on %d, cone 10 within 0.35 on %d" % (nm, len(acc), sum(inb(r, "c6h10_cone") for r in acc), sum(inb(r, "c10h10_cone") for r in acc)))
# cap and trips
print("\nruns over 16 h (end_h > 16.0): before %d after %d" % (sum(fnum(r["end_h"]) > 16.0 for r in b), sum(fnum(r["end_h"]) > 16.0 for r in a)))
print("autotune guard trips (count mode): rows with trips before %d after %d" % (sum(fnum(r.get("autotune_trips", "0") or 0) > 0 for r in b), sum(fnum(r.get("autotune_trips", "0") or 0) > 0 for r in a)))
for rb, ra in zip(b, a):
    tb, ta = fnum(rb.get("autotune_trips") or 0), fnum(ra.get("autotune_trips") or 0)
    if ta > tb: print("  NEW TRIPS", key(ra), ra["T_stated"], tb, "->", ta, ra.get("autotune_trip_list"))
print("\nper row (changed rows only): plant | stated | before | after (taken, end h) | after flags")
for rb, ra in zip(b, a):
    if cls(rb) != cls(ra) or (cls(ra) in "AL" and rb.get("T_taken") != ra.get("T_taken")):
        print("%s %s %s | %s | %s %s %.1fh | %s %s %.1fh | %s" % (rb["v"], rb["ctot"], rb["top"], rb["T_stated"], cls(rb), rb["T_taken"], fnum(rb["end_h"]), cls(ra), ra["T_taken"], fnum(ra["end_h"]), ra["flag_names"]))
