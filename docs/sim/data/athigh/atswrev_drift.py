#!/usr/bin/env python
"""atswrev: the 9.5 drift fault (KILN_G1AT_RLFAULT=drift:<zone>:<rate>): the zone reading stops following the zone, is its value at the injection moved by rate C/min (negative = up) plus 0.3 C noise.
usage: atswrev_drift.py <sim_tube_study.exe> <out.csv> [noise]
Plants: nominal x1 (CTOT 22000) stock Top at stated 1200 C, Top 1.0 at 1220 C, stock Top at 1000 C; zones 0..2; injection 300 and 900 s into the relay; rates +-0.25 .. 1.0 and the no-drift case (rate 0)."""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, OUT = sys.argv[1:3]
NOISE = sys.argv[3] if len(sys.argv) > 3 else "0.3"
JOBS = int(os.environ.get("ATSWREV_JOBS", "10"))
def run(j):
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS="0", KILN_TUBE_CTOT="22000", KILN_G1AT_ATONLY="1", KILN_TUBE_CT="1", KILN_ATHIGH_RELIEF="1",
               KILN_TUBE_TTEST=str(j["T"]), KILN_G1AT_NOISE=NOISE, KILN_G1AT_RLAT=str(j["rlat"]), KILN_G1AT_RLFAULT="drift:%d:%s" % (j["zone"], j["rate"]))
    env.pop("KILN_G1AT_TOPRATIO", None)
    if j["top"] != "stock": env["KILN_G1AT_TOPRATIO"] = j["top"]
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=3000)
    return j, p.stdout + p.stderr
def parse(j, t):
    r = dict(j)
    f = re.search(r'G1AT_RLF kind (\d+) zone (\d) inject_relay_s (\d+) end_tick (\d+) relay_ticks (\d+) state (\d+) flags 0x([0-9A-F]+) peakS (\d+) (\d+) (\d+) reason "(.*?)"', t)
    m = re.search(r'autotune: state (\d+) \((\w+(?: \w+)?)\) flags 0x([0-9A-F]+), ended at (\d+) s', t)
    if m: r.update(state=m.group(2), flags="0x" + m.group(3))
    if f:
        r.update(delay_s=int(f.group(5)) - int(f.group(3)), inject=f.group(3), peak_max=max(int(f.group(8)), int(f.group(9)), int(f.group(10))), reason=f.group(11).replace(",", ";")[:100])
    return r
if __name__ == "__main__":
    rates = [0.0] + [s * x for x in (0.25, 0.3, 0.4, 0.5, 0.6, 1.0) for s in (1, -1)]
    plants = [("stock", 1200), ("1.0", 1220), ("stock", 1000)]
    jobs = [dict(top=top, T=T, zone=z, rate=r, rlat=a) for (top, T), z, r, a in itertools.product(plants, (0, 1, 2), rates, (300, 900))]
    with ThreadPoolExecutor(JOBS) as ex: rows = [parse(j, t) for j, t in ex.map(run, jobs)]
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(OUT, "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=keys, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
    print("wrote", OUT, len(rows), "DONE rows:", sum(1 for r in rows if r.get("state") == "DONE"))
