#!/usr/bin/env python3
"""Prints the markdown tables of docs/sim/STEPFAULT_STUDY.md from the CSVs next to it (python stepfault_report.py [datadir])."""
import csv, os, re, sys
from collections import defaultdict, Counter
import numpy as np
D = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))


def load(n):
    rows = list(csv.DictReader(open(os.path.join(D, "stepfault_%s.csv" % n))))
    for r in rows:
        for k, v in list(r.items()):
            if v == "": r[k] = None; continue
            try: r[k] = float(v)
            except ValueError: pass
    return rows


med = lambda x: float(np.median(x))
nf, wk = load("nofault"), load("weak")
CN = ["cone_bot", "cone_mid", "cone_top"]
base = {(r["plant"], r["prof"]): r for r in nf}
usable = {k for k, r in base.items() if r["end"] != "fault"}  # a plant/profile whose own no-fault firing trips (C10RPL on the slow plants, guard 1) is left out of cone comparisons
DET = [("rt_first", "executor ride-through (existing drop check)"), ("jump", "JUMP: a reading moves 25 C or more between two 10 s samples"), ("g8_75", "guard 8 at 75 C / 600 s"),
       ("g8_100", "guard 8 at 100 C / 600 s"), ("g8_150", "guard 8 at 150 C / 600 s"), ("g8_50", "guard 8 at 50 C / 600 s"), ("rail", "RAIL: CT duty >= 0.97 for 30 min"), ("raillow", "RAILLOW: RAIL and reading 40 C under the other zones")]


def fa_table():
    print("| detector | false alarms, 48 no-fault rows | false alarms, 64 weak-Top slow rows |\n|---|---|---|")
    for k, nm in DET:
        print("| %s | %d | %d |" % (nm, sum(r[k] >= 0 for r in nf), sum(r[k] >= 0 for r in wk)))
    print("\nLargest cross-zone reading spread: no-fault %.1f C (longest time above 50 C: %.0f s), weak-Top %.1f C (above 50 C %.0f s, above 75 C %.0f s, above 100 C %.0f s)." % (
        max(r["max_spread_c"] for r in nf), max(r["g8_50_longest_s"] for r in nf), max(r["max_spread_c"] for r in wk), max(r["g8_50_longest_s"] for r in wk), max(r["g8_75_longest_s"] for r in wk), max(r["g8_100_longest_s"] for r in wk)))


def outcome_table(rows, title):
    G = defaultdict(list)
    for r in rows:
        if (r["plant"], r["prof"]) in usable: G[(r["step"], int(r["zone"]))].append(r)
    print("\n%s\n\n| step C | zone | rows | DONE / capped / FAULT | first trip (guard: count, median s after the step) | fault zone cone vs its no-fault row, DONE rows: median [min..max] | worst other zone | existing drop check entered ride-through |\n|---|---|---|---|---|---|---|---|" % title)
    for k in sorted(G, key=lambda k: (k[0] > 0, abs(k[0]), k[1])):
        rs = G[k]; z = k[1]; ok = [r for r in rs if r["end"] in ("done", "capped")]; fl = [r for r in rs if r["end"] == "fault"]
        gd = Counter()
        dl = defaultdict(list)
        for r in fl:
            m = re.search(r"g(\d+)", r["first_trip"] or "")
            g = ("Pico S%d" % (int(m.group(1)) - 100) if int(m.group(1)) >= 100 else "g%s" % m.group(1)) if m else "-"
            gd[g] += 1; dl[g].append(r["first_trip_s"] - r["inj_s"])
        trips = ", ".join("%s: %d (%.0f s)" % (g, n, med(dl[g])) for g, n in gd.most_common()) or "-"
        d = [r[CN[z]] - base[(r["plant"], r["prof"])][CN[z]] for r in ok]
        nb = [max(r[c] - base[(r["plant"], r["prof"])][c] for i, c in enumerate(CN) if i != z) for r in ok]
        rt = sum(1 for r in rs if r["rt_first"] is not None and r["rt_first"] >= r["inj_s"] - 1)
        print("| %+d | %s | %d | %d / %d / %d | %s | %s | %s | %d of %d |" % (k[0], ["bottom", "middle (J7)", "top"][z], len(rs), sum(r["end"] == "done" for r in rs), sum(r["end"] == "capped" for r in rs), len(fl), trips,
              ("%+.2f [%+.2f..%+.2f]" % (med(d), min(d), max(d))) if d else "-", ("%+.2f" % max(nb)) if nb else "-", rt, len(rs)))


def det_table(rows_by_class):
    print("\n| detector | " + " | ".join(rows_by_class.keys()) + " |\n|---|" + "---|" * len(rows_by_class))
    for k, nm in DET:
        cells = []
        for cls, rs in rows_by_class.items():
            x = [r[k] - r["inj_s"] for r in rs if r[k] is not None and r[k] >= 0]
            cells.append("%d of %d%s" % (len(x), len(rs), (", median %.0f s" % med(x)) if x else ""))
        print("| %s | %s |" % (nm, " | ".join(cells)))


def q1_report():
    q1, q1b, q1nm, wf = load("q1"), load("q1b"), load("q1nm"), load("weakfault")
    print("### False alarms\n"); fa_table()
    outcome_table(q1 + q1b, "### Stored model (autotune gains and model of the plant file)")
    outcome_table(q1nm, "### No stored model (gains kept, feedforward and loss model dropped on all zones)")
    cls = {}
    for lab, f in (("-200 / -100 (ride-through size), zone 0 and 2", lambda r: r["step"] in (-200, -100) and r["zone"] in (0, 2)), ("-200 / -100, middle (J7)", lambda r: r["step"] in (-200, -100) and r["zone"] == 1),
                   ("-75 / -60 / -50", lambda r: r["step"] in (-75, -60, -50)), ("+50 / +60 / +75", lambda r: r["step"] in (50, 60, 75)), ("+100", lambda r: r["step"] == 100)):
        cls[lab] = [r for r in q1 + q1b if f(r) and (r["plant"], r["prof"]) in usable]
    print("\n### Detectors against the steps (stored model rows; detections counted at or after the step)"); det_table(cls)
    wfb = {(r["plant"], r["prof"]): r for r in wk if r["weak"] == "top x0.95"}
    print("\n### Weak Top x0.95 of its own power, slow plants, step on the top zone (cone against the same weak-Top no-fault row)")
    G = defaultdict(list)
    for r in wf:
        if wfb[(r["plant"], r["prof"])]["end"] != "fault": G[r["step"]].append(r)
    print("\n| step C | rows | DONE / capped / FAULT | top cone vs weak-Top no-fault: median [min..max] | other zones max | ride-through |\n|---|---|---|---|---|---|")
    for st in sorted(G):
        rs = G[st]; ok = [r for r in rs if r["end"] in ("done", "capped")]
        d = [r["cone_top"] - wfb[(r["plant"], r["prof"])]["cone_top"] for r in ok]; nb = [max(r[c] - wfb[(r["plant"], r["prof"])][c] for c in CN[:2]) for r in ok]
        print("| %+d | %d | %d / %d / %d | %s | %s | %d |" % (st, len(rs), sum(r["end"] == "done" for r in rs), sum(r["end"] == "capped" for r in rs), sum(r["end"] == "fault" for r in rs),
              ("%+.2f [%+.2f..%+.2f]" % (med(d), min(d), max(d))) if d else "-", ("%+.2f" % max(nb)) if nb else "-", sum(1 for r in rs if r["rt_first"] is not None and r["rt_first"] >= 0)))


def q2_report():
    q = load("q2"); b2 = {(r["plant"], r["prof"]): r for r in q if r["mask"] == 0}
    print("\n### Q2: zones without a stored model, no fault (8 profiles x 3 plant variants per kiln size)\n")
    print("| kiln | missing | zone mask | rows | new FAULTs (baseline trips excluded) | missing-zone cone shift vs all-stored: median / max abs | hours shift: median / max | cone shift of the other zones: min .. max |\n|---|---|---|---|---|---|---|---|")
    for ct, lab in (("22000", "x1"), ("33000", "x1.5")):
        for kind, kl in (("model", "FF model + loss model"), ("loss", "loss model only")):
            for mk, zl in ((1, "bottom"), (2, "middle"), (4, "top"), (7, "all three")):
                rs = [r for r in q if r["mask"] == mk and r["model"].startswith(kind) and r["plant"].endswith(ct)]
                ok = [(r, b2[(r["plant"], r["prof"])]) for r in rs if b2[(r["plant"], r["prof"])]["end"] != "fault"]
                nf_ = sum(1 for r, b in ok if r["end"] == "fault")
                both = [(r, b) for r, b in ok if r["end"] != "fault"]
                zs = [z for z in range(3) if mk >> z & 1]
                dz = [max(abs(r[CN[z]] - b[CN[z]]) for z in zs) for r, b in both]
                dzs = [[r[CN[z]] - b[CN[z]] for z in zs] for r, b in both]
                dh = [r["hours"] - b["hours"] for r, b in both]
                ot = [r[CN[z]] - b[CN[z]] for r, b in both for z in range(3) if z not in zs]
                print("| %s | %s | %s (%d) | %d | %d of %d | %.2f / %.2f | %+.2f / %+.2f | %s |" % (lab, kl, zl, mk, len(rs), nf_, len(ok), med(dz), max(dz), med(dh), max(dh), ("%+.2f .. %+.2f" % (min(ot), max(ot))) if ot else "-"))
    print("\nPer profile, slow x1.5 plant (R_2_33000), bottom zone model missing (m1), bottom loss model missing (l1), all three models missing (m7):\n")
    print("| profile | all stored | bottom no model | bottom no loss model | all no model |\n|---|---|---|---|---|")
    for pr in sorted({r["prof"] for r in q}):
        def f(r): return "%s %.2f h %+.2f/%+.2f/%+.2f%s" % (r["end"], r["hours"], r["cone_bot"], r["cone_mid"], r["cone_top"], (" (%s)" % r["first_trip"]) if r["first_trip"] else "")
        g = lambda mk, kind: [x for x in q if x["plant"] == "R_2_33000" and x["prof"] == pr and x["mask"] == mk and x["model"].startswith(kind)][0]
        print("| %s | %s | %s | %s | %s |" % (b2[("R_2_33000", pr)]["pname"], f(b2[("R_2_33000", pr)]), f(g(1, "model")), f(g(1, "loss")), f(g(7, "model"))))


def q3_report():
    a, nr, s = load("q3"), load("q3_noramp"), load("q3seg"); nrb = {(r["plant"], r["prof"]): r for r in nr}
    print("\n### Q3: extra time over the plan, ramp assist on vs off (hold end against the plan's time to the same point)\n")
    print("| plant | profile | plan h | real h | extra h | of which arrival gate wait h | ramp-lock h | stretch h | lead back-off h | cones bot/mid/top | assist OFF: extra h | cones |\n|---|---|---|---|---|---|---|---|---|---|---|---|")
    for r in a:
        if r["plant"] in ("R_0_22000", "R_1_33000", "R_2_33000") and int(r["prof"]) in (0, 1, 2, 3, 4, 14, 15, 16, 17):
            n = nrb[(r["plant"], r["prof"])]
            print("| %s | %s | %.2f | %.3f | %+.3f | %.3f | %.3f | %.3f | %.3f | %+.2f/%+.2f/%+.2f | %+.3f | %+.2f/%+.2f/%+.2f |" % (r["plant"], r["pname"][:30], r["plan_h"], r["real_h"], r["extra_h"], r["arrwait_h"], r["lock_h"], r["stretch_h"], r["backoff_h"], r["cone_bot"], r["cone_mid"], r["cone_top"], n["extra_h"], n["cone_bot"], n["cone_mid"], n["cone_top"]))
    print("\nAll 108 firings: extra h (assist on) by plant, hold-0 / short-hold rows only (profiles 0-4, 14-16):\n")
    print("| plant | extra h min / median / max | arrival gate h min / median / max | assist off extra h median |\n|---|---|---|---|")
    for pl in sorted({r["plant"] for r in a}):
        rs = [r for r in a if r["plant"] == pl and int(r["prof"]) in (0, 1, 2, 3, 4, 14, 15, 16)]
        print("| %s | %.3f / %.3f / %.3f | %.3f / %.3f / %.3f | %.3f |" % (pl, min(r["extra_h"] for r in rs), med([r["extra_h"] for r in rs]), max(r["extra_h"] for r in rs), min(r["arrwait_h"] for r in rs), med([r["arrwait_h"] for r in rs]), max(r["arrwait_h"] for r in rs), med([nrb[(r["plant"], r["prof"])]["extra_h"] for r in rs])))

    def seg(pl, pr):
        print("\n%s, %s (planned rate C/h, target C, hold s):\n" % (pl, [r for r in a if r["plant"] == pl and r["prof"] == pr][0]["pname"]))
        print("| seg | rate | target | hold s | plan start s | actual start s | plan ramp s | actual ramp s | actual dwell s | stretch s | arrival wait s | ramp-lock s | gate s |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|")
        for r in s:
            if r["plant"] == pl and r["prof"] == pr:
                print("| %d | %g | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f |" % (r["seg"], r["rate"], r["target"], r["plan_hold_s"], r["plan_start_s"], r["act_start_s"], r["plan_ramp_s"], r["act_ramp_s"], r["act_dwell_s"], r["d_stretch_s"], r["d_arrwait_s"], r["lock_s"], r["gate_s"]))
    for pl, pr in (("R_0_22000", 1), ("R_0_22000", 3), ("R_0_22000", 17), ("R_1_33000", 1), ("R_2_33000", 0)): seg(pl, pr)
    print("\nLow-temperature holds (target under 700 C) whose dwell ran over the planned hold by more than 60 s: %d of %d such segments in 108 firings; in all of them the cause is arrival wait (stretch 0) except DRY6 (ramp lock and stretch)." % (
        sum(1 for r in s if r["target"] < 700 and r["plan_hold_s"] > 0 and r["act_dwell_s"] - r["plan_hold_s"] > 60), sum(1 for r in s if r["target"] < 700 and r["plan_hold_s"] > 0)))


if __name__ == "__main__":
    q1_report(); q2_report(); q3_report()
