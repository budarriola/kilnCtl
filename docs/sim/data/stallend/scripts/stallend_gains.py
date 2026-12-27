#!/usr/bin/env python3
"""Builds <scratch>/g/S.txt for the STALLEND rows: the LOGTUNE2 gains (data/logtune2/gains/L.txt: RXPLANT, RXZ 0..2, RXPROF 14, 15, 16) plus the ramp profiles
201..203 (cone 04, ramps 60 / 150 / 300 C/h), 211..213 (cone 6), 221..223 (cone 10) and 900 (full power). usage: stallend_gains.py <L.txt> <out S.txt>"""
import sys
L = open(sys.argv[1]).read().splitlines()
out = [l for l in L if not l.startswith('RXPROF')]
profs = [l for l in L if l.startswith('RXPROF')]
cones = {'04': (19, 1.82530647, 0.999968349, 956.798828, 1056.79883), '6': (29, 0.604096545, 0.997895115, 1112.79333, 1212.79333), '10': (33, 0.516750028, 0.999995235, 1176.18384, 1276.18384)}
base = {'04': 200, '6': 210, '10': 220}
for c, (ci, lpc, pf, t1, tp) in cones.items():
    for k, R in enumerate((60, 150, 300)):
        profs.append(f"RXPROF {base[c] + k + 1} cone {ci} xc {ci} lpc {lpc} planf {pf} n 2 | {R} {t1} 0 60 {tp} 600 | h10 cone {c} ramp {R}")
profs.append("RXPROF 900 cone 29 xc 29 lpc 0 planf 0 n 1 | 300 1330 0 | fullpower")
open(sys.argv[2], 'w').write('\n'.join(out + profs) + '\n')
