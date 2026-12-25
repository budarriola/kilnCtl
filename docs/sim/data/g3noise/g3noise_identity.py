#!/usr/bin/env python3
"""Task 5: do the remedies move any existing sim output? Runs each scratch sim exe with G3N_MODE=0..4 (default noise settings of each sim, no extra switches),
normalises the timing text and diffs mode k against mode 0.
usage: g3noise_identity.py <dir with the scratch exes> <out_dir> [--budget 3000] [--workers 10]   (resumable: an existing <sim>_m<k>.txt is not run again)"""
import sys, os, re, subprocess, time, difflib, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exes, out = sys.argv[1:3]
def arg(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
BUDGET = float(arg("--budget", "3000")); W = int(arg("--workers", "10"))
SIMS = ["kilnctl_host_tests_sim_realexec", "kilnctl_host_tests_sim_at_m1", "kilnctl_sim_witness", "kilnctl_host_tests_sim_firing_eval", "kilnctl_host_tests", "kilnctl_host_tests_sim_at_e3q", "kilnctl_host_tests_sim_tube_study"]
os.makedirs(out, exist_ok=True)
def norm(t): return re.sub(r"\b(wall|elapsed|took)\s*[\d.]+\s*s|\(\d+\.\d+s\)|in \d+\.\d+ ?s|\d+\.\d+ ?s\b", "<t>", t)
t0 = time.time()
def one(a):
    sim, m = a; f = os.path.join(out, "%s_m%d.txt" % (sim, m))
    if os.path.exists(f) or time.time() - t0 > BUDGET: return
    cwd = tempfile.mkdtemp(prefix="g3id_")
    try:
        p = subprocess.run([os.path.join(exes, sim + ".exe")], env=dict(os.environ, G3N_MODE=str(m)), cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3400)
        txt = "EXIT %d\n" % p.returncode + p.stdout + p.stderr
    except subprocess.TimeoutExpired: txt = "TIMEOUT\n"
    finally: shutil.rmtree(cwd, ignore_errors=True)
    if not txt.startswith("TIMEOUT"): open(f, "w", encoding="utf-8", newline="\n").write(norm(txt))
jobs = [(s, m) for s in SIMS[::-1] for m in range(5)]   # slow sims first
with ThreadPoolExecutor(W) as ex: list(ex.map(one, jobs))
print("sim | mode | lines | lines different from mode 0")
for s in SIMS:
    base = out + "/%s_m0.txt" % s
    if not os.path.exists(base): print(s, "mode 0 missing"); continue
    b = open(base, encoding="utf-8").read().splitlines()
    for m in range(5):
        f = out + "/%s_m%d.txt" % (s, m)
        if not os.path.exists(f): print(s, m, "missing"); continue
        a = open(f, encoding="utf-8").read().splitlines()
        d = [l for l in difflib.unified_diff(b, a, lineterm="", n=0) if l[:1] in "+-" and l[:3] not in ("+++", "---")]
        print(s, m, len(a), len(d))
        if m and d:
            with open(out + "/%s_m%d.diff" % (s, m), "w", encoding="utf-8", newline="\n") as g: g.write("\n".join(d) + "\n")
