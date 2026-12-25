#!/usr/bin/env python3
"""G3NOISE harness library (docs/sim/G3NOISE_STUDY.md): runs sim_realexec rows with a reading-noise level and seed and parses the first trip.
The exe is the scratch build (thermal_guard.c patched with docs/sim/data/g3noise/g3noise_scratch.patch.txt, G3N_MODE selects the remedy, 0 = production)."""
import os, re, subprocess, tempfile, shutil
REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
OZ = os.path.join(REPO, "docs", "sim", "data", "onezone")
OK = os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "rows_r6")
PN = {0: "c04h0", 14: "c04h10", 1: "c6h0", 15: "c6h10", 2: "c10h0", 16: "c10h10"}
SEED0 = 0x1234567
def seed(k): return SEED0 + 1000003 * k          # k = 0 is the harness default seed (the one the onezone1a sweep used)
J7 = {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_BIAS": "0.4"}   # the onezone1a noise sweep's sensor setup (guard 3 does not read it)
def job_env(job, noise, k, mode):
    env = dict(os.environ, RX_QUIET="1", RX_NOISE_C=str(noise), RX_SEED=str(seed(k)), G3N_MODE=str(mode))
    for x in ("RX_ONEZONE", "RX_NOCT", "G3N_DBG"): env.pop(x, None)
    g = job["grp"]
    if g in ("fail", "onez"):
        env.update(RX_ONEZONE="1", RX_FILE=os.path.join(OZ, "reh_v%d_c%d.txt" % (job["v"], job["c"])), RX_PROF=str(job["prof"]), RX_PWR_X=str(job["pwr"]), **J7)
    elif g == "three":
        env.update(RX_FILE=os.path.join(OZ, "reh3_v%d_c%d.txt" % (job["v"], job["c"])), RX_PROF=str(job["prof"]), RX_PWR_X=str(job.get("pwr", 1.0)))
    elif g == "owner":
        env.update(KILN_OWNERKILN_BRACKET="nom", RX_VARIANT="3", RX_MAX_H="48", RX_KILN_MAX="1355", RX_FILE=os.path.join(OK, "rxfile_fire_nom_ctoff.txt"), RX_PROF="15")
    if not job.get("ct", 0): env["RX_NOCT"] = "1"
    env.update(job.get("env", {}))
    return env
def parse(t):
    r = {}
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r["end_s"] = m.group(1) if m else ""; r["fin"] = m.group(3) if m else "?"; r["flt"] = m.group(4) if m else "?"
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*?(?:\[true sensor node ([\d. -]+) C\])?$", t, re.M)
    if tr:
        r["trip_s"] = tr.group(1); r["trip_zone"] = tr.group(3); r["trip_guard"] = tr.group(4)
        nodes = re.findall(r"true sensor node ([-\d.]+) ([-\d.]+) ([-\d.]+)", tr.group(0))
        r["trip_C"] = nodes[0][int(tr.group(3))] if nodes else ""
    else: r["trip_s"] = r["trip_zone"] = r["trip_guard"] = r["trip_C"] = ""
    m = re.search(r"FAULT injected at (\d+) s \([\d.]+ h\): .*? zone (\d+) at true (-?\d+) C", t)
    r["inj_s"], r["inj_C"] = (m.group(1), m.group(3)) if m else ("", "")
    r["g3_false"] = "1" if "possible welded relay" in t and r["trip_guard"] == "guard 3" else "0"
    return r
def run(exe, job, noise, k, mode, extra=None):
    env = job_env(job, noise, k, mode)
    if extra: env.update(extra)
    cwd = tempfile.mkdtemp(prefix="g3n_")
    try: p = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    r = parse(t); r["text"] = t
    return r
