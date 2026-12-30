#!/usr/bin/env python3
"""Tables of docs/sim/AT_OWNERKILN3_STUDY.md from results/*.jsonl. usage: at3_make_tables.py <results dir>"""
import json, sys, os, collections, statistics as st
D = sys.argv[1]
def load(n): p = os.path.join(D, n); return [json.loads(l) for l in open(p)] if os.path.exists(p) else []
order = ["default", "022", "018", "010", "06", "04", "1", "5", "6", "8", "10"]
ok = lambda r: r["class"] in ("result", "saveable on request")
def rg(v, f="%.1f"):
    v = [x for x in v if x is not None and x == x]
    if not v: return "-"
    return f % min(v) if f % min(v) == f % max(v) else (f + " to " + f) % (min(v), max(v))
def T1(rows, title):
    print("\n### %s\n" % title)
    print("| level | taken C | result / on request / refused / other (of 9) | hours (all rows) | hours (saveable) | RAMP / HOLD / CLIMB / SETTLE / DWELL h (mean) | energy kWh | peak C |")
    print("|---|---|---|---|---|---|---|---|")
    for lv in order:
        g = [r for r in rows if r["level"] == lv and r["mode"] == "cold"]
        if not g: continue
        c = collections.Counter(r["class"] for r in g)
        ph = lambda k: "%.1f" % (sum(r.get("phase_h", {}).get(k, 0) for r in g) / len(g))
        print("| %s | %s | %d / %d / %d / %d | %s | %s | %s | %s | %s |" % (lv, rg([r.get("t_test") for r in g], "%.0f"), c["result"], c["saveable on request"], c["refused"], c["stopped"] + c["tripped"] + c["not started"],
              rg([r["hours"] for r in g]), rg([r["hours"] for r in g if ok(r)]), " / ".join(ph(k) for k in ("RAMP", "HOLD", "CLIMB", "SETTLE", "DWELL")), rg([r.get("energy_kwh") for r in g], "%.0f"), rg([r.get("peak") for r in g], "%.0f")))
def T2(rows):
    print("\n### Gains of the saveable results (median over the saveable rows of nominal and low bracket, 3 seeds)\n")
    print("| level | rows | Kp bottom / mid / top | Ti s bottom / mid / top | K bottom / mid / top | tau s bottom / mid / top | loss curve (zones with alpha/beta) |")
    print("|---|---|---|---|---|---|---|")
    for lv in order:
        g = [r for r in rows if r["level"] == lv and r["mode"] == "cold" and ok(r) and r["bracket"] in ("nom", "low")]
        if not g: continue
        m = lambda f, z: st.median(r["zones"][z][f] for r in g)
        lc = collections.Counter(sum(1 for x in r["rxz"][1:] if " lsrc 2" in x) for r in g)
        print("| %s | %d | %.4f / %.4f / %.4f | %d / %d / %d | %d / %d / %d | %d / %d / %d | %s |" % (lv, len(g), m("Kp", 0), m("Kp", 1), m("Kp", 2), m("Ti", 0), m("Ti", 1), m("Ti", 2), m("K", 0), m("K", 1), m("K", 2), m("tau", 0), m("tau", 1), m("tau", 2), ", ".join("%d zones: %d rows" % (k, v) for k, v in sorted(c_.items())) if (c_ := lc) else ""))
def T3(fire, title):
    print("\n### %s\n" % title)
    print("| gains from | cone | rows | finished (short counts) | cone error bottom / mid / top (min to max) | end of run h | zones' hottest sensor node C (max) |")
    print("|---|---|---|---|---|---|---|")
    g = collections.defaultdict(list)
    for r in fire:
        if "|L|" in r["name"]: continue
        g[(r["name"].split("|")[2] if "|" in r["name"] else r["name"], r["cl"])].append(r)
    for lv in order + ["setL", "benchB"]:
        for c in ("04", "6", "10"):
            x = g.get((lv, c))
            if not x: continue
            o = [r for r in x if "cone_err" in r and r["cone_err"][0] == r["cone_err"][0] and abs(r["cone_err"][0]) < 99]
            if not o: print("| %s | %s | %d | %d | trip before heat | - | - |" % (lv, c, len(x), sum(1 for r in x if r.get("finished") and not r.get("faulted")))); continue
            rn = lambda z: "%+.2f to %+.2f" % (min(r["cone_err"][z] for r in o), max(r["cone_err"][z] for r in o))
            print("| %s | %s | %d | %d | %s / %s / %s | %s | %d |" % (lv, c, len(x), sum(1 for r in x if r.get("finished") and not r.get("faulted")), rn(0), rn(1), rn(2), rg([r["total_h"] for r in o]), max(max(r["peakS"]) for r in o)))
if __name__ == "__main__":
    base = load("at_rows.jsonl")
    T1(base, "Autotune from cold, wizard settings, candling No (ownerkiln3; 3 brackets x 3 seeds per level)")
    T1([dict(r, mode="cold") for r in base if r["mode"] == "L"], "Same with set L entered (gains, model, loss curve, volume 197 L, 3 x 3600 W)")
    T2(base)
    T3(load("fire_v0_at_rows.jsonl"), "Firings with the gains of each level (nominal supply, own bracket)")
    for n in ("n5", "n8"):
        T1(load(n + ".jsonl"), "Noise on the top thermocouple, constant %s C step from 500 C: autotune" % n[1])
        T3(load("fire_v0_%s.jsonl" % n), "Noise %s C: firings with those gains, same noise" % n[1])
