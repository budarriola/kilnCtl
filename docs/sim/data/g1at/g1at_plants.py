#!/usr/bin/env python
"""Writes the G1AT heat-up plant files A_<variant>_<ctot>.txt from docs/sim/data/g1slow_plants/R_<variant>_<ctot>.txt: bootstrap gains (kp 1 / (0.04 x 891 C span) = 0.028, Ti 3600 s, functional range 9000 C = whole span),
profile lines replaced by 0 = 300 C/h to T_test 910 C then 90 min, 1 = 300 C/h to a 600 C checkpoint (15 min) then 300 C/h to 910 C then 90 min. Run the harness with RX_NOMODEL=7 (no stored feed-forward or loss model on a first autotune).
usage: g1at_plants.py <repo root> <out dir>"""
import re, sys, os
root, out = sys.argv[1:3]
os.makedirs(out, exist_ok=True)
for v in (0, 1, 2):
    for ct in (22000, 33000):
        L = open(os.path.join(root, "docs/sim/data/g1slow_plants/R_%d_%d.txt" % (v, ct))).read().splitlines()
        o = []
        for l in L:
            if l.startswith("RXPROF"): continue
            if l.startswith("RXZ"):
                l = re.sub(r" kp [-0-9.e+]+", " kp 0.0280", l); l = re.sub(r" ki [-0-9.e+]+", " ki 0.0000078", l); l = re.sub(r" range [-0-9.e+]+", " range 9000", l)
            o.append(l)
        o.append("RXPROF 0 cone 19 xc 19 lpc 1.82530647 planf 1.0 n 1 | 300 910 5400 | autotune heat-up 300 C/h to T_test 910 then 90 min")
        o.append("RXPROF 1 cone 19 xc 19 lpc 1.82530647 planf 1.0 n 2 | 300 600 900 300 910 5400 | autotune with a 15 min checkpoint at 600")
        open(os.path.join(out, "A_%d_%d.txt" % (v, ct)), "w", newline="\n").write("\n".join(o) + "\n")
