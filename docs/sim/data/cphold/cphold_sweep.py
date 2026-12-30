#!/usr/bin/env python3
"""Run the CPHOLD prototype build of sim_at_e3q (one process per preset, exact preset match) for one mode / bias and keep the lines the study needs.
    python cphold_sweep.py <exe> <outdir> <tag> --mode N [--bias B] [--presets a,b,...] [--seeds 5] [--jobs 8]
Env set per run: KILN_CPHOLD_MODE, KILN_CPHOLD_BIAS, KILN_CPHOLD_DBG=1, KILN_E3Q_EXACT=1, KILN_E3Q_ONLY=<preset>, KILN_E3Q_SEEDS, KILN_E3Q_TABLE=1.
Kept lines: CPHOLD, E3Q run, E3Q fire, E3Q E3y (without @), phases lines, FAIL / KNOWN lines, the verdict."""
import argparse, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
ALL = "big_uncoupled big_uneven_power70 big_top_loss_x1p5 big_dead_time_x2 big_underpowered_top big_coupling_strong big_coupling_vstrong asym_unc_power70 asym_unc_toploss size_20min_1z small_tau15 small_tau15_b20 small_tau30_b50 small_tau30_pwr0p7 small_tau30_pwr1p5 small_tau60_pwr0p7 small_tau60_pwr1p5 size_90min_3z size_3h_3z size_3h_3z_b20 size_3h_3z_pwr0p7 size_6h_3z hold_0p86 hold_1p10 hold_1p20 hold_1p10_6h".split()
KEEP = re.compile(r"(CPHOLD |E3Q run |E3Q fire |E3Q E3y \S+ +M1|phases\(ramp|FAIL|KNOWN|E3Q verdict|not ok)")
ap = argparse.ArgumentParser()
ap.add_argument("exe"); ap.add_argument("outdir"); ap.add_argument("tag")
ap.add_argument("--mode", default="0"); ap.add_argument("--bias", default="0"); ap.add_argument("--presets", default=",".join(ALL))
ap.add_argument("--seeds", default="5"); ap.add_argument("--jobs", type=int, default=8)
a = ap.parse_args()
os.makedirs(a.outdir, exist_ok=True)
def one(p):
    env = dict(os.environ, KILN_CPHOLD_MODE=a.mode, KILN_CPHOLD_BIAS=a.bias, KILN_CPHOLD_DBG="1", KILN_E3Q_EXACT="1", KILN_E3Q_ONLY=p, KILN_E3Q_SEEDS=a.seeds, KILN_E3Q_TABLE="1")
    r = subprocess.run([a.exe], capture_output=True, text=True, env=env, timeout=14400)
    lines = [l.rstrip() for l in r.stdout.splitlines() if KEEP.search(l)]
    open(os.path.join(a.outdir, "%s__%s.txt" % (a.tag, p)), "w", newline="\n").write("\n".join(lines) + "\nEXIT %d\n" % r.returncode)
    print(a.tag, p, "exit", r.returncode, flush=True)
with ThreadPoolExecutor(a.jobs) as ex:
    list(ex.map(one, a.presets.split(",")))
