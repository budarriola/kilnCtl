#!/usr/bin/env python
"""ONEZONE-1/3/4 safety-thermocouple (J7) study runner (sim_realexec built with docs/sim/data/onezone/fs_scratch.patch.txt applied).
usage: fs_run.py <exe> <out_dir> <csv> --grid weak|healthy|fault|band --cfg <name> [--env K=V ...] [--plants all|one]
--cfg names a J7 sensor scenario (twin, s0..s4, none) and --env carries the rule mode (RX_J7R=<mask>) and parameters. Output: one CSV row per run."""
import os, re, subprocess, sys, csv, itertools, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, CSV = sys.argv[1:4]
def arg(k, d=None): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
GRID, CFG = arg("--grid", "weak"), arg("--cfg", "none")
EXTRA = {}
for i, a in enumerate(sys.argv):
    if a == "--env":
        k, v = sys.argv[i + 1].split("=", 1); EXTRA[k] = v
D = os.path.dirname(os.path.abspath(__file__))
os.makedirs(os.path.join(OUT, "raw"), exist_ok=True)
PN = {0: "c04h0", 14: "c04h10", 1: "c6h0", 15: "c6h10", 2: "c10h0", 16: "c10h10"}
# J7 sensor scenarios: what the safety thermocouple is, relative to the zone's tube thermocouple (bias 0.7161, 2.0 mm wire, default tube)
CFGS = {"none": {},                                       # no usable safety thermocouple for the executor (today)
        "twin": {"RX_J7SRC": "1"},                         # same sensor chain as the zone (reads the zone's pre-fault reading)
        "s0": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1"},       # same sensor design, second independent chain (own noise)
        "s1": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_BIAS": "0.4"},   # sits farther from the elements
        "s2": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_BIAS": "0.9"},   # sits close to the elements
        "s3": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_TUBE": "0"},     # bare, fast junction (no protection tube)
        "s4": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_OD": "20", "RX_J7_WIRE": "4"},  # heavy tube: slower
        "borrowed": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_SAME": "1"},   # the Pico borrows the zone's reading (not a separate sensor)
        "borrowed_ign": {"RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_SAME": "1", "RX_J7_IGNORESEP": "1"}}  # negative control: the executor ignores that the sensor is borrowed
def run(j):
    name = "v%d_c%d_p%s_ct%d_prof%d%s" % (j["v"], j["c"], j["pwr"], j["ct"], j["prof"], j.get("tag", ""))
    env = dict(os.environ, RX_ONEZONE="1", RX_FILE=os.path.join(D, "reh_v%d_c%d.txt" % (j["v"], j["c"])), RX_PROF=str(j["prof"]), RX_QUIET="1", RX_PWR_X=j["pwr"], RX_J7_DBG="")
    env.pop("RX_J7_DBG")
    if not j["ct"]: env["RX_NOCT"] = "1"
    env.update(CFGS[CFG]); env.update(EXTRA); env.update(j.get("env", {}))
    cwd = tempfile.mkdtemp(prefix="fsrx_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    open(os.path.join(OUT, "raw", name + ".txt"), "w").write(t)
    return j, t
def parse(j, t):
    r = dict(cfg=CFG, v=j["v"], ctot=j["c"], power=j["pwr"], ct=j["ct"], prof=PN[j["prof"]], fault=j.get("fname", ""), when=j.get("when", ""))
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    if m: r.update(end_h=m.group(2), finished=m.group(3), faulted=m.group(4))
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) \S+ \S+ peakS (\S+) .*? trips (\d+)", t, re.M)
    if m: r.update(cone=m.group(1), peakS=m.group(2), ntrips=m.group(3))
    m = re.search(r"CONE_RUNEND bot/mid/top (\S+)", t)
    r["cone_runend"] = m.group(1) if m else ""
    tr = re.findall(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+[^:]*)", t, re.M)
    r["first_trip"] = ("%s h %s" % (tr[0][1], tr[0][3])) if tr else ""
    r["finshort"] = "yes" if re.search(r"^FINSHORT", t, re.M) else ""
    m = re.search(r"FAULT injected at (\d+) s \(([\d.]+) h\)", t)
    r["injected_h"] = m.group(2) if m else ""
    m = re.search(r"^J7S .*?min ([+-][\d.]+) max ([+-][\d.]+), max \|d - ref\(60-120 min ago\)\| ([\d.]+) \| subst (\d+) s \(alarm (\d) at (\d+) s dev ([+-][\d.]+)\)", t, re.M)
    if m: r.update(d_min=m.group(1), d_max=m.group(2), dev_max=m.group(3), subst_s=m.group(4), alarm=m.group(5), alarm_s=m.group(6), alarm_dev=m.group(7))
    return r
def grid():
    plants = [(v, c) for v in (0, 2) for c in (22000, 33000, 44000)]
    if "--plants" in sys.argv and arg("--plants") == "one": plants = [(0, 33000), (2, 33000)]
    if GRID in ("weak", "healthy"):
        pw = ("0.9", "0.8", "0.7") if GRID == "weak" else ("1.0",)
        for (v, c), p, ct, prof in itertools.product(plants, pw, (1, 0) if GRID == "weak" else (1,), (0, 14, 1, 15, 2, 16)):
            yield dict(v=v, c=c, pwr=p, ct=ct, prof=prof)
    if GRID == "band":    # healthy disagreement over whole firings, every profile, every plant, power 1.0 and 0.8
        for (v, c), p, prof in itertools.product(plants, ("1.0", "0.8"), (0, 14, 1, 15, 2, 16)):
            yield dict(v=v, c=c, pwr=p, ct=1, prof=prof, env={"RX_J7R": "256"})
    if GRID == "fault":   # plant v0 x1.5 (reh_v0_c33000), power 1.0 (and 0.8 for the second set), h10 cone 6, injection at the true field 1000 C on the ramp or in the peak hold
        faults = [("open3", dict(RX_FAULT="open", RX_FAULT_DUR="3")), ("open18", dict(RX_FAULT="open", RX_FAULT_DUR="18")), ("open30", dict(RX_FAULT="open", RX_FAULT_DUR="30")), ("open60", dict(RX_FAULT="open", RX_FAULT_DUR="60")),
                  ("open300", dict(RX_FAULT="open", RX_FAULT_DUR="300")), ("openperm", dict(RX_FAULT="open")),
                  ("step-30", dict(RX_FAULT="tcstep", RX_STEP_C="-30")), ("step-50", dict(RX_FAULT="tcstep", RX_STEP_C="-50")), ("step-100", dict(RX_FAULT="tcstep", RX_STEP_C="-100")),
                  ("step+50", dict(RX_FAULT="tcstep", RX_STEP_C="50")), ("frozen", dict(RX_FAULT="frozen")), ("pulled", dict(RX_FAULT="pulled")), ("slide", dict(RX_FAULT="slide")), ("nstuck", dict(RX_FAULT="nstuck")),
                  ("detached", dict(RX_FAULT="detached")), ("dead", dict(RX_FAULT="dead")), ("weld", dict(RX_FAULT="weld")), ("weak50", dict(RX_FAULT="weak", RX_FAULT_FRAC="0.5")), ("k4", dict(RX_FAULT="k4"))]
        for (nm, e), when in itertools.product(faults, ("ramp", "hold")):
            env = dict(e, RX_FAULT_ZONE="0")
            if when == "ramp": env["RX_FAULT_AT"] = "1000"
            else: env["RX_FAULT_HOLD"] = "1"
            yield dict(v=0, c=33000, pwr=arg("--fpwr", "1.0"), ct=int(arg("--fct", "1")), prof=15, tag="_%s_%s" % (nm, when), env=env, fname=nm, when=when)
    if GRID == "j7fault":   # a fault of the safety thermocouple itself, zone healthy (plant v0 x1.5, h10 cone 6, power --fpwr): J7 steps or slides from the first second the zone reads 1000 C
        for nm, e in [("j7step-20", dict(RX_J7_STEP_C="-20")), ("j7step-30", dict(RX_J7_STEP_C="-30")), ("j7step-50", dict(RX_J7_STEP_C="-50")), ("j7step-100", dict(RX_J7_STEP_C="-100")),
                      ("j7step+50", dict(RX_J7_STEP_C="50")), ("j7slide0.3", dict(RX_J7_STEP_C="1", RX_J7_SLIDE_CPM="0.3"))]:
            yield dict(v=0, c=33000, pwr=arg("--fpwr", "1.0"), ct=1, prof=15, tag="_%s" % nm, env=e, fname=nm, when="ramp")
if __name__ == "__main__":
    rows = []
    with ThreadPoolExecutor(int(os.environ.get("FS_JOBS", "12"))) as ex:
        for j, t in ex.map(run, list(grid())): rows.append(parse(j, t))
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(CSV, "w", newline="") as f:
        w = csv.DictWriter(f, keys); w.writeheader(); w.writerows(rows)
    print("wrote", CSV, len(rows), "rows")
