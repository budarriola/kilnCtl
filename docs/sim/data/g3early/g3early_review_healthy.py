#!/usr/bin/env python3
"""G3EARLY review healthy rows: a 300 C/h plan and a plan with a 6 h hold at 600 C (the heat is off for long in the hold), each with a current sensor, start 5 and 18 C, reading noise 0 and 1 C,
on the five plants of the grid (first gains set of each). usage: g3early_review_healthy.py <sim_realexec.exe> <out.csv> [--workers 8]"""
import sys, os, csv
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import g3early_grid as G
PROF = {"p300": (31, "RXPROF 31 cone 29 xc 29 lpc 0.604096545 planf 0.997895115 n 2 | 300 1112.79333 0 60 1212.79333 600 | 300 C/h cone 6\n"),
        "hold6": (33, "RXPROF 33 cone 29 xc 29 lpc 0.604096545 planf 0.997895115 n 3 | 150 600 21600 150 1112.79333 0 60 1212.79333 600 | 6 h hold at 600 C, cone 6\n")}
FIRST = {"ownerkiln3": "L", "ownerkiln2": "L", "size_6h_3z": "R3", "size_90min_3z": "R3", "onezone_large": "R1"}
def prep():
    out = {}
    for p, g in FIRST.items():
        base = G.gfile(g)
        for k, (idx, line) in PROF.items():
            f = os.path.join(G.WORK, "%s_%s.txt" % (g, k)); open(f, "w", newline="\n").write(open(base).read() + line); out[(p, k)] = (f, idx)
    return out
if __name__ == "__main__":
    exe, out = sys.argv[1:3]
    W = int(sys.argv[sys.argv.index("--workers") + 1]) if "--workers" in sys.argv else 8
    files = prep(); todo = []
    for p, g in FIRST.items():
        for k in PROF:
            for st in (5, 18):
                for nz in (0.0, 1.0): todo.append(("%s|%s|%d|%s|ct1|n%.0f" % (p, g, st, k, nz), p, g, st, k, 1, nz))
    def run(a):
        f, idx = files[(a[1], a[4])]
        return G.run(exe, (a[0], a[1], a[2], a[3], "022", a[5], a[6]), {"RX_FILE": f, "RX_PROF": str(idx)})
    fh = open(out, "w", newline=""); w = csv.writer(fh); w.writerow("key plant gains start cone ct noise hours finished faulted refused trip_h trip_zone trip_guard trip_text".split())
    with ThreadPoolExecutor(W) as ex:
        for row in ex.map(run, todo): w.writerow(row); fh.flush()
