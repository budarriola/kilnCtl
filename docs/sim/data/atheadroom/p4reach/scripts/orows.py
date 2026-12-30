#!/usr/bin/env python3
"""Wrapper of docs/sim/data/ownerkiln/ownerkiln_rows.py (same arguments) that also keeps the scratch HRCR lines and does not cap the kept lines at 400 (AT-HEADROOM P4 reach)."""
import os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, *[".."] * 6))
sys.path.insert(0, os.path.join(REPO, "docs", "sim", "data", "ownerkiln"))
import ownerkiln_rows as o
def run(exe, env, log, keep):
    e = dict(os.environ); e.update(env)
    p = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=7200)
    kept = [l for l in p.stdout.splitlines() if re.match(keep + r"|HRCR|HRCX", l)]
    open(log, "w", newline="\n").write("\n".join(kept[:20000]) + "\n")
    return p.stdout
o.run = run
o.main()
