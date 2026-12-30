#!/usr/bin/env python3
"""COLDDRIVE: appends cone 6 hold 10 profiles with first ramp 40/60/150/250 C/h (ids 340 360 350 325, peak bisected to planf 1.0 as g4worn/gw_gen.py) and
a plain 'first two hours' ramp profile (id 900+rate, one segment to 1000 C) to every gains file in <gdir>. usage: cd_gen.py <exe> <gdir>"""
import sys, os, re, subprocess, tempfile, glob
exe, G = sys.argv[1:3]
RATES = {340: 40, 360: 60, 350: 150, 325: 250}
def seg(r, peak): return '2 | %d %.6f 0 60 %.6f 600' % (r, peak - 100, peak)
def planf(src, r, peak, tmp):
    f = os.path.join(tmp, 'p.txt')
    open(f, 'w').write(''.join(l for l in open(src) if not l.startswith('RXPROF')) + 'RXPROF 1 cone 29 xc 29 lpc 0.604096545 planf 1.0 n %s\n' % seg(r, peak))
    e = dict(os.environ, RX_FILE=f, RX_PROF='1', RX_PLANF_CALC='1', RX_VARIANT='5')
    t = subprocess.run([exe], env=e, cwd=tmp, capture_output=True, text=True, errors='replace').stdout
    return float(re.search(r'PLANF xc \d+ planf ([\d.eE+-]+)', t).group(1))
tmp = tempfile.mkdtemp(prefix='cdg_'); lines = []
src = os.path.join(G, 'L.txt')
for pid, r in RATES.items():
    lo, hi = 900.0, 1400.0
    for _ in range(30):
        m = 0.5 * (lo + hi)
        if planf(src, r, m, tmp) < 1.0: lo = m
        else: hi = m
    pk = 0.5 * (lo + hi)
    lines.append('RXPROF %d cone 29 xc 29 lpc 0.604096545 planf %.9f n %s | cone 6 first ramp %d peak %.1f' % (pid, planf(src, r, pk, tmp), seg(r, pk), r, pk))
for r in (40, 60, 150, 250): lines.append('RXPROF %d cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | %d 1000 0 | ramp %d' % (900 + r, r, r))
print('\n'.join(lines))
for f in glob.glob(os.path.join(G, '*.txt')):
    if os.path.basename(f) == 'profiles.txt': continue
    s = ''.join(l for l in open(f) if not re.match(r'RXPROF (3[0-9][0-9]|9[0-9][0-9]) ', l))
    open(f, 'w').write(s + '\n'.join(lines) + '\n')
