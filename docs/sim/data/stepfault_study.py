#!/usr/bin/env python3
"""STEPFAULT_STUDY runner and offline detectors (docs/sim/STEPFAULT_STUDY.md). Measure only.

Fires sim_realexec (real executor + CT feed + Pico guards) with RX_TRACE, then evaluates candidate detectors on the 10 s trace.
  python stepfault_study.py --exe <sim_realexec.exe> --plants <dir> --out <csv> --suite q1|q1nm|q1b|nofault|weak|weakfault|q2 [--jobs N]
One CSV line per firing; traces are scratch and deleted after parsing.
"""
import argparse, csv, os, re, subprocess, sys, tempfile, itertools
import numpy as np
from concurrent.futures import ThreadPoolExecutor

PROFS = {5: "BRTF6", 6: "BRTS6", 7: "C6PLST", 8: "C10COOL", 11: "C10COOL60", 12: "C10COOL150", 13: "C10RPL", 15: "h10c6", 16: "h10c10"}
MATRIX_PROFS = [11, 12, 13, 15, 16, 6, 7, 8]
PLANTS = [f"R_{v}_{c}" for v in (0, 1, 2) for c in (22000, 33000)]
G8_DELTAS = (50, 75, 100, 150)


def run_len_first(ok, t, need_s, dt=10.0):
    """first time t at which `ok` has held for need_s consecutive seconds, else -1"""
    run = 0.0
    for i in range(len(t)):
        run = run + dt if ok[i] else 0.0
        if run >= need_s:
            return float(t[i])
    return -1.0


def longest_run(ok, dt=10.0):
    best = run = 0.0
    for v in ok:
        run = run + dt if v else 0.0
        best = max(best, run)
    return best


def detectors(tr, cut_s):
    """cut_s: end of the hold (RESULT hours); the free cool after it (C10RPL spreads > 100 C) is not part of the firing's heat work and is not judged"""
    keep = tr["t"] <= cut_s
    tr = {k: v[keep] for k, v in tr.items()}
    t = tr["t"]
    m = np.vstack([tr["m0"], tr["m1"], tr["m2"]]); d = np.vstack([tr["d0"], tr["d1"], tr["d2"]])
    rt = np.vstack([tr["rt0"], tr["rt1"], tr["rt2"]])
    out = {}
    # JUMP: a reading change larger than 25 C between two 10 s samples (the kiln cannot move 2.5 C/s; noise 0.3 C)
    jz = []
    j = np.abs(np.diff(m, axis=1)) > 25.0
    for z in range(3):
        k = np.nonzero(j[z])[0]
        jz.append(float(t[k[0] + 1]) if len(k) else -1.0)
    out["jump"] = min([x for x in jz if x >= 0], default=-1.0)
    wd = []
    for z in range(3):
        peers = [p for p in range(3) if p != z]
        wd.append(np.maximum(np.abs(m[z] - m[peers[0]]), np.abs(m[z] - m[peers[1]])))
    # G8: production cross-zone guard (thermal_guard.c:1227): worst |reading - peer| above delta for 600 s consecutive
    for dl in G8_DELTAS:
        f = [run_len_first(wd[z] > dl, t, 600.0) for z in range(3)]
        f = [x for x in f if x >= 0]
        out[f"g8_{dl}"] = min(f, default=-1.0)
        out[f"g8_{dl}_longest_s"] = max(longest_run(wd[z] > dl) for z in range(3))
    out["max_spread_c"] = float(max(w.max() for w in wd))
    # RAIL: CT duty at least 0.97 for 1800 s consecutive in a zone not riding through; RAILLOW adds: reading 40 C or more under the mean of the others the whole time
    for name, low in (("rail", False), ("raillow", True)):
        f = []
        for z in range(3):
            peers = [p for p in range(3) if p != z]
            ok = (d[z] >= 0.97) & (rt[z] < 1)
            if low: ok = ok & (m[z] <= 0.5 * (m[peers[0]] + m[peers[1]]) - 40.0)
            f.append(run_len_first(ok, t, 1800.0))
        f = [x for x in f if x >= 0]
        out[name] = min(f, default=-1.0)
    rtf = [float(t[np.nonzero(rt[z])[0][0]]) if rt[z].any() else -1.0 for z in range(3)]
    out["rt_first"] = min([x for x in rtf if x >= 0], default=-1.0)
    return out


def load_trace(path):
    with open(path) as f:
        hdr = f.readline().strip().split(",")
    a = np.loadtxt(path, delimiter=",", skiprows=1, ndmin=2)
    return {h: a[:, i] for i, h in enumerate(hdr)}


RES = re.compile(r"RESULT .*? hours (\S+) cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+) trips (\d+)")
ROW = re.compile(r"ROW .*?end of run (\d+) s = (\S+) h \(end of hold (\S+) h\) \| finished (\d) faulted (\d)")
DIAG = re.compile(r"ramp lock (\S+) h; stretch (\S+) h; arrival wait (\d+) s; weak-zone release mask (\S+); heating-end request at (\S+) h")
TRIP = re.compile(r"TRIP \S.*? t=(\d+) s .*? zone (-?\d+) guard (\d+) \(([^)]*)\)")
INJ = re.compile(r"FAULT injected at (\d+) s")
LAG = re.compile(r"max lag behind target bot/mid/top (\S+) (\S+) (\S+) C")


def run_one(exe, plant_file, prof, env_extra, trace_dir):
    env = dict(os.environ)
    env.update({"RX_MAX_RAMP": "1000", "RX_QUIET": "1"})
    if plant_file:
        env.update({"RX_FILE": plant_file, "RX_PROF": str(prof)})
    env.update({k: str(v) for k, v in env_extra.items()})
    tp = os.path.join(trace_dir, "tr_%d_%d.csv" % (os.getpid(), abs(hash((plant_file, prof, tuple(sorted(env_extra.items()))))) % 10**10))
    env["RX_TRACE"] = tp
    txt = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=1800).stdout
    r = {"ok": 0}
    mres, mrow = RES.search(txt), ROW.search(txt)
    if "START REFUSED" in txt:
        r["end"] = "refused"; return r
    if not mres or not mrow:
        r["end"] = "noresult"; return r
    r["ok"] = 1
    g = mres.groups()
    r.update(end=("done" if mrow.group(4) == "1" else ("fault" if mrow.group(5) == "1" else "capped")), end_s=int(mrow.group(1)), hours=float(g[0]),
             cone_bot=float(g[1]), cone_mid=float(g[2]), cone_top=float(g[3]), peak_bot=float(g[4]), peak_mid=float(g[5]), peak_top=float(g[6]), trips=int(g[7]))
    md = DIAG.search(txt)
    if md: r.update(lock_h=float(md.group(1)), stretch_h=float(md.group(2)), arrwait_s=int(md.group(3)))
    mi = INJ.search(txt)
    r["inj_s"] = int(mi.group(1)) if mi else -1
    trips = [(int(a), int(b), int(c)) for a, b, c, _ in TRIP.findall(txt)]
    r["first_trip"] = ("t=%d zone %d g%d" % trips[0]) if trips else ""
    r["first_trip_s"] = trips[0][0] if trips else -1
    if os.path.exists(tp):
        r.update(detectors(load_trace(tp), r["hours"] * 3600.0 + 10.0))
        os.remove(tp)
    return r


def build_jobs(suite, plants_dir):
    jobs = []
    pf = lambda p: os.path.join(plants_dir, p + ".txt")
    if suite in ("q1", "q1nm", "q1b"):
        nm = suite == "q1nm"
        for pl, pr, z, st in itertools.product(PLANTS, MATRIX_PROFS, (0, 1, 2), (-60, -75, 60, 75) if suite == "q1b" else (-50, -100, -200, 50, 100)):
            env = {"RX_FAULT": "tcstep", "RX_FAULT_AT": 600, "RX_FAULT_ZONE": z, "RX_STEP_C": st}
            if nm: env["RX_NOMODEL"] = 7
            jobs.append((pl, pr, pf(pl), env, dict(suite=suite, model="none" if nm else "stored", zone=z, step=st)))
    elif suite == "nofault":
        for pl, pr in itertools.product(PLANTS, MATRIX_PROFS):
            jobs.append((pl, pr, pf(pl), {}, dict(suite=suite, model="stored", zone=-1, step=0)))
    elif suite == "weak":
        for pl, pr, wf in itertools.product(["R_2_22000", "R_2_33000"], MATRIX_PROFS, (0.95, 0.9, 0.85, 0.75)):
            jobs.append((pl, pr, pf(pl), {"RX_WEAK_FRAC": wf, "RX_WEAK_ZONE": 2}, dict(suite=suite, model="stored", zone=-1, step=0, weak="top x%.2f" % wf)))
    elif suite == "weakfault":
        for pl, pr, st in itertools.product(["R_2_22000", "R_2_33000"], MATRIX_PROFS, (-50, -100, -200)):
            jobs.append((pl, pr, pf(pl), {"RX_WEAK_FRAC": 0.95, "RX_WEAK_ZONE": 2, "RX_FAULT": "tcstep", "RX_FAULT_AT": 600, "RX_FAULT_ZONE": 2, "RX_STEP_C": st}, dict(suite=suite, model="stored", zone=2, step=st, weak="top x0.95")))
    elif suite == "q2":
        for pl, pr, mk, kind in itertools.product(PLANTS, MATRIX_PROFS, (0, 1, 2, 4, 7), ("model", "loss")):
            if mk == 0 and kind == "loss": continue
            env = {}
            if mk: env["RX_NOMODEL" if kind == "model" else "RX_NOLOSS"] = mk
            jobs.append((pl, pr, pf(pl), env, dict(suite=suite, model=("%s-missing" % kind) if mk else "all stored", zone=-1, step=0, mask=mk)))
    else:
        raise SystemExit("unknown suite " + suite)
    return jobs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True); ap.add_argument("--plants", required=True); ap.add_argument("--out", required=True)
    ap.add_argument("--suite", required=True); ap.add_argument("--jobs", type=int, default=12)
    a = ap.parse_args()
    jobs = build_jobs(a.suite, a.plants)
    td = tempfile.mkdtemp(prefix="sfs_")

    def work(j):
        pl, pr, pfile, env, meta = j
        try:
            r = run_one(a.exe, pfile, pr, env, td)
        except Exception as e:  # noqa
            r = {"ok": 0, "end": "error %s" % e}
        row = {"plant": pl, "prof": pr, "pname": PROFS.get(pr, str(pr))}
        row.update(meta); row.update(r)
        return row

    rows = []
    with ThreadPoolExecutor(max_workers=a.jobs) as ex:
        for i, row in enumerate(ex.map(work, jobs)):
            rows.append(row)
            if i % 100 == 0: print("%d/%d" % (i, len(jobs)), file=sys.stderr)
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(a.out, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys, lineterminator="\n"); w.writeheader()
        for r in rows: w.writerow(r)
    try: os.rmdir(td)
    except OSError: pass


if __name__ == "__main__":
    main()
