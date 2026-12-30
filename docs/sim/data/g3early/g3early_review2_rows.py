#!/usr/bin/env python3
"""G3EARLY review 2 healthy rows (docs/sim/G3EARLY_STUDY.md section 10). Host simulation only.
usage: g3early_review2_rows.py <sim_realexec.exe> <out.csv> <set> [--workers 8]
set h40: a 40 C/h plan (to 600 C, then 150 C/h, cone 04 tail), all five plants of the grid, every gains set, start 5 and 18 C, with and without a sensor, noise 0 and 1 C.
set n3p41: the 40 C/h plan at 3 C noise: ownerkiln3 and ownerkiln2, gains L / B / AT, starts 5 10 18 25 C, with a sensor, seeds 1..5.
set n3: ownerkiln3 and ownerkiln2, gains L / B / AT, starts 5 10 18 25 C, cones 04 and 6, with a sensor, 3 C noise, seeds 1..3.
Columns as g3early_grid.py: first TRIP of each run."""
import sys, os, csv
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import g3early_grid as G
LINE40 = "RXPROF 41 cone 19 xc 19 lpc 1.82530647 planf 0.999968349 n 3 | 40 600 0 150 956.798828 0 60 1056.79883 600 | 40 C/h to 600 C, cone 04 tail\n"
def withprof(g):
    f = os.path.join(G.WORK, "%s_p41.txt" % g); open(f, "w", newline="\n").write(open(G.gfile(g)).read() + LINE40); return f
if __name__ == "__main__":
    exe, out, which = sys.argv[1:4]
    W = int(sys.argv[sys.argv.index("--workers") + 1]) if "--workers" in sys.argv else 8
    todo = []
    for p, (env, gs) in G.PLANTS.items():
        for g in gs:
            if which == "h40":
                for st in (5, 18):
                    for ct in (1, 0):
                        for nz in (0.0, 1.0): todo.append(("%s|%s|%d|p41|ct%d|n%.0f" % (p, g, st, ct, nz), p, g, st, "022", ct, nz, {}))
            elif which == "n3p41" and p in ("ownerkiln3", "ownerkiln2"):
                for st in (5, 10, 18, 25):
                    for sd in range(1, 6): todo.append(("%s|%s|%d|p41|ct1|n3|s%d" % (p, g, st, sd), p, g, st, "022", 1, 3.0, {"RX_SEED": str(10 + sd)}))
            elif which == "n3" and p in ("ownerkiln3", "ownerkiln2"):
                for st in (5, 10, 18, 25):
                    for cone in ("04", "6"):
                        for sd in (1, 2, 3): todo.append(("%s|%s|%d|%s|ct1|n3|s%d" % (p, g, st, cone, sd), p, g, st, cone, 1, 3.0, {"RX_SEED": str(10 + sd)}))
    files = {}
    if which in ("h40", "n3p41"):
        for p, (env, gs) in G.PLANTS.items():
            for g in gs: files[g] = withprof(g)
    def run(a):
        extra = dict(a[7])
        if which in ("h40", "n3p41"): extra.update({"RX_FILE": files[a[2]], "RX_PROF": "41"})
        return G.run(exe, a[:7], extra)
    fh = open(out, "w", newline=""); w = csv.writer(fh); w.writerow("key plant gains start cone ct noise hours finished faulted refused trip_h trip_zone trip_guard trip_text".split())
    with ThreadPoolExecutor(W) as ex:
        for row in ex.map(run, todo): w.writerow(row); fh.flush()
