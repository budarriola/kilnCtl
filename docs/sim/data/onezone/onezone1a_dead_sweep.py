#!/usr/bin/env python
"""onezone1a fix round: dead-element / half-power sweep against the production guard 1 J7 end (sim_realexec built from the tree, no scratch patch).
usage: onezone1a_dead_sweep.py <sim_realexec exe> <out_dir> <csv> [--fault dead|weak] [--workers N] [--temps a,b,c]
One-zone kiln (RX_ONEZONE), the Pico's separate J7 (cfg s1: second sensor chain, bias 0.4), cone 6 / 10 h profile (prof 15), fault injected at the zone's true field C.
Grid: plants v0/33000 and v2/22000, power 1.0 and 0.85, with and without the current sensor, injection temperatures 600..640 in 10 C steps and 620..1100 in 11 steps.
Pass criterion (dead): every row ends in the guard 1 fault (faulted 1, finshort empty). A weak element (half power) may finish short."""
import os, re, subprocess, sys, csv, itertools, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, CSV = sys.argv[1:4]
def arg(k, d=None): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
FAULT = arg("--fault", "dead"); WORKERS = int(arg("--workers", "4"))
TEMPS = [int(x) for x in arg("--temps", "600,610,620,630,640,668,716,764,812,860,908,956,1004,1052,1100").split(",")]
D = os.path.dirname(os.path.abspath(__file__))
os.makedirs(os.path.join(OUT, "raw"), exist_ok=True)
PLANTS = [(0, 33000), (2, 22000)]
def run(j):
    name = "v%d_c%d_p%s_ct%d_%s%d" % (j["v"], j["c"], j["pwr"], j["ct"], FAULT, j["at"])
    env = dict(os.environ, RX_ONEZONE="1", RX_FILE=os.path.join(D, "reh_v%d_c%d.txt" % (j["v"], j["c"])), RX_PROF="15", RX_QUIET="1", RX_PWR_X=j["pwr"],
               RX_J7SRC="1", RX_J7_SHADOW="1", RX_J7_BIAS="0.4", RX_FAULT=FAULT, RX_FAULT_ZONE="0", RX_FAULT_AT=str(j["at"]))
    if FAULT == "weak": env["RX_FAULT_FRAC"] = "0.5"
    if not j["ct"]: env["RX_NOCT"] = "1"
    cwd = tempfile.mkdtemp(prefix="dsrx_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    open(os.path.join(OUT, "raw", name + ".txt"), "w").write(t)
    return j, t
def parse(j, t):
    r = dict(v=j["v"], ctot=j["c"], power=j["pwr"], ct=j["ct"], fault=FAULT, at_c=j["at"])
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    if m: r.update(end_h=m.group(2), finished=m.group(3), faulted=m.group(4))
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) ", t, re.M)
    if m: r["cone"] = m.group(1)
    tr = re.findall(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+[^:]*)", t, re.M)
    r["first_trip"] = ("%s h %s" % (tr[0][1], tr[0][3])) if tr else ""
    r["finshort"] = "yes" if re.search(r"^FINSHORT", t, re.M) else ""
    m = re.search(r"FAULT injected at (\d+) s \(([\d.]+) h\)", t)
    r["injected_h"] = m.group(2) if m else ""
    r["outcome"] = "fault" if r.get("faulted") == "1" else ("short" if r.get("finished") == "1" else "unfinished")
    return r
jobs = [dict(v=v, c=c, pwr=p, ct=ct, at=at) for (v, c), p, ct, at in itertools.product(PLANTS, ("1.0", "0.85"), (1, 0), TEMPS)]
rows = []
with ThreadPoolExecutor(WORKERS) as ex:
    for j, t in ex.map(run, jobs): rows.append(parse(j, t))
cols = ["v", "ctot", "power", "ct", "fault", "at_c", "outcome", "end_h", "finished", "faulted", "cone", "first_trip", "finshort", "injected_h"]
with open(CSV, "w", newline="") as f:
    w = csv.DictWriter(f, cols, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
from collections import Counter
print("rows", len(rows), dict(Counter(r["outcome"] for r in rows)))
