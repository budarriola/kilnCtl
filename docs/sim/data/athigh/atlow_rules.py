#!/usr/bin/env python
"""ATLOW Q2: acceptance rules for a lowered test, counted over athigh_main.csv + athigh_real.csv (+ atlow q1 csv).
usage: atlow_rules.py main.csv real.csv  -> markdown on stdout"""
import csv, sys, re
def fnum(s):
    try: return float(s)
    except: return float("nan")
def cones(s): return [fnum(x.replace("+","")) for x in s.split("/")] if s.strip() else []
def worst(r, k):
    c = cones(r.get(k, ""))
    return max((abs(x) for x in c), default=float("nan"))
rows = []
for p in sys.argv[1:]:
    for r in csv.DictReader(open(p)): r["src"] = p; rows.append(r)
def key(r): return (r["v"], r["ctot"], r["top"])
ctl = {key(r): r for r in rows if r["T_stated"] == "910"}
def accepted_today(r): return r["state"] == "DONE" and r["accept_block_flags"] == "no"
def lowered(r): return accepted_today(r) and "HR_FIRED" in r["flag_names"] and fnum(r["T_stated"]) - fnum(r["T_taken"]) > 10
def lowering(r): return fnum(r["T_stated"]) - fnum(r["T_taken"])
def hold1200_max(r): return max(fnum(r["z%d_hold1200_model" % z]) for z in range(3))
def rails_pinned(r): return hold1200_max(r) > 1.0
rules = {
 "R0 today (accept)": lambda r: True,
 "R1 lowering <= 100 C": lambda r: lowering(r) <= 100,
 "R2 never (lowered = not accepted, plain warning)": lambda r: False,
 "R3 every zone's loss model hold duty at 1200 C <= 0.95 (no zone at its rail at the cone 6 level)": lambda r: hold1200_max(r) <= 0.95,
}
def fires(r):  # (worst cone 6 h10, worst cone 10 h10, g1 trips in either)
    return worst(r, "c6h10_cone"), worst(r, "c10h10_cone"), (r.get("c6h10_trips", "") not in ("", "0")) or (r.get("c10h10_trips", "") not in ("", "0"))
for grp, sel in (("main grid (126 rows)", lambda r: "real" not in r["src"]), ("x2 / x3 grid", lambda r: "real" in r["src"])):
    g = [r for r in rows if sel(r)]
    acc = [r for r in g if accepted_today(r)]
    low = [r for r in acc if lowered(r)]
    print("\n### %s: %d rows, %d accepted today, %d of them lowered by more than 10 C\n" % (grp, len(g), len(acc), len(low)))
    a6 = sum(1 for r in acc if not lowered(r) and fires(r)[0] <= 0.35); a10 = sum(1 for r in acc if not lowered(r) and fires(r)[1] <= 0.35)
    print("Accepted and not lowered: %d rows; cone 6 within 0.35 on %d, cone 10 within 0.35 on %d.\n" % (len(acc) - len(low), a6, a10))
    print("| rule for a lowered result | lowered accepted | of those cone 6 within 0.35 (all zones) | cone 10 within 0.35 | firing trips | worse than the same plant at 910 C by > 0.35 cone (cone 6 / cone 10) | accepted in total |")
    print("|---|---|---|---|---|---|---|")
    for n, f in rules.items():
        ok = [r for r in low if f(r)]
        c6 = sum(1 for r in ok if fires(r)[0] <= 0.35); c10 = sum(1 for r in ok if fires(r)[1] <= 0.35); tr = sum(1 for r in ok if fires(r)[2])
        w6 = w10 = 0
        for r in ok:
            c = ctl.get(key(r))
            if c is not None and accepted_today(c):
                if fires(r)[0] > fires(c)[0] + 0.35: w6 += 1
                if fires(r)[1] > fires(c)[1] + 0.35: w10 += 1
        print("| %s | %d | %d | %d | %d | %d / %d | %d |" % (n, len(ok), c6, c10, tr, w6, w10, len(acc) - len(low) + len(ok)))
print("\n### the lowered rows\n\n| plant | stated | taken | lowering | hold 1200 model (max zone) | worst cone 6 / cone 10 (h10) | firing trips | same plant at 910: cone 6 / cone 10 |\n|---|---|---|---|---|---|---|---|")
for r in rows:
    if lowered(r):
        c = ctl.get(key(r)); cf = ("%.2f / %.2f" % fires(c)[:2]) if c is not None and accepted_today(c) else "not accepted"
        print("| %s x%s Top %s | %s | %s | %.0f | %.2f | %.2f / %.2f | %s | %s |" % (r["v"], r["ctot"], r["top"], r["T_stated"], r["T_taken"], lowering(r), hold1200_max(r), fires(r)[0], fires(r)[1], "yes" if fires(r)[2] else "no", cf))
