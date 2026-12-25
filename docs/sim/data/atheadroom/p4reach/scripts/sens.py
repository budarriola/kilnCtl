#!/usr/bin/env python3
"""Sensitivity runs of AT-HEADROOM P4 reach (step 4): B5 with L +-0.05, slope span 60 / 150 C, 1 C peak-to-peak reading noise (5 seeds), on nom (ownerkiln cone 6, sensors on) and the three healthy rows
(size_3h_3z_pwr0p7, hold_0p86 = e3q presets; ATSWID = tube study part atswrev). Output: OUT/<case>__<cfg>.txt (HRC FIRE, T_test, autotune lines only) and OUT/summary.tsv.
  python sens.py EXE_DIR OUT JOBS"""
import os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
exe_dir, out, jobs = sys.argv[1], sys.argv[2], int(sys.argv[3]); os.makedirs(out, exist_ok=True)
RE = "KILN_HRC:1;KILN_RE_RULE:5;"
cfgs = {"base": "", "L0.90": RE + "KILN_RE_L:0.90", "L0.95": RE + "KILN_RE_L:0.95", "L1.00": RE + "KILN_RE_L:1.00", "span60": RE + "KILN_RE_L:0.95;KILN_RE_SPAN:60", "span150": RE + "KILN_RE_L:0.95;KILN_RE_SPAN:150"}
def envd(s):
    d = {}
    for kv in s.split(";"):
        if kv: k, _, v = kv.partition(":"); d[k] = v
    return d
nomenv = {"KILN_OWNERKILN_BRACKET": "nom", "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "3", "KILN_TUBE_REAL_STOP": "1", "KILN_TUBE_TTEST": "1222.2", "KILN_G1AT_ATONLY": "1", "KILN_TUBE_KILNMAX": "1355", "KILN_TUBE_CT": "1", "KILN_ATHIGH_RELIEF": "1"}
cases = {}  # case -> (exe, env, noiseenv(list of (tag, env)))
tube, e3q = "kilnctl_host_tests_sim_tube_study.exe", "kilnctl_host_tests_sim_at_e3q.exe"
cases["nom_cone6"] = (tube, nomenv, "KILN_TUBE_NOISE", True)
cases["atswid"] = (tube, {"KILN_TUBE_PART": "atswrev"}, "KILN_TUBE_NOISE", True)
cases["size_3h"] = (e3q, {"KILN_E3Q_ONLY": "size_3h_3z_pwr0p7", "KILN_E3Q_FIRE": "0"}, "KILN_E3Q_NOISE", False)
cases["hold_0p86"] = (e3q, {"KILN_E3Q_ONLY": "hold_0p86", "KILN_E3Q_FIRE": "0"}, "KILN_E3Q_NOISE", False)
tasks = []
for c, (exe, env, nk, seeded) in cases.items():
    for cfg, ce in cfgs.items():
        tasks.append((c, cfg, exe, {**env, **envd(ce)}))
    for cfg in ("base", "L0.95"):
        for sd in (range(1, 6) if seeded else [0]):
            e = {**env, **envd(cfgs[cfg]), nk: "1.0"}
            if seeded: e["KILN_SIM_RNGSEED"] = str(sd)
            tasks.append((c, "noise1_%s_s%d" % (cfg, sd), exe, e))
keep = re.compile(r"(HRC FIRE|^\s+T_test |autotune: state|ticks=\d+ \()")
def go(t):
    c, cfg, exe, env = t
    e = dict(os.environ); e.update(env)
    p = subprocess.run([os.path.join(exe_dir, exe)], capture_output=True, text=True, env=e)
    open(os.path.join(out, "%s__%s.txt" % (c, cfg)), "w", newline="\n").write("\n".join(l[:230] for l in p.stdout.splitlines() if keep.search(l)) + "\n")
    print("done", c, cfg, p.returncode, flush=True)
with ThreadPoolExecutor(jobs) as ex: list(ex.map(go, tasks))
print("ALL DONE", flush=True)
