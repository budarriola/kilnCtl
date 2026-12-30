#!/usr/bin/env python3
"""stuckhold study runner: fires rows on sim_realexec in parallel, writes one trace2 csv and one text log per row, and a summary csv.
Usage: stuckhold_run.py <exe> <outdir> <set> [jobs] [KEY=VAL ...]   (extra RX_* assignments are added to every row, e.g. RX_NOISE_C=1.0 RX_SUPPLY_AMP=0.03)
sets: stuck (must-fire), stuckdelay, weakhold, stuckclean, weakother, matrix (48 rows), grid (9 cells), weak (weak-zone rows), drop (momentary drop rows), health (matrix+grid+weak+drop)
Row name = <set>__<plant>__<profile>__<variant...>; every row writes <name>.csv (RX_TRACE2) and <name>.log."""
import os, re, subprocess, sys, csv
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
PLANTS = os.path.join(HERE, "stuckhold_plants")
PNAME = {0: "nominal", 1: "fast", 2: "slow"}

def plant_file(v, ct):
    return os.path.join(PLANTS, "R_%d_%d.txt" % (v, ct))

def rows(which):
    out = []  # (name, env dict)
    base = {"RX_MAX_RAMP": "1000", "RX_QUIET": "1"}
    if which == "stuck":
        for v in (0, 2):
            for prof in (24, 25, 26, 27):
                for z in (0, 1, 2):
                    for below in (3, 10, 20):
                        e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_FAULT="nstuck", RX_FAULT_ZONE=str(z), RX_FAULT_HOLD="1", RX_STUCK_BELOW_C=str(below), RX_MAX_H="60")
                        out.append(("stuck__v%d__p%d__z%d__b%d" % (v, prof, z, below), e))
    if which == "stuckclean":  # the same holds with no fault: reference rows for the detectors
        for v in (0, 2):
            for prof in (24, 25, 26, 27):
                e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_MAX_H="60")
                out.append(("clean__v%d__p%d" % (v, prof), e))
    if which == "stuckdelay":  # stuck reading injected 30 min into a settled hold (no hold-start transient in the reference window)
        for v in (0, 2):
            for prof in (26, 27):
                for z in (0, 1, 2):
                    for below in (3, 10, 20):
                        e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_FAULT="nstuck", RX_FAULT_ZONE=str(z), RX_FAULT_HOLD="1", RX_FAULT_DELAY_S="1800", RX_STUCK_BELOW_C=str(below), RX_MAX_H="60")
                        out.append(("stuckdelay__v%d__p%d__z%d__b%d" % (v, prof, z, below), e))
    if which == "weakhold":  # an element turning weak at the start of the hold / 30 min into it (healthy history, same timing as the stuck rows)
        for v in (0, 2):
            for prof in (24, 25, 26, 27):
                for z in (0, 1, 2):
                    for fr in ("0.5", "0.6", "0.75"):
                        for dl in (0, 1800):
                            e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_FAULT="weak", RX_FAULT_FRAC=fr, RX_FAULT_ZONE=str(z), RX_FAULT_HOLD="1", RX_FAULT_DELAY_S=str(dl), RX_MAX_H="60")
                            out.append(("weakhold__v%d__p%d__z%d__f%s__d%d" % (v, prof, z, fr, dl), e))
    if which in ("matrix", "health"):
        for v in (0, 1, 2):
            for ct in (22000, 33000):
                for prof in (11, 12, 13, 18, 19, 20, 21, 22):
                    e = dict(base, RX_FILE=plant_file(v, ct), RX_PROF=str(prof), RX_MAX_H="60")
                    out.append(("matrix__v%d_%d__p%d" % (v, ct, prof), e))
    if which in ("grid", "health"):
        for kp in ("0.02", "0.025", "0.03"):
            for ti in ("600", "900", "1200"):
                e = dict(base, RX_ROW="brtf6slow", RX_KP=kp, RX_TI_S=ti)
                out.append(("grid__kp%s_ti%s" % (kp, ti), e))
    if which in ("weak", "health"):
        for v in (0, 1, 2):
            for ct in (22000, 33000):
                for prof in (15, 16, 24, 25, 26, 27):
                    for fr in ("0.5", "0.6", "0.75"):
                        e = dict(base, RX_FILE=plant_file(v, ct), RX_PROF=str(prof), RX_WEAK_FRAC=fr, RX_WEAK_ZONE="2", RX_MAX_H="60")
                        out.append(("weak__v%d_%d__p%d__f%s" % (v, ct, prof, fr), e))
    if which in ("weakother",):  # weak element on the bottom and middle zone, slow and nominal plants
        for v in (0, 2):
            for prof in (24, 25, 26, 27):
                for z in (0, 1):
                    for fr in ("0.5", "0.6", "0.75"):
                        e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_WEAK_FRAC=fr, RX_WEAK_ZONE=str(z), RX_MAX_H="60")
                        out.append(("weakother__v%d__p%d__z%d__f%s" % (v, prof, z, fr), e))
    if which in ("drop", "health"):
        for v in (0, 2):
            for prof in (24, 25):
                for z in (0, 2):
                    for dur in (5, 15, 30, 120):
                        e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_FAULT="open", RX_FAULT_ZONE=str(z), RX_FAULT_HOLD="1", RX_FAULT_DUR=str(dur), RX_MAX_H="60")
                        out.append(("drop__v%d__p%d__z%d__open%d" % (v, prof, z, dur), e))
                    for dur in (15, 60):
                        for stepc in (-200, -60):
                            e = dict(base, RX_FILE=plant_file(v, 22000), RX_PROF=str(prof), RX_FAULT="tcstep", RX_FAULT_ZONE=str(z), RX_FAULT_HOLD="1", RX_STEP_C=str(stepc), RX_STEP_DUR=str(dur), RX_MAX_H="60")
                            out.append(("drop__v%d__p%d__z%d__step%d_%d" % (v, prof, z, stepc, dur), e))
    return out

def run(exe, outdir, name, env):
    e = dict(os.environ)
    e.update(env)
    e["RX_TRACE2"] = os.path.join(outdir, name + ".csv")
    r = subprocess.run([exe], env=e, capture_output=True, text=True, errors="replace")
    open(os.path.join(outdir, name + ".log"), "w", newline="\n").write(r.stdout)
    return name, r.stdout

def summarize(name, out):
    d = {"name": name}
    m = re.search(r"^ROW .*?end of run (\d+) s .*finished (\d) faulted (\d)", out, re.M)
    d["end_s"], d["finished"], d["faulted"] = (m.group(1), m.group(2), m.group(3)) if m else ("", "", "")
    m = re.search(r"^RESULT .* cone_bot_mid_top ([-+0-9.]+) ([-+0-9.]+) ([-+0-9.]+) peakS (\d+) (\d+) (\d+) trips (\d+)", out, re.M)
    if m:
        d.update(cone0=m.group(1), cone1=m.group(2), cone2=m.group(3), peak0=m.group(4), peak1=m.group(5), peak2=m.group(6), trips=m.group(7))
    m = re.search(r"^FAULT injected at (\d+) s", out, re.M)
    d["inj_s"] = m.group(1) if m else ""
    t = re.search(r"^TRIP \S.*? t=(\d+) s .*?zone (-?\d+) guard (\d+) \(([^)]*)\) RUN-FAULT", out, re.M)
    d["trip"] = ("t=%s z%s g%s %s" % t.groups()) if t else ""
    return d

if __name__ == "__main__":
    exe, outdir, which = sys.argv[1], sys.argv[2], sys.argv[3]
    jobs = int(sys.argv[4]) if len(sys.argv) > 4 else 6
    extra = dict(a.split("=", 1) for a in sys.argv[5:])
    os.makedirs(outdir, exist_ok=True)
    rs = [(n, dict(e, **extra)) for n, e in rows(which)]
    res = []
    with ThreadPoolExecutor(jobs) as ex:
        futs = [ex.submit(run, exe, outdir, n, e) for n, e in rs]
        for f in futs:
            res.append(summarize(*f.result()))
    cols = ["name", "end_s", "finished", "faulted", "inj_s", "cone0", "cone1", "cone2", "peak0", "peak1", "peak2", "trips", "trip"]
    with open(os.path.join(outdir, "summary_%s.csv" % which), "w", newline="\n") as fh:
        w = csv.DictWriter(fh, cols, extrasaction="ignore", lineterminator="\n")
        w.writeheader()
        w.writerows(res)
    print("%d rows" % len(res))
