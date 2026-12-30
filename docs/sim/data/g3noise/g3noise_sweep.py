#!/usr/bin/env python3
"""Task 3/4: false-fault grid. noise 0..4 C p2p step 0.5, 20 seeds, no current sensor.
usage: g3noise_sweep.py <scratch sim_realexec.exe> <out.csv> --modes 0,1,2,3 [--groups fail,onez,three,owner] [--seeds 20] [--budget 540] [--workers 12]
Resumable: rows already in <out.csv> are skipped; exit 3 when work remains (call again), 0 when the grid is complete."""
import sys, os, csv, time, itertools
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3noise_lib as L
exe, out = sys.argv[1:3]
def arg(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
modes = [int(x) for x in arg("--modes", "0").split(",")]; groups = arg("--groups", "fail,onez,three,owner").split(",")
NS = int(arg("--seeds", "20")); BUDGET = float(arg("--budget", "540")); W = int(arg("--workers", "12"))
NOISE = [0.5 * i for i in range(9)]
def jobs():
    if "fail" in groups:
        for v, c, p in ((2, 22000, 0.8), (2, 44000, 0.9)):
            for prof in (2, 16): yield dict(grp="fail", v=v, c=c, pwr=p, prof=prof)
    if "onez" in groups:
        for v, c, prof in itertools.product((0, 2), (22000, 33000, 44000), (0, 15, 16)): yield dict(grp="onez", v=v, c=c, pwr=1.0, prof=prof)
    if "three" in groups:
        for v, prof in itertools.product((0, 2), (0, 15, 16)): yield dict(grp="three", v=v, c=33000, pwr=1.0, prof=prof)
    if "owner" in groups: yield dict(grp="owner", v=3, c=0, pwr=1.0, prof=15)
COLS = ["grp", "v", "c", "pwr", "prof", "noise", "seed", "mode", "end_s", "fin", "flt", "trip_guard", "trip_s", "trip_C", "g3_false"]
done = set()
if os.path.exists(out):
    for r in csv.DictReader(open(out)): done.add((r["grp"], r["v"], r["c"], r["pwr"], r["prof"], r["noise"], r["seed"], r["mode"]))
todo = []
for m in modes:
    for j in jobs():
        for n in NOISE:
            for k in range(NS):
                key = (j["grp"], str(j["v"]), str(j["c"]), str(j["pwr"]), str(j["prof"]), str(n), str(k), str(m))
                if key not in done: todo.append((j, n, k, m, key))
print("todo", len(todo), flush=True)
t0 = time.time(); new = not os.path.exists(out)
f = open(out, "a", newline=""); w = csv.writer(f)
if new: w.writerow(COLS)
def one(a):
    j, n, k, m, key = a
    if time.time() - t0 > BUDGET: return None
    r = L.run(exe, j, n, k, m)
    return [key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7], r["end_s"], r["fin"], r["flt"], r["trip_guard"], r["trip_s"], r["trip_C"], r["g3_false"]]
n = 0
with ThreadPoolExecutor(W) as ex:
    for row in ex.map(one, todo):
        if row: w.writerow(row); n += 1
f.close()
print("wrote", n, "left", len(todo) - n, "elapsed %.0f" % (time.time() - t0), flush=True)
sys.exit(3 if len(todo) - n > 0 else 0)
