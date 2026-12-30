#!/usr/bin/env python
"""ATRELAYL: atplan_run.py plus the stored dead time columns (L, ff_l, l_meas, truth, l_use per zone). Needs the scratch harness print "truth zone".
ATLOW study driver (copy of athigh_run.py with the atlow grids and extra env passthrough: ATLOW_ENV="K=V,K=V")
ATHIGH study driver (docs/sim/ATHIGH_STUDY.md): all-zones autotune at a stated T_test on the owner_real plants.
usage: athigh_run.py <sim_tube_study.exe> <out_dir> <csv> [--firing] [--grid main|real|fine]
One process per row (KILN_TUBE_PART=ownerreal, one variant, KILN_TUBE_TTEST=T, KILN_TUBE_CTOT, KILN_G1AT_TOPRATIO). Raw output per row in <out_dir>/raw."""
import os, re, subprocess, sys, csv, itertools, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, CSV = sys.argv[1:4]
FIRING = "--firing" in sys.argv
GRID = sys.argv[sys.argv.index("--grid") + 1] if "--grid" in sys.argv else "main"
JOBS = int(os.environ.get("ATHIGH_JOBS", "4"))
os.makedirs(os.path.join(OUT, "raw"), exist_ok=True)
VN = ["nominal", "fast", "slow"]

def run(j):
    name = "v%d_c%d_top%s_T%d" % (j["v"], j["ct"], j["top"], j["T"])
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS=str(j["v"]), KILN_TUBE_TTEST=str(j["T"]), KILN_TUBE_CTOT=str(j["ct"]))
    for k in ("KILN_G1AT_TOPRATIO",): env.pop(k, None)
    for kv in filter(None, os.environ.get("ATLOW_ENV", "").split(",")):
        k, v = kv.split("=", 1); env[k] = v
    if j["top"] != "stock": env["KILN_G1AT_TOPRATIO"] = j["top"]
    if not FIRING: env["KILN_G1AT_ATONLY"] = "1"
    cwd = tempfile.mkdtemp(prefix="athigh_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    txt = p.stdout + p.stderr
    open(os.path.join(OUT, "raw", name + ".txt"), "w").write(txt)
    return j, txt

def parse(j, t):
    r = dict(v=VN[j["v"]], ctot=j["ct"], top=j["top"], T_stated=j["T"])
    m = re.search(r"start refused: (.*)", t)
    r["start"] = "REFUSED" if m else "accepted"
    r["refusal"] = m.group(1).replace(",", ";") if m else ""
    m = re.search(r"^autotune: state (\d+) \((.*?)\) flags 0x([0-9A-F]+), ended at (\d+) s \(([\d.]+) h\), T_test (\S+) C, dwell (\d+) s, peak (\S+) C, reason \"(.*)\"", t, re.M)
    if m:
        r.update(state=m.group(2), flags="0x" + m.group(3), end_h=m.group(5), T_taken=m.group(6), dwell_s=m.group(7), peak_C=m.group(8), reason=m.group(9).replace(",", ";")[:90])
        f = int(m.group(3), 16)
        names = [(0x1, "CP_STOP"), (0x2, "CP_UNCONV"), (0x4, "CP_NO_CURVE"), (0x8, "CLIMB_DONE"), (0x10, "CP_HEADROOM"), (0x20, "CP_ESTIMATE"), (0x40, "HR_FIRED"), (0x80, "TEST_STOP"), (0x100, "DWELL_DONE"), (0x200, "NOT_SOAKED"), (0x400, "MISMATCH"), (0x800, "DWELL_NONE"), (0x2000, "HOLD_REFUSED"), (0x4000, "REACH_STOP"), (0x10000, "RELAY_SKIPPED"), (0x20000, "RELAY_BLOCKED"), (0x40000, "RELAY_DONE"), (0x80000, "RELAY_SHORT"), (0x100000, "RELAY_LIMIT"), (0x200000, "RELAY_WINDOW"), (0x400000, "RELAY_TIME"), (0x800000, "T_TEST_BUDGET"), (0x1000000, "PINNED_LOW"), (0x2000000, "TC_DISCARD"), (0x4000000, "T_TEST_PLANNED"), (0x8000000, "CP_CLEARED")]
        r["flag_names"] = "|".join(n for b, n in names if f & b)
        block = 0x4000 | 0x80 | 0x800 | 0x1 | 0x2000 | 0x10000 | 0x20000 | 0x80000 | 0x100000 | 0x200000 | 0x400000 | 0x800000 | 0x1000000
        r["accept_block_flags"] = "yes" if f & block else "no"
    m = re.search(r"phases\(ramp/hold/climb/settle/dwell/relay/end\) (\S+)", t)
    r["phase_start_s"] = m.group(1) if m else ""
    m = re.search(r"the engine's own estimate at the start ([\d.]+) h", t)
    r["engine_est_first_h"] = m.group(1) if m else ""
    m = re.search(r"start estimate autotune_az_estimate_s\(.*?\) = ([\d.]+) h", t)
    r["start_est_h"] = m.group(1) if m else ""
    ks = re.search(r"k' x1e3 ([\d.na]+) / ([\d.na]+) / ([\d.na]+)", t)
    for z in range(3):
        m = re.search(r"result zone %d \((\w+)\): kind (\d+) flags 0x(\w+) K (\S+) C tau (\S+) s L (\S+) s .*?Kp (\S+) Ti (\S+) s alpha (\S+) beta (\S+)" % z, t)
        if m: r.update({"z%d_kind" % z: m.group(2), "z%d_Kp" % z: m.group(7), "z%d_Ti" % z: m.group(8), "z%d_alpha" % z: m.group(9), "z%d_beta" % z: m.group(10)})
        m = re.search(r"hold duty zone %d: 1200 C model (\S+) / true (\S+); 1285 C model (\S+) / true (\S+);" % z, t)
        if m: r.update({"z%d_hold1200_model" % z: m.group(1), "z%d_hold1200_true" % z: m.group(2), "z%d_hold1285_model" % z: m.group(3), "z%d_hold1285_true" % z: m.group(4)})
    for z in range(3):
        m = re.search(r"result zone %d \((\w+)\): kind (\d+) flags 0x(\w+) K (\S+) C tau (\S+) s L (\S+) s \(ff_l (\S+), l_meas (\S+)\)" % z, t)
        if m: r.update({"z%d_rflags" % z: m.group(3), "z%d_K" % z: m.group(4), "z%d_tau" % z: m.group(5), "z%d_L" % z: m.group(6), "z%d_ffl" % z: m.group(7), "z%d_lmeas" % z: m.group(8)})
        m = re.search(r"truth zone %d: l_u_own (\S+) s tube_lag (\S+) s ktrue (\S+)" % z, t)
        if m: r.update({"z%d_ltrue" % z: m.group(1), "z%d_tube" % z: m.group(2)})
        m = re.search(r"detail zone %d: .*? l_use (\S+) " % z, t)
        if m: r["z%d_luse" % z] = m.group(1)
    trips = re.findall(r"false trip t=(\d+) s \([\d.]+ h\) (ESP|PICO) zone (\d+): (.*?) -- ", t)
    # trips of the autotune are printed before the firing table; the firing rows carry their own trips in the table
    ati = t.find("guard trips during the autotune")
    atl = t[ati: t.find("\n", ati + 200) if False else len(t)] if ati >= 0 else ""
    r["autotune_trips"] = re.search(r"guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)", t).group(1) if ati >= 0 else ""
    first = re.search(r"guard trips during the autotune.*?\n((?:    false trip .*\n)*)", t)
    r["autotune_trip_list"] = (";".join(re.findall(r"false trip t=(\d+) s .*? (ESP|PICO) zone (\d+): (.*?) --", first.group(1))[0]) if first and first.group(1) else "")
    fr = re.findall(r"^\| (bisque cone 04|glaze cone 6|cone 10)[^|]*\| (hold 0, ramps only|hold 10, designed peak) \| (\d+) \| (yes|NO) \| ([\d.]+) \| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\|", t, re.M)
    for name, arm, pk, fin, endh, ntr, first, peakS, coneS, coneM, coneC, spread, over in fr:
        k = ("c04" if name.startswith("bisque") else "c6" if name.startswith("glaze") else "c10") + ("h0" if arm.startswith("hold 0") else "h10")
        r[k + "_fin"] = fin; r[k + "_trips"] = ntr.strip().replace(",", ";"); r[k + "_cone"] = coneS.strip(); r[k + "_peakS"] = peakS.strip(); r[k + "_h"] = endh
    r["harness_fail"] = "FAIL" if re.search(r"^\s+FAIL ", t, re.M) and r["start"] == "accepted" else ""
    return r

def grid():
    if GRID == "main":
        for T, v, ct, top in itertools.product((910, 1000, 1100, 1200, 1220, 1250, 1290), (0, 1, 2), (22000, 33000), ("stock", "1.0", "0.7")):
            yield dict(T=T, v=v, ct=ct, top=top)
    elif GRID == "real":   # the real-rate plant (x3 mass, GUARD12_STUDY), x2 as a bracket
        for T, v, ct, top in itertools.product((910, 1000, 1100, 1200, 1220, 1250, 1290), (0, 2), (44000, 66000), ("stock", "0.7")):
            yield dict(T=T, v=v, ct=ct, top=top)
    elif GRID == "q1":   # lowered test quality: slow variant, the stated level against the level the climb detector ended at
        for T, v, ct, top in itertools.product((910, 1025, 1031, 1033, 1100, 1136, 1138, 1139, 1200, 1220, 1250, 1290), (2,), (22000,), ("stock", "0.7", "1.0")):
            yield dict(T=T, v=v, ct=ct, top=top)
    elif GRID == "list":  # ATLOW_JOBS="v:ct:top:T;v:ct:top:T"
        for q in os.environ["ATLOW_JOBS"].split(";"):
            v, ct, top, T = q.split(":"); yield dict(T=int(T), v=int(v), ct=int(ct), top=top)
    elif GRID == "fine":   # highest completing temperature
        for T, v, ct, top in itertools.product(range(1120, 1301, 10), (0, 1, 2), (22000, 33000, 66000), ("stock",)):
            yield dict(T=T, v=v, ct=ct, top=top)

if __name__ == "__main__":
    rows = []
    with ThreadPoolExecutor(JOBS) as ex:
        for j, t in ex.map(run, list(grid())):
            rows.append(parse(j, t))
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(CSV, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys); w.writeheader(); w.writerows(rows)
    print("rows", len(rows))
