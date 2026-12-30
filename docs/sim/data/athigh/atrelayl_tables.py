#!/usr/bin/env python
"""ATRELAYL tables. usage: atrelayl_tables.py <dir with base_main.csv, a_main.csv, ... > [variants...]
Reads the CSVs made by atrelayl_run.py (one set per candidate: base, a, b, c1, c2; main and real grids).
Prints: Q1 stored dead time of the dwell-only rows against the relay-checked rows of the same plant and the true hot dead time;
Q2/Q3 firing errors of the saveable rows per candidate; the identity proof for every other row."""
import csv, sys, math, os
D = sys.argv[1] if len(sys.argv) > 1 else "."
VARS = sys.argv[2:] or ["base", "a", "b", "c1", "c2"]
F = dict(REACH_STOP=0x4000, TEST_STOP=0x80, DWELL_NONE=0x800, CP_STOP=0x01, HOLD_REFUSED=0x2000, RELAY_SKIPPED=0x10000, RELAY_BLOCKED=0x20000, RELAY_SHORT=0x80000, RELAY_LIMIT=0x100000, RELAY_WINDOW=0x200000, RELAY_TIME=0x400000, T_TEST_BUDGET=0x800000, PINNED_LOW=0x1000000)
BLOCK = 0
for v in F.values(): BLOCK |= v
REQ = F["RELAY_SKIPPED"] | F["RELAY_TIME"]
DW, NS = 0x100, 0x200
FIRE = ["c04h0", "c04h10", "c6h0", "c6h10", "c10h0", "c10h10"]

def rd(var, g):
    p = os.path.join(D, "%s_%s.csv" % (var, g))
    return list(csv.DictReader(open(p, newline=""))) if os.path.exists(p) else None

def key(r): return (r["v"], r["ctot"], r["top"], r["T_stated"])

def gains_ok(r):
    n = 0
    for z in range(3):
        k = r.get("z%d_kind" % z, "0")
        if k in ("", "0"): continue
        try: kp = float(r["z%d_Kp" % z]); ti = float(r["z%d_Ti" % z])
        except Exception: return False
        if not (kp > 0 and ti > 0 and math.isfinite(kp) and math.isfinite(ti)): return False
        n += 1
    return n > 0

def cls(r):
    if r["state"] != "DONE": return "notdone"
    f = int(r["flags"], 16); b = f & BLOCK
    if b == 0: return "accepted" if gains_ok(r) else "nogains"
    if (b & ~REQ) == 0 and (f & DW) and not (f & NS) and gains_ok(r): return "saveable"
    return "blocked"

def quick(r):
    return any(r.get("z%d_kind" % z, "") in ("2", "3") for z in range(3))

def fl(x):
    try: return float(x)
    except Exception: return float("nan")

def cones(r, k):
    s = r.get(k + "_cone", "")
    try: return [float(x) for x in s.split("/")]
    except Exception: return None

def worst(r, ks=FIRE):
    w = None
    for k in ks:
        c = cones(r, k)
        if c: w = max(w or 0.0, max(abs(x) for x in c))
    return w

def fmt(c): return " / ".join("%+.2f" % x for x in c) if c else "-"

def main():
    data = {v: {g: rd(v, g) for g in ("main", "real")} for v in VARS}
    base = data["base"]
    print("## Q1 stored dead time of the dwell-only rows (s). ff_l is the stored model dead time (L + one heater window); L the raw tangent; lmeas the bring-up first response; true = plant dead time at the test level + tube lag there")
    print("grid | plant, capacity, Top, stated C | class | zone ff_l (base) | zone ff_l (a) | zone ff_l (b) | zone lmeas | true hot L + tube lag")
    for g in ("main", "real"):
        for r in base[g]:
            if r["state"] != "DONE" or "RELAY_SKIPPED" not in r["flag_names"] or not r.get("z0_ffl") or r["z0_ffl"] == "nan": continue
            def col(var):
                rr = {key(x): x for x in ((data.get(var) or {}).get(g) or [])}.get(key(r))
                return "/".join("%.0f" % fl(rr["z%d_ffl" % z]) for z in range(3)) if rr else "-"
            tr = "/".join("%.0f" % (fl(r["z%d_ltrue" % z]) + fl(r["z%d_tube" % z])) for z in range(3))
            lm = "/".join("%.0f" % fl(r["z%d_lmeas" % z]) for z in range(3))
            print("%s | %s %s %s %s | %s | %s | %s | %s | %s | %s" % (g, r["v"], r["ctot"], r["top"], r["T_stated"], cls(r), col("base"), col("a"), col("b"), lm, tr))
    print("\nrelay-checked rows (accepted, relay measured) on the same plants: ff_l per zone")
    seen = set()
    for g in ("main", "real"):
        for r in base[g]:
            if cls(r) == "accepted" and "RELAY_DONE" in r["flag_names"] and r.get("z0_ffl") and r["z0_ffl"] != "nan":
                pk = (g, r["v"], r["ctot"], r["top"])
                if pk in seen: continue
                seen.add(pk)
                print("%s | %s %s %s %s | ff_l %s | rflags %s | true+tube %s" % (g, r["v"], r["ctot"], r["top"], r["T_stated"], "/".join("%.0f" % fl(r["z%d_ffl" % z]) for z in range(3)), "/".join(r["z%d_rflags" % z] for z in range(3)), "/".join("%.0f" % (fl(r["z%d_ltrue" % z]) + fl(r["z%d_tube" % z])) for z in range(3))))
    print("\n## Q2/Q3 firing errors (cones, bottom / middle / top) of the saveable rows, per candidate. Worst = largest absolute cone error over the six firings (cone 04, 6, 10 with hold 0 and 10 min)")
    for g in ("main", "real"):
        for r in base[g]:
            if cls(r) != "saveable": continue
            print("\n%s: %s %s %s stated %s" % (g, r["v"], r["ctot"], r["top"], r["T_stated"]))
            for var in VARS:
                rr = {key(x): x for x in ((data.get(var) or {}).get(g) or [])}.get(key(r))
                if not rr: print("  %-5s not run" % var); continue
                tr = "/".join(rr.get(k + "_trips", "") or "0" for k in ("c6h10", "c10h10"))
                print("  %-5s Kp %s Ti %s ffl %s | c6h10 %s | c10h10 %s | worst %.2f | firing trips c6 %s c10 %s | autotune trips %s | cls %s" % (var,
                      "/".join(rr["z%d_Kp" % z][:6] for z in range(3)), "/".join(rr["z%d_Ti" % z] for z in range(3)), "/".join(rr["z%d_ffl" % z] for z in range(3)),
                      fmt(cones(rr, "c6h10")), fmt(cones(rr, "c10h10")), worst(rr) or float("nan"), rr.get("c6h10_trips", ""), rr.get("c10h10_trips", ""), rr.get("autotune_trips", ""), cls(rr)))
    print("\n## Identity: rows of every other class against base (the full CSV row, all columns)")
    for var in VARS:
        if var == "base": continue
        for g in ("main", "real"):
            b = {key(x): x for x in base[g]}
            n = same = 0; diffrows = []
            for x in data[var][g] or []:
                r = b[key(x)]
                if cls(r) == "saveable": continue
                if quick(r): continue
                n += 1
                if all(x.get(c) == r.get(c) for c in set(x) | set(r)): same += 1
                else: diffrows.append((key(x), cls(r), [c for c in set(x) | set(r) if x.get(c) != r.get(c)][:6]))
            print("%s %s: %d rows with no dwell-only or fit-failed zone and not saveable, %d bit-identical (all columns)" % (var, g, n, same))
            for d in diffrows[:12]: print("   differs", d)
    print("\n## Other rows that carry a dwell-only or fit-failed (kind 2 or 3) result and are not saveable (today accepted fit-failed rows, or blocked): worst cone error base vs candidate")
    for g in ("main", "real"):
        for r in base[g]:
            if cls(r) == "saveable" or not quick(r): continue
            line = "%s %s %s %s %s [%s]:" % (g, r["v"], r["ctot"], r["top"], r["T_stated"], cls(r))
            for var in VARS:
                rr = {key(x): x for x in ((data.get(var) or {}).get(g) or [])}.get(key(r))
                line += " %s worst %s" % (var, "%.2f" % worst(rr) if rr and worst(rr) is not None else "-")
            print(line)
    print("\n## Saveable rows whose firing got worse than base by more than 0.35 cone in any zone or firing, or gained a trip")
    for var in VARS:
        if var == "base": continue
        for g in ("main", "real"):
            b = {key(x): x for x in base[g]}
            for x in data[var][g] or []:
                r = b[key(x)]
                if cls(r) != "saveable": continue
                for k in FIRE:
                    c0, c1 = cones(r, k), cones(x, k)
                    if c0 and c1 and any(abs(abs(q) - abs(p)) > 0.35 and abs(q) > abs(p) for p, q in zip(c0, c1)): print("%s %s %s %s: base %s -> %s worse than 0.35" % (var, g, key(x), k, fmt(c0), fmt(c1)))
                    t0, t1 = r.get(k + "_trips", ""), x.get(k + "_trips", "")
                    if t0 != t1: print("%s %s %s %s: trips base %r vs %r" % (var, g, key(x), k, t0, t1))
                if r.get("autotune_trips") != x.get("autotune_trips"): print("%s %s %s: autotune trips %r vs %r" % (var, g, key(x), r.get("autotune_trips"), x.get("autotune_trips")))

main()
