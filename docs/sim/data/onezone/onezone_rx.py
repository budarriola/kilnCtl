#!/usr/bin/env python
"""ONEZONE real-executor rows (sim_realexec, RX_ONEZONE=1). usage: onezone_rx.py <sim_realexec.exe> <out_dir> <csv> <rehearse_v0.txt> <rehearse_v2.txt> [--grid power|fault]
Gains and plant from the RXPLANT / RXZ / RXPROF lines of the one-zone rehearse run (KILN_TUBE_PART=rehearse KILN_ONEZONE=1); RX_PWR_X scales all elements from the start
(an aged kiln the autotune did not see). RX_NOCT=1 = no current sensor. Profiles: 0 cone 04 h0, 14 h10 cone 04, 1 cone 6 h0, 15 h10 cone 6, 2 cone 10 h0, 16 h10 cone 10."""
import os, re, subprocess, sys, csv, itertools, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, CSV, F0, F2 = sys.argv[1:6]
GRID = sys.argv[sys.argv.index("--grid") + 1] if "--grid" in sys.argv else "power"
os.makedirs(os.path.join(OUT, "raw"), exist_ok=True)
PN = {0: "c04h0", 14: "c04h10", 1: "c6h0", 15: "c6h10", 2: "c10h0", 16: "c10h10"}
def run(j):
    name = "v%d_c%s_p%s_ct%d_prof%d%s" % (j["v"], j.get("c", ""), j["pwr"], j["ct"], j["prof"], j.get("tag", ""))
    env = dict(os.environ, RX_ONEZONE="1", RX_FILE=os.path.abspath(j.get("file") or (F0 if j["v"] == 0 else F2)), RX_PROF=str(j["prof"]), RX_QUIET="1", RX_PWR_X=j["pwr"])
    if not j["ct"]: env["RX_NOCT"] = "1"
    if "--threezone" in sys.argv: env.pop("RX_ONEZONE")  # control: the same plant as three zones (rehearse file made without KILN_ONEZONE)
    env.update(j.get("env", {}))
    cwd = tempfile.mkdtemp(prefix="onezrx_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    open(os.path.join(OUT, "raw", name + ".txt"), "w").write(t)
    return j, t
def parse(j, t):
    r = dict(v=j["v"], ctot=j.get("c", ""), power=j["pwr"], ct=j["ct"], prof=PN[j["prof"]], tag=j.get("tag", ""), fault=j.get("fname", ""), when=j.get("when", ""), j7=j.get("j7", ""))
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    if m: r.update(end_h=m.group(2), finished=m.group(3), faulted=m.group(4))
    m = re.search(r"^RESULT .*? hours (\S+) cone_bot_mid_top (\S+) \S+ \S+ peakS (\S+) .*? trips (\d+)", t, re.M)
    if m: r.update(cone=m.group(2), peakS=m.group(3), ntrips=m.group(4))
    if re.search(r"^RESULT .* START_REFUSED", t, re.M): r["finished"] = "REFUSED"
    tr = re.findall(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+[^:]*)", t, re.M)
    r["first_trip"] = ("%s h %s" % (tr[0][1], tr[0][3])) if tr else ""
    m = re.search(r"FAULT injected at (\d+) s \(([\d.]+) h\)", t)
    r["injected_h"] = m.group(2) if m else ""
    m = re.search(r"ride-through seen (\d+)", t)
    r["ridethrough_seen"] = m.group(1) if m else ""
    tt = re.findall(r"^TRIP .*", t, re.M)
    r["trip_lines"] = " || ".join(re.sub(r"^TRIP [^|]*? t=", "t=", x)[:150] for x in tt[:2]).replace(",", ";")
    r["finshort"] = "yes" if re.search(r"FINSHORT", t) else ""
    m = re.search(r"^WZR reason (\d+).*n_rel (\d+)", t, re.M)
    r["wzr_n_rel"] = m.group(2) if m else ""
    m = re.search(r"DIAG max lag.*?stretch ([\d.]+) h; arrival wait (\d+) s", t)
    r["stretch_h"], r["arrival_wait_s"] = (m.group(1), m.group(2)) if m else ("", "")
    m = re.search(r"CONE_RUNEND bot/mid/top (\S+)", t)
    r["cone_runend"] = m.group(1) if m else ""
    return r
def grid():
    if GRID == "power3":
        for v, pwr, ct, prof in itertools.product((2,), ("1.0", "0.9", "0.8", "0.7"), (1,), (1, 15, 2, 16)):
            yield dict(v=v, pwr=pwr, ct=ct, prof=prof, tag="_3z")
    if GRID == "plants":   # the six one-zone plants, gains from the autotune at 1000 C stated (reh_v<v>_c<ctot>.txt in the directory of F0), the elements aged to 1.0 / 0.9 / 0.8 from the start
        d = os.path.dirname(os.path.abspath(F0))
        for v, c, pwr, ct, prof in itertools.product((0, 2), (22000, 33000, 44000), ("1.0", "0.9", "0.8"), (1, 0), (0, 14, 1, 15, 2, 16)):
            yield dict(v=v, c=c, pwr=pwr, ct=ct, prof=prof, file=os.path.join(d, "reh_v%d_c%d.txt" % (v, c)), tag="_pl")
    if GRID == "plants3":  # control: the same plants as THREE zones (reh3_v<v>_c<ctot>.txt, made without KILN_ONEZONE), run with --threezone
        d = os.path.dirname(os.path.abspath(F0))
        for v, c, pwr, ct, prof in itertools.product((0, 2), (22000, 33000, 44000), ("1.0", "0.9", "0.8"), (1,), (0, 14, 1, 15, 2, 16)):
            yield dict(v=v, c=c, pwr=pwr, ct=ct, prof=prof, file=os.path.join(d, "reh3_v%d_c%d.txt" % (v, c)), tag="_3z")
    if GRID in ("fault", "fault3"):   # thermocouple faults on the one-zone kiln, plant v0 x1.5 (reh_v0_c33000.txt), h10 cone 6 (15); fault at the true field 1000 C on the ramp or in the peak hold; J7 independent (default) or following the zone (RX_J7_SAME=1)
        d = os.path.dirname(os.path.abspath(F0)); f = os.path.join(d, "reh_v0_c33000.txt" if GRID == "fault" else "reh3_v0_c33000.txt")
        faults = [("open3", dict(RX_FAULT="open", RX_FAULT_DUR="3")), ("open10", dict(RX_FAULT="open", RX_FAULT_DUR="10")), ("open15", dict(RX_FAULT="open", RX_FAULT_DUR="15")), ("open18", dict(RX_FAULT="open", RX_FAULT_DUR="18")), ("open22", dict(RX_FAULT="open", RX_FAULT_DUR="22")), ("open30", dict(RX_FAULT="open", RX_FAULT_DUR="30")), ("open60", dict(RX_FAULT="open", RX_FAULT_DUR="60")),
                  ("open300", dict(RX_FAULT="open", RX_FAULT_DUR="300")), ("openperm", dict(RX_FAULT="open")),
                  ("step-30", dict(RX_FAULT="tcstep", RX_STEP_C="-30")), ("step-50", dict(RX_FAULT="tcstep", RX_STEP_C="-50")), ("step-100", dict(RX_FAULT="tcstep", RX_STEP_C="-100")), ("step-200", dict(RX_FAULT="tcstep", RX_STEP_C="-200")),
                  ("step+50", dict(RX_FAULT="tcstep", RX_STEP_C="50")), ("frozen", dict(RX_FAULT="frozen")), ("pulled", dict(RX_FAULT="pulled")), ("slide", dict(RX_FAULT="slide")), ("nstuck", dict(RX_FAULT="nstuck"))]
        for (nm, e), when, same in itertools.product(faults, ("ramp", "hold"), (0, 1) if GRID == "fault" else (0,)):
            env = dict(e, RX_FAULT_ZONE="0")
            if when == "ramp": env["RX_FAULT_AT"] = "1000"
            else: env["RX_FAULT_HOLD"] = "1"
            if same: env["RX_J7_SAME"] = "1"
            yield dict(v=0, c=33000, pwr="1.0", ct=1, prof=15, file=f, tag="_%s_%s_j7%s" % (nm, when, "same" if same else "ind"), env=env, fname=nm, when=when, j7="same" if same else "independent")
    if GRID == "power":
        for v, pwr, ct, prof in itertools.product((0, 2), ("1.0", "0.9", "0.8", "0.7"), (1, 0), (0, 14, 1, 15, 2, 16)):
            yield dict(v=v, pwr=pwr, ct=ct, prof=prof)
if __name__ == "__main__":
    rows = []
    with ThreadPoolExecutor(int(os.environ.get("ONEZONE_JOBS", "6"))) as ex:
        for j, t in ex.map(run, list(grid())): rows.append(parse(j, t))
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(CSV, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys); w.writeheader(); w.writerows(rows)
    print("rows", len(rows))
