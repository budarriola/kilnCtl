#!/usr/bin/env python3
"""Run the standard harnesses (sim_at_e3q, sim_at_m1, sim_tube_study) for configurations in parallel.
  python run_std.py EXE_DIR OUT_ROOT JOBS CONFIG[,CONFIG...] [--exes e3q,m1,tube]
CONFIG as in run_rows.py. Output (full stdout, ascii) in OUT_ROOT/NAME/std_<exe>.txt, last line EXITED <code> after <s> s."""
import os, subprocess, sys, argparse, time
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser()
ap.add_argument("exe_dir"); ap.add_argument("out_root"); ap.add_argument("jobs", type=int); ap.add_argument("configs"); ap.add_argument("--exes", default="e3q,m1,tube")
a = ap.parse_args()
names = {"e3q": "kilnctl_host_tests_sim_at_e3q.exe", "m1": "kilnctl_host_tests_sim_at_m1.exe", "tube": "kilnctl_host_tests_sim_tube_study.exe"}
tasks = []
for c in a.configs.split(","):
    name, _, envs = c.partition("=")
    env = dict(os.environ)
    for kv in envs.split(";"):
        if kv:
            k, _, v = kv.partition(":"); env[k] = v
    for x in a.exes.split(","):
        tasks.append((name, x, env))
def go(t):
    name, x, env = t
    out = os.path.join(a.out_root, name); os.makedirs(out, exist_ok=True)
    t0 = time.time()
    with open(os.path.join(out, "std_%s.txt" % x), "w", newline="\n") as f:
        p = subprocess.run([os.path.join(a.exe_dir, names[x])], stdout=f, stderr=subprocess.STDOUT, env=env)
        f.write("\nEXITED %d after %d s\n" % (p.returncode, time.time() - t0))
    print("done", name, x, p.returncode, flush=True)
with ThreadPoolExecutor(a.jobs) as ex: list(ex.map(go, tasks))
print("ALL DONE", flush=True)
