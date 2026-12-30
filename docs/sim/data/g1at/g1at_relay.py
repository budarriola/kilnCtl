#!/usr/bin/env python
"""G1AT study driver, relay phase (docs/sim/G1SLOW_STUDY.md section 13). Runs sim_tube_study KILN_TUBE_PART=ownerreal (the all-zones autotune on the wizard's settings only)
usage: g1at_relay.py <sim_tube_study.exe> <out.csv> <healthy|faults>   (env G1AT_JOBS)"""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, MODE = sys.argv[1:4]
JOBS = int(os.environ.get("G1AT_JOBS", "8"))

def run(job):
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS=str(job["v"]), KILN_G1AT_ATONLY="1", G1AT_LOG="1")
    if job["ct"] != 22000: env["KILN_TUBE_CTOT"] = str(job["ct"])
    if job["top"] != "stock": env["KILN_G1AT_TOPRATIO"] = job["top"]
    if job["relief"] == "off": env["G1AT_NORELIEF"] = "1"
    if job.get("fault"):
        env["KILN_G1AT_RLFAULT"] = "%s:%d:%s" % (job["fault"], job["zone"], job.get("rate") or 0)
        env["KILN_G1AT_RLAT"] = str(job.get("rlat", 900))
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=900)
    return job, p.stdout + p.stderr

def parse(job, txt):
    r = dict(job)
    m = re.search(r'autotune: state (\d+) \((\w+(?: \w+)?)\) flags 0x([0-9A-F]+), ended at (\d+) s \(([\d.]+) h\), T_test (\d+) C, dwell (\d+) s, peak (\d+) C, reason "(.*?)"', txt)
    if m: r.update(state=m.group(2), flags="0x" + m.group(3), end_s=m.group(4), hours=m.group(5), reason=m.group(9).replace(",", ";")[:90])
    ph = re.search(r"phases: (.*?);", txt)
    r["relay_start_s"] = ""
    if ph:
        mm = re.search(r"RELAY@(\d+)s", ph.group(1))
        if mm: r["relay_start_s"] = mm.group(1)
    g = re.search(r"guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)", txt)
    r["mirror_trips"] = g.group(1) if g else ""
    rl = [(float(a) / float(b), int(c), int(z)) for c, z, a, b in re.findall(r"G1AT RL t=(\d+) z=(\d) swing=([-\d.]+) need=([-\d.]+)", txt)]
    r["rl_windows"] = len(rl)
    r["rl_min_swing_ratio"] = "%.2f" % min(rl)[0] if rl else ""
    f = re.search(r'G1AT_RLF kind (\d+) zone (\d) inject_relay_s (\d+) end_tick (\d+) relay_ticks (\d+) state (\d+) flags 0x([0-9A-F]+) peakS (\d+) (\d+) (\d+) reason "(.*?)"', txt)
    if f:
        r.update(inj_relay_s=f.group(3), end_tick=f.group(4), relay_ticks=f.group(5), peak_true=f.group(8) + "/" + f.group(9) + "/" + f.group(10), rl_reason=f.group(11).replace(",", ";")[:110])
        if relay_start := r.get("relay_start_s"):
            r["inject_abs_s"] = str(int(relay_start) + int(f.group(3)))
            r["detect_delay_s"] = str(int(f.group(4)) - int(relay_start) - int(f.group(3)))
    return r

def jobs_healthy():
    for v, ct, top, relief in itertools.product((0, 1, 2), (22000, 33000), ("stock", "0.85", "0.70"), ("on", "off")):
        yield dict(v=v, ct=ct, top=top, relief=relief)
def jobs_faults():
    for v, f, zone, relief in itertools.product((0, 2), (("dead", None), ("k4", None), ("weld", None), ("pulled", None), ("slide", 0.3), ("slide", 1.0), ("stuck", None)), (0, 1, 2), ("on", "off")):
        yield dict(v=v, ct=22000, top="stock", relief=relief, fault=f[0], rate=f[1], zone=zone, rlat=int(os.environ.get("G1AT_RLAT", "900")))

if __name__ == "__main__":
    jobs = list(jobs_healthy() if MODE == "healthy" else jobs_faults())
    rows = []
    with ThreadPoolExecutor(JOBS) as ex:
        for job, txt in ex.map(run, jobs): rows.append(parse(job, txt))
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(OUT, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
    print("wrote", OUT, len(rows))
