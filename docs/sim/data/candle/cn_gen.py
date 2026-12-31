#!/usr/bin/env python3
"""CANDLE: copy gains dir <src> to <dst>, append RXPROF 2000+k for first ramp r, hold target H, hold minutes m, then 100 C/h to 1000 C.
usage: cn_gen.py <src> <dst>"""
import sys, os, re, shutil, glob, itertools
src, dst = sys.argv[1:3]
os.makedirs(dst, exist_ok=True)
RATES = (30, 60, 100, 150); HOLDS = (82, 93, 105, 120, 600); MINS = (60, 120, 240, 480)
prof = {}; k = 2000
for r, h, m in itertools.product(RATES, HOLDS, MINS):
    prof[(r, h, m)] = k; k += 1
lines = ['RXPROF %d cone 19 xc 19 lpc 1.8 planf 1.0 n 2 | %d %d %d 100 1000 0 | candle r %d h %d m %d' % (i, r, h, m * 60, r, h, m) for (r, h, m), i in prof.items()]
for f in glob.glob(os.path.join(src, '*.txt')):
    s = ''.join(l for l in open(f) if not re.match(r'RXPROF 2[0-9][0-9][0-9] ', l))
    open(os.path.join(dst, os.path.basename(f)), 'w').write(s + '\n'.join(lines) + '\n')
import json; json.dump({'%d,%d,%d' % key: v for key, v in prof.items()}, open(os.path.join(dst, 'ids.json'), 'w'))
