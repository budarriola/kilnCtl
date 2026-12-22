#!/usr/bin/env python3
"""Tables for the TCSTEP result section of docs/sim/STEPFAULT_STUDY.md from tcstep_<suite>.csv (tcstep_study.py output)."""
import csv, statistics, sys
from collections import defaultdict


def load(s):
    return [r for r in csv.DictReader(open(f"tcstep_{s}.csv"))]


def med(v):
    return "%.0f" % statistics.median(v) if v else "-"


def main():
    nf, wk = load("nofault"), load("weak")
    print("false notices: no-fault %d of %d, weak-Top %d of %d" % (sum(int(r["n_notices"] or 0) > 0 for r in nf), len(nf), sum(int(r["n_notices"] or 0) > 0 for r in wk), len(wk)))
    st = [r for r in load("steps") if r["ok"] == "1"]
    print("step rows usable", len(st), "of", len(load("steps")))
    print("| step C | zone | rows | notice | ride-through entered (own note) | neither | median s after the step | size median |")
    for step in (50, -50, 60, -60, 75, -75, 100, -100, -200):
        for z in (0, 1, 2):
            rs = [r for r in st if int(r["step"]) == step and int(r["zone"]) == z]
            if not rs: continue
            note = [r for r in rs if int(r["n_notices"]) > 0 and int(r["first_zone"]) == z]
            rt = [r for r in rs if r not in note and r["rt"][z:z + 1] == "1"]
            neither = [r for r in rs if r not in note and r not in rt]
            lag = [int(r["first_lag_s"]) for r in note]
            sz = [int(r["first_size"]) for r in note]
            print("| %+d | %s | %d | %d | %d | %d | %s | %s |" % (step, ["bottom", "middle (J7)", "top"][z], len(rs), len(note), len(rt), len(neither), med(lag), med(sz)))
    # a notice on another zone than the stepped one
    other = [r for r in st if int(r["n_notices"]) > 0 and any(not n.startswith("z%s@" % r["zone"]) for n in r["notices"].split(";"))]
    print("rows with a notice on a zone other than the stepped one:", len(other))
    for name in ("spike", "lid", "alllid", "hold"):
        rs = [r for r in load(name) if r["ok"] == "1"]
        print("\n##", name, "rows", len(rs))
        grp = defaultdict(list)
        for r in rs: grp[(r["case"], int(r["step"]))].append(r)
        for k, v in sorted(grp.items()):
            note = [r for r in v if int(r["n_notices"]) > 0]
            print("| %s | %+d | %d | notices %d | median lag %s | other-zone notices %d |" % (k[0], k[1], len(v), len(note), med([int(r["first_lag_s"]) for r in note]),
                  sum(any(not n.startswith("z%s@" % r["zone"]) for n in r["notices"].split(";") if n) for r in v)))
        if name == "hold":
            for r in v if False else []: pass


if __name__ == "__main__":
    main()
