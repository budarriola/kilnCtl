#!/usr/bin/env python
"""G1AT study driver (docs/sim/G1SLOW_STUDY.md section 13). Runs sim_realexec rows in parallel and parses the G1AT / TRIP / FAULTEND lines.
usage: g1at_run.py <sim_realexec.exe> <plant_dir> <out.csv> <mode: healthy|faults>   (env G1AT_JOBS = parallel jobs, default 8)
The plant files A_<variant>_<ctot>.txt (bootstrap gains, profiles 0 = 300 C/h to 910 C + 90 min, 1 = with a 600 C checkpoint) are written by g1at_plants.py."""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor

EXE, PD, OUT, MODE = sys.argv[1:5]
JOBS = int(os.environ.get("G1AT_JOBS", "8"))
TOPR = {"0.85": None, "0.70": "0.819"}          # Top element / Mid element; stock owner_real is 0.855, so 0.85 = no change, 0.70 = x0.819 of the stock Top
PHASE = lambda sp: "ramp<600" if sp < 600 else ("climb" if sp < 905 else "settle")

def run(job):
    env = dict(os.environ, RX_MAX_RAMP="300", RX_NOMODEL="7", RX_QUIET="1", G1AT_LOG="1", RX_MAX_H="14")
    env["RX_FILE"] = os.path.join(PD, "A_%d_%d.txt" % (job["v"], job["ct"]))
    if job.get("kp"):  # gain grid: a plant file with this proportional gain and integral time on every zone (bootstrap gains adapt, so the grid brackets them)
        fn = os.path.join(PD, "grid", "A_%d_%d_kp%s_ti%s.txt" % (job["v"], job["ct"], job["kp"], job["ti"]))
        if not os.path.exists(fn):
            os.makedirs(os.path.dirname(fn), exist_ok=True)
            L = open(env["RX_FILE"]).read().splitlines()
            L = [re.sub(r" ki [-0-9.e+]+", " ki %.9g" % (float(job["kp"]) / float(job["ti"])), re.sub(r" kp [-0-9.e+]+", " kp %s" % job["kp"], l)) if l.startswith("RXZ") else l for l in L]
            open(fn, "w").write("\n".join(L) + "\n")
        env["RX_FILE"] = fn
    env["RX_PROF"] = str(job["prof"])
    if job["top"] and TOPR[job["top"]]: env["RX_WEAK_FRAC"] = TOPR[job["top"]]; env["RX_WEAK_ZONE"] = "2"
    if job["relief"] == "off": env["G1AT_NORELIEF"] = "1"
    if job.get("fault"):
        env["RX_FAULT"] = job["fault"]; env["RX_FAULT_ZONE"] = str(job["zone"])
        env["RX_FAULT_AT"] = str(job["at"])
        if job["fault"] == "slide": env["RX_SLIDE_CPM"] = str(job["rate"])
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=900)
    return job, p.stdout + p.stderr

def parse(job, txt):
    r = dict(job)
    row = re.search(r"^ROW .*end of run (\d+) s .*finished (\d) faulted (\d)", txt, re.M)
    r["end_s"] = row.group(1) if row else ""
    r["end"] = ("done" if row and row.group(2) == "1" else "fault" if row and row.group(3) == "1" else "capped") if row else "?"
    res = re.search(r"peakS (\d+) (\d+) (\d+)", txt)
    r["peakS"] = "/".join(res.groups()) if res else ""
    inj = re.search(r"^FAULT injected at (\d+) s", txt, re.M)
    r["inject_s"] = inj.group(1) if inj else ""
    rf = re.search(r"^TRIP .*? t=(\d+) s .*?zone (\d) guard (\d+) .*?RUN-FAULT: (.*)$", txt, re.M)
    pico = re.search(r"^TRIP .*? t=(\d+) s .*?guard (1\d\d) ", txt, re.M)
    first = (rf.group(1), rf.group(2), rf.group(3), rf.group(4)) if rf else None
    r["trip_s"] = first[0] if first else ""
    r["trip_guard"] = ("G" + first[2]) if first else ""
    r["trip_zone"] = first[1] if first else ""
    r["trip_text"] = first[3].replace(",", ";")[:80] if first else ""
    if not first and pico: r["trip_s"], r["trip_guard"] = pico.group(1), "P" + pico.group(2)
    r["pico"] = ("P" + pico.group(2) + "@" + pico.group(1)) if pico else ""
    trips = [first] if first else []
    r["n_trips"] = len(trips)
    ws = re.findall(r"G1AT W t=(\d+) z=(\d) rd=([-\d.]+) sp=([-\d.]+) delta=([-\d.]+) exp=([-\d.]+) margin=([-\d.]+) g1r=(\d) ctr=(\d) would=(\d) saved=(\d) ctsec=[-\d.]+ dutysec=[-\d.]+ el=[-\d.]+ rail=(\d)", txt)
    r["n_windows"] = len(ws)
    r["n_saved_by_ct"] = sum(1 for w in ws if w[10] == "1")
    r["n_rule_d"] = sum(1 for w in ws if w[7] == "1")
    r["n_would_trip"] = sum(1 for w in ws if w[9] == "1")
    # windows judged by guard 1 (average duty at the rail): the margin is delta - expected rise; negative = short of the bar (rule d / the CT relief decide, else a trip)
    rail = [w for w in ws if w[11] == "1"]
    r["n_rail_windows"] = len(rail)
    r["n_rail_short"] = sum(1 for w in rail if float(w[6]) < 0)
    r["n_rail_short_ruled"] = sum(1 for w in rail if float(w[6]) < 0 and w[7] == "1")
    for ph in ("ramp<600", "climb", "settle"):
        m = [(float(w[6]), int(w[0]), w[1], float(w[2])) for w in rail if PHASE(float(w[3])) == ph]
        r["minmargin_rail_" + ph] = ("%.1f@%ss z%s %.0fC" % (min(m)[0], min(m)[1], min(m)[2], min(m)[3])) if m else ""
    # reading >= 600 C (the relief's own gate) at the rail
    hi = [(float(w[6]), int(w[0]), w[1], float(w[2])) for w in rail if float(w[2]) >= 600.0]
    r["minmargin_rail_ge600"] = ("%.1f@%ss z%s %.0fC" % (min(hi)[0], min(hi)[1], min(hi)[2], min(hi)[3])) if hi else ""
    return r

def jobs_healthy():
    for v, ct, prof, top, relief in itertools.product((0, 1, 2), (22000, 33000), (0, 1), ("0.85", "0.70"), ("on", "off")):
        yield dict(v=v, ct=ct, prof=prof, top=top, relief=relief)

# fault rows: plants v0 (nominal, control) and v2 (slow), 22000 and v2 33000; profile 1; Top 0.85; injection when the TRUE node of the zone reaches AT
FAULTS = [("dead", None), ("k4", None), ("weld", None), ("pulled", None), ("slide", 0.3), ("slide", 1.0), ("frozen", None), ("nstuck", None)]
def jobs_faults():
    for (v, ct), f, zone, at, relief in itertools.product(((0, 22000), (2, 22000), (2, 33000)), FAULTS, (0, 1, 2), (300, 700, 880), ("on", "off")):
        yield dict(v=v, ct=ct, prof=1, top="0.85", relief=relief, fault=f[0], rate=f[1], zone=zone, at=at)

def jobs_grid():
    for v, ct, kp, ti, relief in itertools.product((0, 2), (22000, 33000), ("0.01", "0.02", "0.028", "0.04", "0.06"), ("1800", "3600", "7200"), ("on", "off")):
        yield dict(v=v, ct=ct, prof=1, top="0.70", relief=relief, kp=kp, ti=ti)

if __name__ == "__main__":
    jobs = list(jobs_healthy() if MODE == "healthy" else jobs_faults() if MODE == "faults" else jobs_grid())
    rows = []
    with ThreadPoolExecutor(JOBS) as ex:
        for i, (job, txt) in enumerate(ex.map(run, jobs)):
            rows.append(parse(job, txt))
            if i % 20 == 0: print(i, "/", len(jobs), flush=True)
    keys = list(rows[0].keys())
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(OUT, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
    print("wrote", OUT, len(rows))
