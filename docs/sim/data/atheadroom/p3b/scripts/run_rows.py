#!/usr/bin/env python3
"""Run the ownerkiln 'at' rows for a set of configurations in parallel (AT-HEADROOM P3b/P4).
  python run_rows.py EXE_DIR OUT_ROOT JOBS CONFIG[,CONFIG...] [--cts on,off] [--brackets low,nom,high,asrun] [--zones 3|1] [--rows at]
CONFIG is NAME=KEY:VAL;KEY:VAL (use NAME= for the base engine). Each (config, bracket, ct) calls docs/sim/data/ownerkiln/ownerkiln_rows.py with the env set; output in OUT_ROOT/NAME/."""
import os, subprocess, sys, argparse
from concurrent.futures import ThreadPoolExecutor
ap = argparse.ArgumentParser()
ap.add_argument("exe_dir"); ap.add_argument("out_root"); ap.add_argument("jobs", type=int); ap.add_argument("configs")
ap.add_argument("--cts", default="on"); ap.add_argument("--brackets", default="low,nom,high,asrun"); ap.add_argument("--zones", default="3"); ap.add_argument("--rows", default="at")
ap.add_argument("--repo", default=os.path.abspath(os.path.join(os.path.dirname(__file__), *[".."] * 6)))
a = ap.parse_args()
rows_py = os.path.join(a.repo, "docs", "sim", "data", "ownerkiln", "ownerkiln_rows.py")
tasks = []
for c in a.configs.split(","):
    name, _, envs = c.partition("=")
    env = dict(os.environ)
    for kv in envs.split(";"):
        if kv:
            k, _, v = kv.partition(":"); env[k] = v
    for br in a.brackets.split(","):
        for ct in a.cts.split(","):
            tasks.append((name, br, ct, env))
def go(t):
    name, br, ct, env = t
    out = os.path.join(a.out_root, name)
    os.makedirs(out, exist_ok=True)
    log = os.path.join(out, "%s_ct%s.%s.txt" % (br, ct, "z%s" % a.zones))
    cmd = [sys.executable, rows_py, a.exe_dir, "--out", os.path.join(out, "raw_%s_ct%s_z%s" % (br, ct, a.zones)), "--bracket", br, "--ct", ct, "--rows", a.rows, "--zones", a.zones]
    p = subprocess.run(cmd, capture_output=True, text=True, env=env)
    open(log, "w", newline="\n").write(p.stdout + p.stderr)
    print("done", name, br, ct, p.returncode, flush=True)
with ThreadPoolExecutor(a.jobs) as ex: list(ex.map(go, tasks))
print("ALL DONE", flush=True)
