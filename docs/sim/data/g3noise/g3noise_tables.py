#!/usr/bin/env python3
"""Tables for docs/sim/G3NOISE_STUDY.md from sweep_main.csv and weld_main.csv. usage: g3noise_tables.py <dir>"""
import csv, sys, os, collections
D = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
rows = list(csv.DictReader(open(os.path.join(D, "sweep_main.csv"))))
GN = {"fail": "(a) four failing plants (v2, no CT)", "onez": "(b) healthy one-zone plants (6 plants x 3 profiles)", "three": "(c) standard 3-zone (reh3 v0, v2 x1.5; 3 profiles)", "owner": "(d) ownerkiln nom 3-zone (h10 cone 6)"}
MN = {0: "production", 1: "mode 1 (first probe, dropped) confirm 2 windows", 2: "A: sliding 180 s span", 3: "B: noise-aware threshold", 4: "C: sliding 180 s span plus noise-aware threshold"}
NOISE = ["%.1f" % (0.5 * i) for i in range(9)]
for m in (0, 1, 2, 3, 4):
    print("\n### Mode %d: %s (false guard 3 faults / runs; runs = cells x 20 seeds)\n" % (m, MN[m]))
    print("| group | cells | " + " | ".join(NOISE) + " |\n|---|---|" + "---|" * 9)
    for g in ("fail", "onez", "three", "owner"):
        rs = [r for r in rows if r["mode"] == str(m) and r["grp"] == g]
        if not rs: continue
        cells = len({(r["v"], r["c"], r["pwr"], r["prof"]) for r in rs})
        out = []
        for n in NOISE:
            x = [r for r in rs if "%.1f" % float(r["noise"]) == n]
            out.append("%d/%d" % (sum(int(r["g3_false"]) for r in x), len(x)))
        print("| %s | %d | " % (GN[g], cells) + " | ".join(out) + " |")
print("\n### Other guards that ended a firing (not guard 3), mode 0, per group and noise: first-guard counts\n")
for g in ("fail", "onez", "three", "owner"):
    c = collections.Counter((r["noise"], r["trip_guard"]) for r in rows if r["mode"] == "0" and r["grp"] == g and r["flt"] == "1" and r["g3_false"] == "0")
    print(g, dict(sorted(c.items())))

# ---- welded relay detection (weld_main.csv) ----
wp = os.path.join(D, "weld_main.csv")
if os.path.exists(wp):
    W = list(csv.DictReader(open(wp)))
    PL = {("onez", "0"): "one-zone v0 x1.5", ("onez", "2"): "one-zone v2 x1.5", ("three", "0"): "3-zone v0 x1.5", ("three", "2"): "3-zone v2 x1.5", ("owner", "3"): "ownerkiln nom 3-zone"}
    print("\n### Welded relay (zone 0 contact stuck on, no current sensor), detection by guard 3: production vs remedies\n")
    print("Detection = first trip is guard 3 after the injection. Delay = trip second minus injection second; T = true sensor node of the weld zone at the trip. Paired by seed: extra = remedy minus production for the same seed.\n")
    print("| plant | injection (true C) | noise | detected prod / n | prod delay s (min..max) | prod T at trip C | mode 1 extra delay s / C (max) | A extra delay s / C (max) | B extra delay s / C (max) | C extra delay s / C (max) | detected m1/A/B/C |")
    print("|---|---|---|---|---|---|---|---|---|---|---|")
    by = collections.defaultdict(dict)
    for r in W: by[(r["grp"], r["v"], r["inj"], r["noise"])].setdefault(r["mode"], {})[r["seed"]] = r
    for k in sorted(by, key=lambda x: (x[0], x[1], {"300": 0, "600": 1, "1000": 2, "hold": 3}[x[2]], float(x[3]))):
        m0 = by[k]["0"]; det0 = {s: r for s, r in m0.items() if r["trip_guard"] == "guard 3" and r["inj_s"]}
        if not det0 and not any(r["trip_guard"] == "guard 3" for m in "1234" for r in by[k][m].values()): continue
        dl = [float(r["delay_s"]) for r in det0.values()]; tt = [float(r["trip_C"]) for r in det0.values()]
        cells = []; dets = []
        for m in "1234":
            ex_d = []; ex_c = []; nd = 0
            for s, r0 in det0.items():
                r = by[k][m].get(s)
                if r and r["trip_guard"] == "guard 3" and r["inj_s"]:
                    nd += 1; ex_d.append(float(r["delay_s"]) - float(r0["delay_s"])); ex_c.append(float(r["trip_C"]) - float(r0["trip_C"]))
            dets.append("%d" % nd)
            cells.append("%+.0f / %+.0f" % (max(ex_d), max(ex_c)) if ex_d else "-")
        print("| %s | %s | %s | %d/%d | %.0f..%.0f | %.0f..%.0f | %s | %s | %s | %s | %s |" % (PL[(k[0], k[1])], k[2], k[3], len(det0), len(m0), min(dl), max(dl), min(tt), max(tt), cells[0], cells[1], cells[2], cells[3], "/".join(dets)))
    print("\nRows never detected by guard 3 in production nor in any remedy (the welded kiln finished the firing or ended by another guard): ")
    nd = sorted({(PL[(k[0], k[1])], k[2]) for k in by if not any(r["trip_guard"] == "guard 3" for m in "01234" for r in by[k][m].values())})
    print(", ".join("%s @ %s" % x for x in nd))
