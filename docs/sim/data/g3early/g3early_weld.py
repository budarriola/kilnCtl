#!/usr/bin/env python3
"""G3EARLY weld rows: RX_FAULT=weld on zone 0 (contact stuck on) injected at true 5 (cold start) / 300 / 600 / 1000 C on the ramp, h10 cone 6.
usage: g3early_weld.py <sim_realexec.exe> <out.csv> [--workers 8] [--only substr]
Plants: onezone (reh_v0_c33000 gains, J7 shadow), three (reh3_v0_c33000), ownerkiln3 with gains L (variant 5); each with and without a current sensor; noise 0.3 C (3 seeds)."""
import sys, os, csv, re, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import g3early_grid as G
SEED0 = 0x1234567
PL = {"onez": {"RX_ONEZONE": "1", "RX_FILE": os.path.join(G.OZ, "reh_v0_c33000.txt"), "RX_PROF": "15", "RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_BIAS": "0.4", "RX_CTOT": "33000"},
      "three": {"RX_FILE": os.path.join(G.OZ, "reh3_v0_c33000.txt"), "RX_PROF": "15", "RX_CTOT": "33000"},
      "onez2": {"RX_ONEZONE": "1", "RX_FILE": os.path.join(G.OZ, "reh_v2_c33000.txt"), "RX_PROF": "15", "RX_J7SRC": "1", "RX_J7_SHADOW": "1", "RX_J7_BIAS": "0.4", "RX_CTOT": "33000"},
      "three2": {"RX_FILE": os.path.join(G.OZ, "reh3_v2_c33000.txt"), "RX_PROF": "15", "RX_CTOT": "33000"},
      "ok3nom": {"RX_VARIANT": "3", "KILN_OWNERKILN_BRACKET": "nom", "RX_MAX_H": "48", "RX_KILN_MAX": "1355", "RX_FILE": os.path.join(G.D, "ownerkiln", "rows_r6", "rxfile_fire_nom_ctoff.txt"), "RX_PROF": "15"},
      "sz6": {"RX_PRESET": "size_6h_3z", "RX_FILE": os.path.join(G.OZ, "reh3_v0_c33000.txt"), "RX_PROF": "15"},
      "sz90": {"RX_PRESET": "size_90min_3z", "RX_FILE": os.path.join(G.OZ, "reh3_v0_c33000.txt"), "RX_PROF": "15"},
      "ok3L": {"RX_VARIANT": "5", "KILN_OWNERKILN_BRACKET": "nom", "RX_KILN_MAX": "1355", "RX_FILE": os.path.join(G.G, "L.txt"), "RX_PROF": "15"}}
INJ = ["5", "300", "600", "1000", "hold"]
def one(exe, plant, inj, ct, k):
    env = dict(os.environ, RX_QUIET="1", RX_MAX_H="60", RX_NOISE_C="0.3", RX_SEED=str(SEED0 + 1000003 * k), RX_FAULT="weld", RX_FAULT_ZONE="0", RX_FAULT_AT=inj)
    if inj == "hold": env.pop("RX_FAULT_AT"); env["RX_FAULT_HOLD"] = "1"
    env.pop("RX_NOCT", None); env.update(PL[plant])
    if os.environ.get("G3E_PROF"): env["RX_PROF"] = os.environ["G3E_PROF"]  # G3EARLY review 2: 14 = 60 C/h plan, 15 = 150 C/h plan
    if plant == "onez": env["RX_FILE"] = os.path.join(G.OZ, "reh_v0_c33000.txt")
    if not ct: env["RX_NOCT"] = "1"
    cwd = tempfile.mkdtemp(prefix="g3w_")
    try: pr = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = pr.stdout + pr.stderr
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    tr = re.search(r"^TRIP .*? t=(\d+) s \([\d.]+ h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*?(?:\[true sensor node ([\d. -]+)\])?$", t, re.M)
    f = re.search(r"FAULT injected at (\d+) s \([\d.]+ h\): .*? zone (\d+) at true (-?\d+) C", t)
    trueC = ""; 
    if tr:
        nn = re.search(r"true sensor node ([-\d.]+) ([-\d.]+) ([-\d.]+)", tr.group(0))
        if nn: trueC = nn.group(1 + int(tr.group(2)))
    return [plant, inj, ct, k, f.group(1) if f else "", f.group(3) if f else "", m.group(1) if m else "", m.group(3) if m else "?", m.group(4) if m else "?",
            tr.group(3) if tr else "", tr.group(1) if tr else "", trueC, (int(tr.group(1)) - int(f.group(1))) if tr and f else ""]
if __name__ == "__main__":
    exe, out = sys.argv[1:3]
    def arg(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
    W = int(arg("--workers", "8")); only = arg("--only", "")
    todo = [(p, i, c, k) for p in PL for i in INJ for c in (1, 0) for k in range(2) if only in "%s|%s|%d|%d" % (p, i, c, k)]
    f = open(out, "w", newline=""); w = csv.writer(f); w.writerow("plant inj ct seed inj_s inj_C end_s fin flt trip_guard trip_s trip_trueC delay_s".split())
    with ThreadPoolExecutor(W) as ex:
        for row in ex.map(lambda a: one(exe, *a), todo): w.writerow(row); f.flush()
