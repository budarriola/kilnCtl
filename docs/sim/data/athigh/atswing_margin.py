#!/usr/bin/env python
"""atswing: per row the smallest swing/bar ratio over every 15 min window (needs ATSW_TRACE raw files). usage: atswing_margin.py <raw_dir> [min_T]
Also prints the dev bar (2 x rl_h of the same row) ratio: swing / (2 h) using the h of the row's first relay edge."""
import os, re, sys, glob
d = sys.argv[1]; minT = int(sys.argv[2]) if len(sys.argv) > 2 else 0
out = []
for f in sorted(glob.glob(os.path.join(d, "raw", "*.txt"))):
    m = re.search(r"c(\d+)_top(\S+)_T(\d+)\.txt", f); T = int(m.group(3))
    if T < minT: continue
    t = open(f, errors="replace").read()
    sw = [(float(a), float(b)) for a, b in re.findall(r"ATSW swingwin sp \S+ swing (\S+) bar (\S+)", t)]
    hs = re.findall(r"ATSW (?:flip|edge) .*? h (\S+) ", t)
    if not sw or not hs: continue
    h = float(hs[0])
    out.append((os.path.basename(f), T, len(sw), min(s / b for s, b in sw), min(s / (2 * h) for s, b in sw), min(s for s, b in sw), h))
print("%-34s %5s %4s %10s %10s %7s %6s" % ("row", "T", "win", "swing/bar", "swing/2h", "minswing", "h"))
for r in out: print("%-34s %5d %4d %10.2f %10.2f %7.2f %6.2f" % r)
print("min swing/bar %.2f; min swing/2h (dev ratio) %.2f; rows %d; rows with swing/2h < 1: %d" % (min(r[3] for r in out), min(r[4] for r in out), len(out), sum(1 for r in out if r[4] < 1)))
