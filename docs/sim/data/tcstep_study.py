#!/usr/bin/env python3
"""TCSTEP measurement runner (docs/sim/STEPFAULT_STUDY.md, result section). Fires sim_realexec (the real executor, which now carries tcstep_tick) and reads its
"TCSTEP zone ... notice at ... s after the injection" lines. One CSV line per firing.
  python tcstep_study.py --exe <sim_realexec.exe> --plants <rtclosed_plants dir> --out <csv> --suite steps|nofault|weak|spike|lid|alllid|hold [--jobs N]
"""
import argparse, csv, itertools, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

PLANTS = [f"R_{v}_{c}" for v in (0, 1, 2) for c in (22000, 33000)]
PROFS = [11, 12, 13, 15, 16, 6, 7, 8]
SPIKE_PROFS = [15, 6, 8]
TS = re.compile(r"TCSTEP zone (\d+) notice at (\d+) s \(([\d.]+) h\), size (-?\d+) C, (-?\d+) s after the injection")
ROW = re.compile(r"end of run (\d+) s = ([\d.]+) h \(end of hold ([\d.]+) h\) \| finished (\d) faulted (\d)")
RT = re.compile(r"ride-through seen (\d)(\d)(\d)")
INJ = re.compile(r"FAULT injected at (\d+) s")
PEAK = {}


def run_one(exe, plant_file, prof, env_extra):
    env = dict(os.environ)
    env.update({"RX_MAX_RAMP": "1000", "RX_QUIET": "1", "RX_FILE": plant_file, "RX_PROF": str(prof)})
    env.update({k: str(v) for k, v in env_extra.items()})
    txt = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=1800).stdout
    r = {"ok": 0}
    m = ROW.search(txt)
    if "START REFUSED" in txt or not m:
        r["end"] = "refused"; return r
    r["ok"] = 1
    r["end"] = "done" if m.group(4) == "1" else ("fault" if m.group(5) == "1" else "capped")
    r["hours"] = float(m.group(3))
    mi = INJ.search(txt)
    r["inj_s"] = int(mi.group(1)) if mi else -1
    mr = RT.search(txt)
    r["rt"] = "".join(mr.groups()) if mr else ""
    ts = TS.findall(txt)
    r["notices"] = ";".join("z%s@%ss=%s" % (z, lag, size) for z, t, h, size, lag in ts)
    r["n_notices"] = len(ts)
    r["first_lag_s"] = int(ts[0][4]) if ts else -1
    r["first_zone"] = int(ts[0][0]) if ts else -1
    r["first_size"] = int(ts[0][3]) if ts else 0
    return r


def build_jobs(suite):
    jobs = []
    if suite == "steps":
        for pl, pr, z, st in itertools.product(PLANTS, PROFS, (0, 1, 2), (50, -50, 60, -60, 75, -75, 100, -100, -200)):
            jobs.append((pl, pr, {"RX_FAULT": "tcstep", "RX_FAULT_AT": 600, "RX_FAULT_ZONE": z, "RX_STEP_C": st}, dict(suite=suite, zone=z, step=st, case="step")))
    elif suite == "nofault":
        for pl, pr in itertools.product(PLANTS, PROFS):
            jobs.append((pl, pr, {}, dict(suite=suite, zone=-1, step=0, case="nofault")))
    elif suite == "weak":
        for pl, pr, wf in itertools.product(["R_2_22000", "R_2_33000"], PROFS, (0.95, 0.9, 0.85, 0.75)):
            jobs.append((pl, pr, {"RX_WEAK_FRAC": wf, "RX_WEAK_ZONE": 2}, dict(suite=suite, zone=-1, step=0, case="weak top x%.2f" % wf)))
    elif suite == "spike":
        for pl, pr, z, st, dur in itertools.product(PLANTS, SPIKE_PROFS, (0, 1, 2), (80, -80), (2, 30, 50)):
            jobs.append((pl, pr, {"RX_FAULT": "tcstep", "RX_FAULT_AT": 600, "RX_FAULT_ZONE": z, "RX_STEP_C": st, "RX_STEP_DUR": dur}, dict(suite=suite, zone=z, step=st, case="spike %d s" % dur)))
    elif suite == "lid":
        for pl, pr, z in itertools.product(PLANTS, SPIKE_PROFS, (0, 1, 2)):
            jobs.append((pl, pr, {"RX_FAULT": "tcstep", "RX_FAULT_AT": 600, "RX_FAULT_ZONE": z, "RX_STEP_C": -80, "RX_STEP_FALL_S": 20, "RX_STEP_REC_S": 300}, dict(suite=suite, zone=z, step=-80, case="lid -80 C in 20 s, back in 5 min")))
    elif suite == "alllid":
        # M2: a lid or door left open: EVERY zone falls 40 C in 10 s and stays (RX_STEP_ALL=1); also the same fall at -30 C and +40 C (a door closing on a hot kiln is not modelled)
        for pl, pr, st in itertools.product(PLANTS, SPIKE_PROFS, (-40, -30)):
            jobs.append((pl, pr, {"RX_FAULT": "tcstep", "RX_FAULT_AT": 600, "RX_FAULT_ZONE": 0, "RX_STEP_C": st, "RX_STEP_FALL_S": 10, "RX_STEP_ALL": 1}, dict(suite=suite, zone=-1, step=st, case="all zones fall %d C in 10 s and stay" % -st)))
    elif suite == "hold":
        # a -60 / +60 step 8 C under each profile's own peak (the start of the peak hold); the peak is the no-fault run's peakS of the zone
        for pl, pr, z, st in itertools.product(PLANTS, SPIKE_PROFS, (0, 1, 2), (-60, 60, -40)):
            jobs.append((pl, pr, {"RX_FAULT": "tcstep", "RX_FAULT_ZONE": z, "RX_STEP_C": st, "RX_FAULT_AT": "PEAK"}, dict(suite=suite, zone=z, step=st, case="step in the peak hold")))
    else:
        raise SystemExit("unknown suite " + suite)
    return jobs


def peak_of(exe, pl, pr, plants):
    key = (pl, pr)
    if key not in PEAK:
        env = dict(os.environ); env.update({"RX_MAX_RAMP": "1000", "RX_QUIET": "1", "RX_FILE": os.path.join(plants, pl + ".txt"), "RX_PROF": str(pr)})
        txt = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=1800).stdout
        m = re.search(r"peakS (\d+) (\d+) (\d+)", txt)
        PEAK[key] = min(int(x) for x in m.groups()) - 8
    return PEAK[key]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True); ap.add_argument("--plants", required=True); ap.add_argument("--out", required=True)
    ap.add_argument("--suite", required=True); ap.add_argument("--jobs", type=int, default=12)
    a = ap.parse_args()
    jobs = build_jobs(a.suite)
    if a.suite == "hold":
        for pl, pr in set((j[0], j[1]) for j in jobs): peak_of(a.exe, pl, pr, a.plants)

    def work(j):
        pl, pr, env, meta = j
        env = dict(env)
        if env.get("RX_FAULT_AT") == "PEAK": env["RX_FAULT_AT"] = PEAK[(pl, pr)]
        try:
            r = run_one(a.exe, os.path.join(a.plants, pl + ".txt"), pr, env)
        except Exception as e:  # noqa
            r = {"ok": 0, "end": "error %s" % e}
        row = {"plant": pl, "prof": pr}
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
        w = csv.DictWriter(f, fieldnames=keys); w.writeheader(); w.writerows(rows)


if __name__ == "__main__":
    main()
