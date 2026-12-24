#!/usr/bin/env python
"""ATFIRSTHEAT study driver (docs/sim/ATFIRSTHEAT_STUDY.md).
usage: afh_run.py <sim_tube_study.exe> <out_csv> [--grid main|T1222|stub] [--ticks N]
One process per row: KILN_TUBE_PART=ownerreal, KILN_AFH=1 (first-heat metrics line), KILN_AFH_CAND=<0 dev,1 a,2 b,3 c>, KILN_AFH_CANDLE=<C/h>,
KILN_TUBE_CTOT mass, KILN_TUBE_TTEST. Autotune only (KILN_G1AT_ATONLY). Columns: first relay-on and +1/+5/+20 C seconds are the WORST (latest) zone."""
import os, re, subprocess, sys, csv, itertools, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, CSV = sys.argv[1], sys.argv[2]
GRID = sys.argv[sys.argv.index("--grid") + 1] if "--grid" in sys.argv else "main"
TICKS = sys.argv[sys.argv.index("--ticks") + 1] if "--ticks" in sys.argv else None
VN = ["nominal", "fast", "slow"]
CANDS = [("dev", 0, 0), ("a_carry_bringup", 1, 0), ("b_carry_all", 2, 0), ("c_floor_pulse", 3, 0), ("d_candle150", 0, 150), ("d_candle300", 0, 300)]

def run(j):
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS=str(j["v"]), KILN_AFH="1", KILN_G1AT_ATONLY="1",
               KILN_AFH_CAND=str(j["cand"]), KILN_AFH_CANDLE=str(j["candle"]))
    if j["T"]: env["KILN_TUBE_TTEST"] = str(j["T"])
    if j["ct"]: env["KILN_TUBE_CTOT"] = str(j["ct"])
    if TICKS: env["KILN_TUBE_AT_TICKS"] = TICKS
    cwd = tempfile.mkdtemp(prefix="afh_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    return j, p.stdout + p.stderr

def parse(j, t):
    r = dict(plant=VN[j["v"]], ctot=j["ct"] or 22000, T_stated=j["T"] or 910, cand=j["name"])
    m = re.search(r"^AFH \S+ cand \d+ first_on (-?\d+) (-?\d+) (-?\d+) \| \+1C (-?\d+) (-?\d+) (-?\d+) \| \+5C (-?\d+) (-?\d+) (-?\d+) \| \+20C (-?\d+) (-?\d+) (-?\d+) \| \+50C (-?\d+) (-?\d+) (-?\d+) \| ons (\d+) (\d+) (\d+) ons_1h (\d+) (\d+) (\d+) \| on_s (\d+) (\d+) (\d+) \| rel (-?\d+) (-?\d+) (-?\d+) \| over120 (\S+) \| ticks (\d+)", t, re.M)
    if m:
        g = [int(x) for x in m.groups()[:27]]
        for k, nm in enumerate(["first_on", "rise1", "rise5", "rise20", "rise50"]):
            v = g[3 * k:3 * k + 3]
            r[nm + "_s"] = max(v) if min(v) >= 0 else -1
            r[nm + "_s_min"] = min(v)
        r["ons_total"] = sum(g[15:18]); r["ons_first_h"] = sum(g[18:21]); r["on_s_total"] = sum(g[21:24])
        v = g[24:27]; r["cap_release_s"] = max(v) if min(v) >= 0 else -1; r["cap_release_s_min"] = min(v); r["over120_c"] = m.group(28)
    m = re.search(r"^autotune: state (\d+) \((.*?)\) flags 0x([0-9A-F]+), ended at (\d+) s \(([\d.]+) h\), T_test (\S+) C, dwell (\d+) s", t, re.M)
    if m: r.update(state=m.group(2), flags="0x" + m.group(3), end_s=m.group(4), end_h=m.group(5), T_taken=m.group(6), dwell_s=m.group(7))
    m = re.search(r"phases:(.*?); checkpoint tick", t)
    if m:
        for nm, v in re.findall(r"(\w+)@(\d+)s", m.group(1)): r["ph_" + nm.lower() + "_s"] = v
    m = re.search(r"first responses own-relay->\+1C bottom/mid/top (\S+) / (\S+) / (\S+) s \(raw (\S+) / (\S+) / (\S+)\); k' x1e3 (\S+) / (\S+) / (\S+)", t)
    if m: r.update(lmeas0=m.group(1), lmeas1=m.group(2), lmeas2=m.group(3), kp0e3=m.group(7), kp1e3=m.group(8), kp2e3=m.group(9))
    for z in range(3):
        m = re.search(r"result zone %d \((\w+)\): kind (\d+) flags 0x(\w+) K (\S+) C tau (\S+) s L (\S+) s \(ff_l (\S+), l_meas (\S+)\) Kp (\S+) Ti (\S+) s alpha (\S+) beta (\S+)" % z, t)
        if m: r.update({"z%d_kind" % z: m.group(2), "z%d_K" % z: m.group(4), "z%d_tau" % z: m.group(5), "z%d_L" % z: m.group(6), "z%d_ffl" % z: m.group(7), "z%d_lmeas_res" % z: m.group(8), "z%d_Kp" % z: m.group(9), "z%d_Ti" % z: m.group(10)})
    m = re.search(r"guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)", t)
    if m: r["trips"] = m.group(1)
    return r

def grid():
    if GRID == "main":    # the owner-like plant (x1: first responses and cold rate match the real kiln) and the real-rate brackets, default level
        for v, ct, T, (name, c, cr) in itertools.product((0, 1, 2), (0, 44000, 66000), (0,), CANDS):
            yield dict(v=v, ct=ct, T=T, name=name, cand=c, candle=cr)
    elif GRID == "T1222":
        for v, ct, T, (name, c, cr) in itertools.product((0, 2), (0, 44000), (1222,), CANDS):
            yield dict(v=v, ct=ct, T=T, name=name, cand=c, candle=cr)

if __name__ == "__main__":
    jobs = list(grid())
    with ThreadPoolExecutor(int(os.environ.get("AFH_JOBS", "8"))) as ex: res = list(ex.map(run, jobs))
    rows = [parse(j, t) for j, t in res]
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(CSV, "w", newline="") as f:
        w = csv.DictWriter(f, keys); w.writeheader(); w.writerows(rows)
    print("rows", len(rows))
