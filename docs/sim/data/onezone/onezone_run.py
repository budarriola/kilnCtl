#!/usr/bin/env python
"""ONEZONE study driver (docs/sim/ONEZONE_STUDY.md): all-zones autotune and firings on the owner kiln as ONE zone.
usage: onezone_run.py <sim_tube_study.exe> <out_dir> <csv> [--grid main|real|fine]
One process per row: KILN_TUBE_PART=ownerreal KILN_ONEZONE=1, the autotune at a stated T_test, then the cone 04 / 6 / 10 firings (hold 0 and hold 10) with the same gains.
ct=0: no current sensor (KILN_M1_CT=0, KILN_TUBE_CT and KILN_ATHIGH_RELIEF unset); ct=1: sensor (KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1, the engine's CT hook on).
Raw output per row in <out_dir>/raw."""
import os, re, subprocess, sys, csv, itertools, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, CSV = sys.argv[1:4]
GRID = sys.argv[sys.argv.index("--grid") + 1] if "--grid" in sys.argv else "main"
JOBS = int(os.environ.get("ONEZONE_JOBS", "6"))
os.makedirs(os.path.join(OUT, "raw"), exist_ok=True)
VN = ["nominal", "fast", "slow"]
FLAGS = [(0x1, "CP_STOP"), (0x2, "CP_UNCONV"), (0x4, "CP_NO_CURVE"), (0x8, "CLIMB_DONE"), (0x10, "CP_HEADROOM"), (0x20, "CP_ESTIMATE"), (0x40, "HR_FIRED"), (0x80, "TEST_STOP"), (0x100, "DWELL_DONE"), (0x200, "NOT_SOAKED"), (0x400, "MISMATCH"), (0x800, "DWELL_NONE"), (0x2000, "HOLD_REFUSED"), (0x4000, "REACH_STOP"), (0x10000, "RELAY_SKIPPED"), (0x20000, "RELAY_BLOCKED"), (0x40000, "RELAY_DONE"), (0x80000, "RELAY_SHORT"), (0x100000, "RELAY_LIMIT"), (0x200000, "RELAY_WINDOW"), (0x400000, "RELAY_TIME"), (0x800000, "T_TEST_BUDGET"), (0x1000000, "PINNED_LOW")]
BLOCK = 0x4000 | 0x80 | 0x800 | 0x1 | 0x2000 | 0x10000 | 0x20000 | 0x80000 | 0x100000 | 0x200000 | 0x400000 | 0x800000 | 0x1000000

def run(j):
    name = "v%d_c%d_p%s_ct%d_T%d" % (j["v"], j["c"], j["p"], j["ct"], j["T"])
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS=str(j["v"]), KILN_TUBE_TTEST=str(j["T"]), KILN_TUBE_CTOT=str(j["c"]), KILN_ONEZONE="1")
    for k in ("KILN_TUBE_CT", "KILN_ATHIGH_RELIEF", "KILN_M1_CT", "KILN_TUBE_PWR"): env.pop(k, None)
    if j["ct"]: env["KILN_TUBE_CT"] = "1"; env["KILN_ATHIGH_RELIEF"] = "1"
    else: env["KILN_M1_CT"] = "0"
    if j["p"] != "1.0": env["KILN_TUBE_PWR"] = j["p"]
    if j.get("extra"): env.update(j["extra"])
    cwd = tempfile.mkdtemp(prefix="onez_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    txt = p.stdout + p.stderr
    open(os.path.join(OUT, "raw", name + ".txt"), "w").write(txt)
    return j, txt

def parse(j, t):
    r = dict(plant=VN[j["v"]], ctot=j["c"], power=j["p"], ct=j["ct"], T_stated=j["T"])
    m = re.search(r"start refused: (.*)", t)
    r["start"] = "REFUSED" if m else "accepted"
    r["refusal"] = m.group(1).replace(",", ";") if m else ""
    m = re.search(r"^autotune: state (\d+) \((.*?)\) flags 0x([0-9A-F]+), ended at (\d+) s \(([\d.]+) h\), T_test (\S+) C, dwell (\d+) s, peak (\S+) C, reason \"(.*)\"", t, re.M)
    if m:
        f = int(m.group(3), 16)
        r.update(state=m.group(2), flags="0x" + m.group(3), end_h=m.group(5), T_taken=m.group(6), dwell_s=m.group(7), peak_C=m.group(8), reason=m.group(9).replace(",", ";")[:90],
                 flag_names="|".join(n for b, n in FLAGS if f & b), blocked="yes" if f & BLOCK else "no")
    m = re.search(r"start estimate autotune_az_estimate_s\(.*?\) = ([\d.]+) h; actual ([\d.]+) h", t)
    r["start_est_h"] = m.group(1) if m else ""
    m = re.search(r"the engine's own estimate at the start ([\d.]+) h", t)
    r["engine_est_h"] = m.group(1) if m else ""
    m = re.search(r"^ONEZ run: bootstrap PI on every zone (\d), zones (\d), checkpoint tick (\d+), est at the checkpoint ([\d.]+) h", t, re.M)
    if m: r.update(bootstrap_pi=m.group(1), zones=m.group(2), cp_tick=m.group(3), est_at_cp_h=m.group(4))
    m = re.search(r"phases: (.*?);", t)
    r["phases"] = m.group(1) if m else ""
    m = re.search(r"E3p truth: Ku (\S+) \(run (\S+)\) Tu (\S+) s \(run (\S+)\)", t)
    if m:
        ku, kur, tu, tur = (float(x) for x in m.groups())
        r.update(ku_true=ku, tu_true=tu, kp_oracle="%.4f" % (ku / 2.2), ti_oracle="%.0f" % (2.2 * tu))
    m = re.search(r"result zone 0 \(\w+\): kind (\d+) flags 0x(\w+) K (\S+) C tau (\S+) s L (\S+) s .*?Kp (\S+) Ti (\S+) s alpha (\S+) beta (\S+)", t)
    if m:
        r.update(res_kind=m.group(1), res_flags="0x" + m.group(2), K=m.group(3), tau=m.group(4), L=m.group(5), Kp=m.group(6), Ti=m.group(7), alpha=m.group(8), beta=m.group(9))
        if "kp_oracle" in r:
            try: r["kp_ratio"] = "%.2f" % (float(m.group(6)) / float(r["kp_oracle"])); r["ti_ratio"] = "%.2f" % (float(m.group(7)) / float(r["ti_oracle"]))
            except ValueError: pass
    m = re.search(r"hold duty zone 0: 1200 C model (\S+) / true (\S+); 1285 C model (\S+) / true (\S+);", t)
    if m: r.update(hold1200_model=m.group(1), hold1200_true=m.group(2), hold1285_model=m.group(3), hold1285_true=m.group(4))
    m = re.search(r"guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)", t)
    r["autotune_trips"] = m.group(1) if m else ""
    first = re.search(r"guard trips during the autotune.*?\n((?:    false trip .*\n)*)", t)
    r["autotune_first_trip"] = (re.sub(r"\s+", " ", first.group(1).split("\n")[0]).replace(",", ";")[:140] if first and first.group(1) else "")
    fr = re.findall(r"^\| (bisque cone 04|glaze cone 6|cone 10)[^|]*\| (hold 0, ramps only|hold 10, designed peak) \| (\d+) \| (yes|NO) \| ([\d.]+) \| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\| ([^|]*)\|", t, re.M)
    for name, arm, pk, fin, endh, ntr, firstt, peakS, coneS, coneM, coneC, spread, over in fr:
        k = ("c04" if name.startswith("bisque") else "c6" if name.startswith("glaze") else "c10") + ("h0" if arm.startswith("hold 0") else "h10")
        r[k + "_fin"] = fin; r[k + "_trips"] = ntr.strip().replace(",", ";"); r[k + "_first"] = firstt.strip(); r[k + "_cone"] = coneS.split("/")[0].strip(); r[k + "_over"] = over.strip(); r[k + "_h"] = endh
    for lab, arm, ho, hr, m60, rip, nh, te in re.findall(r"^ONEZ (\S+) \| (hold 0, ramps only|hold 10, designed peak) \| hold_over_true (\S+) C hold_over_reading (\S+) C mean60_over (\S+) C ripple_p2p (\S+) C n_holds (\d+) t_end (\S+) h", t, re.M):
        k = "c" + lab + ("h0" if arm.startswith("hold 0") else "h10")
        r[k + "_holdover_true"] = ho; r[k + "_mean60_over"] = m60; r[k + "_ripple"] = rip
    r["harness_fail"] = "FAIL" if re.search(r"^\s+FAIL ", t, re.M) and r["start"] == "accepted" else ""
    return r

def grid():
    if GRID == "main":
        for T, v, c, p, ct in itertools.product((910, 1000, 1100, 1200, 1250), (0, 2), (22000, 33000, 44000), ("1.0", "0.7"), (0, 1)):
            yield dict(T=T, v=v, c=c, p=p, ct=ct)
    elif GRID == "real":    # the real-rate plant (3x mass, GUARD12_STUDY)
        for T, v, c, p, ct in itertools.product((910, 1000, 1100, 1200, 1250), (0, 2), (66000,), ("1.0", "0.7"), (0, 1)):
            yield dict(T=T, v=v, c=c, p=p, ct=ct)
    elif GRID == "fast":    # the fast-loss variant, x1 and x2
        for T, v, c, p, ct in itertools.product((910, 1000, 1100, 1200, 1250), (1,), (22000, 44000), ("1.0", "0.7"), (0, 1)):
            yield dict(T=T, v=v, c=c, p=p, ct=ct)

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
