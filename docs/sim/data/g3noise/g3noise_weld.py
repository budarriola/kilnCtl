#!/usr/bin/env python3
"""Task 4: detection of a REAL welded relay (contact stuck on, RX_FAULT=weld on zone 0, no current sensor) before and after each remedy.
usage: g3noise_weld.py <scratch sim_realexec.exe> <out.csv> --modes 0,1,2,3 [--budget 540] [--workers 12]
Rows: one-zone (v0, v2 x1.5 plants), three-zone (reh3 v0, v2 x1.5), ownerkiln nom (three zones, trusted to 600 C); injection when the weld zone's TRUE sensor node reaches 300 / 600 / 1000 C on the ramp or in the peak hold (h10 cone 6);
noise 0.3 C (the harness default, 3 seeds) and 2.0 C p2p (10 seeds). Resumable like g3noise_sweep.py."""
import sys, os, csv, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3noise_lib as L
exe, out = sys.argv[1:3]
def arg(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
modes = [int(x) for x in arg("--modes", "0").split(",")]; BUDGET = float(arg("--budget", "540")); W = int(arg("--workers", "12"))
PL = [dict(grp="onez", v=0, c=33000, pwr=1.0, prof=15), dict(grp="onez", v=2, c=33000, pwr=1.0, prof=15), dict(grp="three", v=0, c=33000, pwr=1.0, prof=15), dict(grp="three", v=2, c=33000, pwr=1.0, prof=15), dict(grp="owner", v=3, c=0, pwr=1.0, prof=15)]
INJ = ["300", "600", "1000", "hold"]
NS = [(0.3, 3), (2.0, 10)]
def jobs():
    for p in PL:
        for inj in INJ:
            e = {"RX_FAULT": "weld", "RX_FAULT_ZONE": "0"}
            if inj == "hold": e["RX_FAULT_HOLD"] = "1"
            else: e["RX_FAULT_AT"] = inj
            yield dict(p, env=e, inj=inj)
COLS = ["grp", "v", "inj", "noise", "seed", "mode", "inj_s", "inj_C", "end_s", "fin", "flt", "trip_guard", "trip_s", "trip_C", "delay_s", "rise_C"]
done = set()
if os.path.exists(out):
    for r in csv.DictReader(open(out)): done.add((r["grp"], r["v"], r["inj"], r["noise"], r["seed"], r["mode"]))
todo = [(j, n, k, m) for m in modes for j in jobs() for n, ns in NS for k in range(ns) if (j["grp"], str(j["v"]), j["inj"], str(n), str(k), str(m)) not in done]
print("todo", len(todo), flush=True)
t0 = time.time(); new = not os.path.exists(out); f = open(out, "a", newline=""); w = csv.writer(f)
if new: w.writerow(COLS)
def one(a):
    j, n, k, m = a
    if time.time() - t0 > BUDGET: return None
    r = L.run(exe, j, n, k, m)
    d = (int(r["trip_s"]) - int(r["inj_s"])) if r["trip_s"] and r["inj_s"] else ""
    rise = (float(r["trip_C"]) - float(r["inj_C"])) if r["trip_C"] and r["inj_C"] else ""
    return [j["grp"], j["v"], j["inj"], n, k, m, r["inj_s"], r["inj_C"], r["end_s"], r["fin"], r["flt"], r["trip_guard"], r["trip_s"], r["trip_C"], d, rise]
cnt = 0
with ThreadPoolExecutor(W) as ex:
    for row in ex.map(one, todo):
        if row: w.writerow(row); cnt += 1
f.close(); print("wrote", cnt, "left", len(todo) - cnt, flush=True)
sys.exit(3 if len(todo) - cnt > 0 else 0)
