#!/usr/bin/env python
"""Builds the markdown tables of docs/sim/ATHIGH_STUDY.md from the CSVs of athigh_run.py / athigh_g1.py. usage: athigh_tables.py <main.csv> <real.csv> <fine.csv> <g1.csv>"""
import csv, sys, collections
BLOCK = ["REACH_STOP", "TEST_STOP", "DWELL_NONE", "CP_STOP", "HOLD_REFUSED", "RELAY_SKIPPED", "RELAY_BLOCKED", "RELAY_SHORT", "RELAY_LIMIT", "RELAY_WINDOW", "RELAY_TIME", "T_TEST_BUDGET", "PINNED_LOW"]
def cls(r):
    T = int(r["T_stated"]); fl = r.get("flag_names", "").split("|")
    if r["start"] != "accepted": return "R"
    if r["state"] != "DONE": return "N"          # relay guard / engine ended not done
    if "CP_STOP" in fl: return "S"
    b = [f for f in BLOCK if f in fl]
    try: tk = float(r["T_taken"])
    except: tk = float("nan")
    if b: return "B"
    ok = all(r.get("z%d_Kp" % z, "nan") not in ("nan", "-nan", "") and r.get("z%d_kind" % z, "0") != "0" for z in range(3))
    if not ok: return "B"
    return "A" if abs(tk - T) < 3 else "L"       # L: accepted but the test was taken lower (climb detector)
LEG = "A accepted at the stated level; L accepted but the test was taken lower (climb detector, flag HR_FIRED only); B finished but blocked from storage by a flag (reach stop, relay skipped or time, test budget ...); S checkpoint stop (run estimate over 16 h, no result); N not done (relay guard trip, no result); R start refused"
def main_table(rows, plants, Ts):
    d = {(r["v"], r["ctot"], r["top"], int(r["T_stated"])): r for r in rows}
    out = ["| plant (variant, mass J/C, Top element) | " + " | ".join(str(t) for t in Ts) + " |", "|---|" + "---|" * len(Ts)]
    for p in plants:
        cells = []
        for T in Ts:
            r = d.get(p + (T,))
            if not r: cells.append("-"); continue
            c = cls(r); h = r.get("end_h", "")
            extra = ""
            if c == "L": extra = " %.0f" % float(r["T_taken"])
            if c == "B": extra = " " + ",".join(f for f in BLOCK if f in r["flag_names"].split("|"))[:30]
            cells.append("%s %sh%s" % (c, h, extra))
        out.append("| %s %s %s | " % p + " | ".join(cells) + " |")
    return "\n".join(out)
if __name__ == "__main__":
    mc, rc, fc, gc = sys.argv[1:5]
    rows = list(csv.DictReader(open(mc)))
    top = lambda t: {"stock": "stock 0.855", "1.0": "1.0", "0.7": "0.70"}[t]
    plants = [(v, c, t) for v in ("nominal", "fast", "slow") for c in ("22000", "33000") for t in ("stock", "1.0", "0.7")]
    print(LEG); print()
    print(main_table(rows, plants, [910, 1000, 1100, 1200, 1220, 1250, 1290]))
    print()
    rr = list(csv.DictReader(open(rc)))
    pr = [(v, c, t) for v in ("nominal", "slow") for c in ("44000", "66000") for t in ("stock", "0.7")]
    print(main_table(rr, pr, [910, 1000, 1100, 1200, 1220, 1250, 1290]))
    print()
    tot = collections.Counter(cls(r) for r in rows if int(r["T_stated"]) >= 1000)
    print("main grid classes (T>=1000):", dict(tot))
