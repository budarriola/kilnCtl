#!/usr/bin/env python
"""atplan2 tables: usage atplan2_tables.py before.csv after.csv. Classes by the production predicates (autotune_az_flags_save_on_request / accept_ok):
A accepted at the stated level, L accepted lowered (taken more than 10 C under the stated level, HR_FIRED or T_TEST_PLANNED), V saveable on request,
B finished but blocked by a flag, S checkpoint stop (no result), N not done, R refused at the start."""
import csv, sys, math, collections
BLOCKF = dict(REACH_STOP=0x4000, TEST_STOP=0x80, DWELL_NONE=0x800, CP_STOP=0x1, HOLD_REFUSED=0x2000, RELAY_SKIPPED=0x10000, RELAY_BLOCKED=0x20000, RELAY_SHORT=0x80000, RELAY_LIMIT=0x100000,
              RELAY_WINDOW=0x200000, RELAY_TIME=0x400000, T_TEST_BUDGET=0x800000, PINNED_LOW=0x1000000)
BLOCK = 0
for v in BLOCKF.values(): BLOCK |= v
REQ = 0x10000 | 0x400000
DW, NS, PLANNED, CLEARED = 0x100, 0x200, 0x4000000, 0x8000000
def fnum(s):
    try: return float(s)
    except: return float("nan")
def cones(s): return [fnum(x) for x in s.replace("+", "").split("/")] if s and s.strip() else []
def gains_ok(r):
    n = 0
    for z in range(3):
        k = r.get("z%d_kind" % z, "0")
        if k in ("", "0"): continue
        kp, ti = fnum(r.get("z%d_Kp" % z)), fnum(r.get("z%d_Ti" % z))
        if not (kp > 0 and ti > 0 and math.isfinite(kp) and math.isfinite(ti)): return False
        n += 1
    return n > 0
def cls(r):
    if r["start"] == "REFUSED": return "R"
    if r["state"] != "DONE": return "N"
    f = int(r["flags"], 16)
    if f & 1: return "S"
    b = f & BLOCK
    if b == 0:
        if not gains_ok(r): return "B"
        return "L" if (fnum(r["T_stated"]) - fnum(r["T_taken"]) > 10 or f & (0x40 | PLANNED)) else "A"
    if (b & ~REQ) == 0 and (f & DW) and not (f & NS) and gains_ok(r): return "V"
    return "B"
def key(r): return (r["v"], r["ctot"], r["top"])
def load(p): return list(csv.DictReader(open(p, newline="")))
def table(b, a, name):
    print("### %s (%d rows)" % (name, len(a)))
    cb, ca = collections.Counter(cls(r) for r in b), collections.Counter(cls(r) for r in a)
    print("| class | before | after |\n|---|---|---|")
    for k, n in (("A", "A accepted at the stated level"), ("L", "L accepted, taken lower"), ("V", "V saveable on request"), ("B", "B finished, blocked by a flag"), ("S", "S checkpoint stop (no result)"), ("N", "N not done"), ("R", "R refused at the start")):
        print("| %s | %d | %d |" % (n, cb[k], ca[k]))
    print("| accepted total (A + L) | %d | %d |" % (cb["A"] + cb["L"], ca["A"] + ca["L"]))
    print("| displayable total (A + L + V) | %d | %d |" % (cb["A"] + cb["L"] + cb["V"], ca["A"] + ca["L"] + ca["V"]))
    chg = collections.Counter((cls(x), cls(y)) for x, y in zip(b, a) if cls(x) != cls(y))
    print("\nclass changes: " + ("; ".join("%s to %s: %d" % (k[0], k[1], n) for k, n in sorted(chg.items())) or "none"))
    # identity of every row that finished on the base (state DONE and not a checkpoint stop, any class) and of the rows still stopped / refused / not done
    cols = ("T_taken", "flags", "end_h", "dwell_s", "z0_Kp", "z1_Kp", "z2_Kp", "z0_Ti", "z1_Ti", "z2_Ti", "z0_alpha", "z1_alpha", "z2_alpha", "z0_beta", "z1_beta", "z2_beta", "c6h10_cone", "c10h10_cone")
    fin = [(x, y) for x, y in zip(b, a) if x["start"] != "REFUSED" and x["state"] == "DONE" and not (int(x["flags"], 16) & 1)]
    same = [(x, y) for x, y in fin if all(x.get(c) == y.get(c) for c in cols) and cls(x) == cls(y)]
    print("rows finished on the base (DONE, no checkpoint stop): %d, identical after in class, taken level, flags, end time, gains, model and firing cones: %d" % (len(fin), len(same)))
    for x, y in fin:
        if (x, y) not in same: print("  DIFFERENT:", key(x), x["T_stated"], cls(x), "->", cls(y))
    oth = [(x, y) for x, y in zip(b, a) if (x["start"] == "REFUSED" or x["state"] != "DONE" or int(x["flags"], 16) & 1) and cls(x) == cls(y)]
    sameo = [1 for x, y in oth if x.get("flags") == y.get("flags") and x.get("end_h") == y.get("end_h")]
    print("rows refused / not done / stopped on the base and still so after: %d, same flags and end time: %d" % (len(oth), len(sameo)))
    print("longest run (end h): before %.2f after %.2f; runs over 16 h: before %d after %d" % (max(fnum(r.get("end_h")) for r in b if r.get("end_h")), max(fnum(r.get("end_h")) for r in a if r.get("end_h")),
          sum(fnum(r.get("end_h", "nan")) > 16.0 for r in b), sum(fnum(r.get("end_h", "nan")) > 16.0 for r in a)))
    print("autotune guard trips: rows with trips before %d after %d" % (sum(fnum(r.get("autotune_trips") or 0) > 0 for r in b), sum(fnum(r.get("autotune_trips") or 0) > 0 for r in a)))
    ctrl = {key(r): r for r in a if r["T_stated"] == "910"}
    def dc(r, c, col):
        x, y = cones(r.get(col, "")), cones(c.get(col, "")) if c else []
        return max(abs(p) - abs(q) for p, q in zip(x, y)) if x and y and len(x) == len(y) else float("nan")
    print("\nchanged rows (plant | stated | before | after: class, taken, end h | flags | cone 6 / cone 10 (3 zones) | control 910 cone 6 / cone 10 | worse than control c6, c10):")
    for x, y in zip(b, a):
        if cls(x) != cls(y) or x.get("T_taken") != y.get("T_taken") or x.get("flags") != y.get("flags"):
            c = ctrl.get(key(y))
            print("%s %s %s | %s | %s | %s %s %sh | %s | %s | %s | %s | %+.2f %+.2f" % (y["v"], y["ctot"], y["top"], y["T_stated"], cls(x), cls(y), y.get("T_taken", ""), y.get("end_h", ""), y.get("flag_names", ""),
                  y.get("c6h10_cone", "n/a"), y.get("c10h10_cone", "n/a"), ((c or {}).get("c6h10_cone", "n/a") + " | " + (c or {}).get("c10h10_cone", "n/a")), dc(y, c, "c6h10_cone"), dc(y, c, "c10h10_cone")))
    mx6 = mx10 = -9; nfail = 0; n = 0
    for y in a:
        if cls(y) in ("A", "L"):
            n += 1; c = ctrl.get(key(y)); w6, w10 = dc(y, c, "c6h10_cone"), dc(y, c, "c10h10_cone")
            if w6 == w6: mx6 = max(mx6, w6)
            if w10 == w10: mx10 = max(mx10, w10)
            if (w6 == w6 and w6 > 0.25) or (w10 == w10 and w10 > 0.25): nfail += 1; print("  OVER 0.25:", key(y), y["T_stated"], y["T_taken"], "%+.2f %+.2f" % (w6, w10))
    print("accepted rows after: %d; largest worsening against the 910 control: cone 6 %+.2f, cone 10 %+.2f; rows over 0.25: %d\n" % (n, mx6, mx10, nfail))
if __name__ == "__main__":
    for i in range(1, len(sys.argv) - 2, 3): table(load(sys.argv[i]), load(sys.argv[i + 1]), sys.argv[i + 2])
