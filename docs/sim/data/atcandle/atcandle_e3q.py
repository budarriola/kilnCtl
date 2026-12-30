#!/usr/bin/env python
"""ATCANDLE: the 26 S4 e3q presets (1 seed, table on) per candidate env, compared with dev.
usage: atcandle_e3q.py <sim_at_e3q.exe> <out_dir> name=ENV[,ENV] ...   (dev is always run first; writes <out_dir>/e3q_<name>.txt and prints the comparison)
Scratch env knobs of the ATCANDLE patch: KILN_AC_HOLD_S, KILN_AC_RATE, KILN_AC_SETTLE=band,slope,window_min,min_min, KILN_AC_SKIP=1. Also KILN_WZ=1 for the size-entered arm."""
import os, re, subprocess, sys, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE, OUT = sys.argv[1], sys.argv[2]
cands = [("dev", "")] + [tuple(a.split("=", 1)) if "=" in a else (a, "") for a in sys.argv[3:]]
os.makedirs(OUT, exist_ok=True)
def run(c):
    name, envs = c
    env = dict(os.environ, KILN_E3Q_SEEDS="1", KILN_E3Q_TABLE="1")
    for kv in filter(None, envs.split(";")):
        k, v = kv.split("=", 1); env[k] = v
    cwd = tempfile.mkdtemp(prefix="e3q_")
    try: p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    open(os.path.join(OUT, "e3q_%s.txt" % name), "w").write(t)
    return name, t
def parse(t):
    d = {}
    for m in re.finditer(r"E3Q run (\S+) seed 1: state (\d+) flags (0x\w+) ticks (\d+) \(([\d.]+) h\) T_test (\S+)", t): d[m.group(1)] = dict(state=m.group(2), flags=m.group(3), h=float(m.group(5)), T=m.group(6), over="", ab="")
    for m in re.finditer(r"E3Q fire (?:UNACCEPTED )?(\S+) seed 1 T_test \S+: M1 over (\S+) under (\S+)", t):
        if m.group(1) in d: d[m.group(1)]["over"] = float(m.group(2)); d[m.group(1)]["under"] = float(m.group(3))
    for m in re.finditer(r"E3Q preset (\S+)\s+1 runs: .*?(\d+) aborted", t):
        if m.group(1) in d: d[m.group(1)]["ab"] = int(m.group(2))
    v = re.search(r"E3Q verdict: (.*)", t)
    return d, v.group(1) if v else "none"
with ThreadPoolExecutor(int(os.environ.get("AC_JOBS", "3"))) as ex: res = dict(ex.map(run, cands))
base, bv = parse(res["dev"])
print("dev: %d presets, verdict %s" % (len(base), bv))
for name, _ in cands[1:]:
    d, v = parse(res[name])
    print("\n## %s: verdict %s" % (name, v))
    ch = 0; sv = []
    print("| preset | dev state/flags/h/T | cand state/flags/h/T | M1 over dev->cand | M1 under dev->cand | aborted dev/cand |")
    print("|---|---|---|---|---|---|")
    for p in base:
        a, b = base[p], d.get(p)
        if not b: print("| %s | | missing | | | |" % p); continue
        same = (a["state"], a["flags"], a["T"]) == (b["state"], b["flags"], b["T"]) and abs(a["h"] - b["h"]) < 0.01
        if a["state"] == b["state"] and a["flags"] == b["flags"] and a["T"] == b["T"]: sv.append(a["h"] - b["h"])
        if not same or a["over"] != b["over"] or a["ab"] != b["ab"]:
            ch += 1
            print("| %s | %s/%s/%.1f/%s | %s/%s/%.1f/%s | %s -> %s | %s -> %s | %s/%s |" % (p, a["state"], a["flags"], a["h"], a["T"], b["state"], b["flags"], b["h"], b["T"], a["over"], b["over"], a.get("under", ""), b.get("under", ""), a["ab"], b["ab"]))
    print("rows changed %d of %d; same state/flags/T_test rows %d, mean end saved %.2f h" % (ch, len(base), len(sv), sum(sv) / max(len(sv), 1)))
