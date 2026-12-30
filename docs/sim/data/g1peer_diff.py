# G1PEER: compare candidate CSVs against dev (mode 0). Usage: python g1peer_diff.py <resdir>
import csv, sys, glob
d = sys.argv[1]
def rd(n, m): return list(csv.reader(open(f"{d}/{n}_{m}.csv")))[1:]
def gt(h): return h
for name, key, cols in [("grid", 4, (3, 4, 5, 6, 7, 8, 9)), ("matrix", 1, (2, 3, 4, 5, 6, 10, 11)), ("faults", 2, (4, 5, 6, 7, 8, 9, 10)), ("faults2", 6, (6, 7, 8, 9, 10, 11, 12)), ("mid", 6, (6, 7, 8, 9, 10, 11, 12))]:
    base = rd(name, 0)
    for m in (1, 2):
        c = rd(name, m)
        diffs = [(b, r) for b, r in zip(base, c) if [b[i] for i in cols] != [r[i] for i in cols]]
        extra = ""
        if name == "grid":
            extra = f" ct-mode g1 trips dev {sum(1 for r in base if r[3]=='ct' and r[9].endswith('g1'))} cand {sum(1 for r in c if r[3]=='ct' and r[9].endswith('g1'))}; noct dev {sum(1 for r in base if r[3]=='noct' and r[9].endswith('g1'))} cand {sum(1 for r in c if r[3]=='noct' and r[9].endswith('g1'))}"
        print(f"== {name} mode {m}: rows {len(c)}, changed {len(diffs)}{extra}")
        for b, r in diffs: print("  DEV ", ",".join(b)[:200]); print("  CAND", ",".join(r)[:200])
