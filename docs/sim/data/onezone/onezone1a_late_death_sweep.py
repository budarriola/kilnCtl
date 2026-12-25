#!/usr/bin/env python
"""onezone1a fix round 2: late-death sweep. For every weak one-zone row that finishes short on the built rule (fs_weak_fix_s1.csv, one row per plant/power/profile, the ct=1 copy),
run the baseline (T_trip = the second of the FINSHORT line), then inject a dead element (RX_FAULT=dead) or K4 open (RX_FAULT=k4) at RX_FAULT_T = T_trip - d for d = 15, 30, 35, 40, 60 s,
with and without the current sensor. Output: one CSV row per run.
usage: onezone1a_late_death_sweep.py <sim_realexec exe> <out_dir> <csv> [--workers N] [--noise C] [--cal C] [--env K=V ...] [--ds 5,8,10,...] [--cts 1,0]
Fix round 3: with --env RX_CT_ENV=1 the current reading is the safety processor's 1 s peak envelope (a death shows as a fall only 2 to 4 s later); --env RX_ELEM_A=48 is the 48 A element case.
Without --env the reading is instant (rounds 1 and 2: those numbers were measured that way and are labelled so)."""
import os, re, subprocess, sys, csv, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, CSV = sys.argv[1:4]
def arg(k, d=None): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
WORKERS = int(arg("--workers", "4"))
XENV = dict(a.split("=", 1) for i, a in enumerate(sys.argv) if i and sys.argv[i - 1] == "--env")
DS = [int(x) for x in arg("--ds", "15,30,35,40,60").split(",")]
CTS = [int(x) for x in arg("--cts", "1,0").split(",")]
D = os.path.dirname(os.path.abspath(__file__))
PID = {"c04h0": 0, "c04h10": 14, "c6h0": 1, "c6h10": 15, "c10h0": 2, "c10h10": 16}
os.makedirs(os.path.join(OUT, "raw"), exist_ok=True)
def run(j, extra):
    env = dict(os.environ, RX_ONEZONE="1", RX_FILE=os.path.join(D, "reh_v%d_c%d.txt" % (j["v"], j["c"])), RX_PROF=str(PID[j["prof"]]), RX_QUIET="1", RX_PWR_X=j["pwr"],
               RX_J7SRC="1", RX_J7_SHADOW="1", RX_J7_BIAS="0.4")
    if not j["ct"]: env["RX_NOCT"] = "1"
    if arg("--noise"): env["RX_NOISE_C"] = arg("--noise")
    if arg("--cal"): env["RX_CAL_OFFSET_C"] = arg("--cal")
    env.update(extra)
    cwd = tempfile.mkdtemp(prefix="ldrx_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    return p.stdout + p.stderr
def outcome(t):
    m = re.search(r"^ROW .*?finished (\d) faulted (\d)", t, re.M)
    if not m: return "none"
    return "fault" if m.group(2) == "1" else ("short" if m.group(1) == "1" else "unfinished")
rows = []
src = [r for r in csv.DictReader(open(os.path.join(D, "fs_weak_fix_s1.csv"))) if r["finshort"] == "yes" and r["ct"] == "1"]
base = []
for r in src:
    j = dict(v=int(r["v"]), c=int(r["ctot"]), pwr=r["power"], prof=r["prof"], ct=1)
    base.append(j)
def one(job):
    j, kind, d, ct = job
    jj = dict(j, ct=ct)
    tt = j["tt"]
    t = run(jj, dict(RX_FAULT=kind, RX_FAULT_ZONE="0", RX_FAULT_T=str(tt - d)))
    name = "v%d_c%d_p%s_%s_ct%d_%s_d%d" % (j["v"], j["c"], j["pwr"], j["prof"], ct, kind, d)
    open(os.path.join(OUT, "raw", name + ".txt"), "w").write(t)
    return dict(v=j["v"], ctot=j["c"], power=j["pwr"], prof=j["prof"], ct=ct, fault=kind, d_s=d, t_trip=tt, outcome=outcome(t))
def basejob(j):
    t = run(j, {})
    m = re.search(r"^FINSHORT .* at (\d+) s", t, re.M)
    return dict(j, tt=int(m.group(1)) if m else None)
with ThreadPoolExecutor(WORKERS) as ex:
    base = [b for b in ex.map(basejob, base) if b["tt"]]
    jobs = [(j, "dead", d, ct) for j in base for ct in CTS for d in DS] + [(j, "k4", d, ct) for j in base for ct in CTS for d in DS if d in (5, 15, 30)]
    rows = list(ex.map(one, jobs))
cols = ["v", "ctot", "power", "prof", "ct", "fault", "d_s", "t_trip", "outcome"]
with open(CSV, "w", newline="") as f:
    w = csv.DictWriter(f, cols); w.writeheader(); w.writerows(rows)
from collections import Counter
c = Counter((r["fault"], r["ct"], r["d_s"], r["outcome"]) for r in rows)
for k in sorted(c): print(k, c[k])
print("rows", len(rows), "baselines", len(base))
