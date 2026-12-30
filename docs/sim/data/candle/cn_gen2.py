#!/usr/bin/env python3
"""CANDLE gate profiles: ids 2500 (100 C/h to 93 C, 2 h, then 150 C/h, 60 C/h to cone 6 peak, 10 min) and 2501 (150 C/h to 82 C, 1 h, ...). usage: cn_gen2.py <exe> <gdir>"""
import sys, os, re, subprocess, tempfile, glob
exe, G = sys.argv[1:3]
def seg(r, h, m, pk): return '3 | %d %d %d 150 %.6f 0 60 %.6f 600' % (r, h, m * 60, pk - 100, pk)
def planf(src, spec, pk, tmp):
    f = os.path.join(tmp, 'p.txt')
    open(f, 'w').write(''.join(l for l in open(src) if not l.startswith('RXPROF')) + 'RXPROF 1 cone 29 xc 29 lpc 0.604096545 planf 1.0 n %s\n' % seg(*spec, pk))
    e = dict(os.environ, RX_FILE=f, RX_PROF='1', RX_PLANF_CALC='1', RX_VARIANT='5')
    t = subprocess.run([exe], env=e, cwd=tmp, capture_output=True, text=True, errors='replace').stdout
    return float(re.search(r'PLANF xc \d+ planf ([\d.eE+-]+)', t).group(1))
tmp = tempfile.mkdtemp(prefix='cg2_'); lines = []
for pid, spec in ((2500, (100, 93, 120)), (2501, (150, 82, 60))):
    lo, hi = 900.0, 1400.0
    for _ in range(30):
        m = 0.5 * (lo + hi)
        if planf(os.path.join(G, 'L.txt'), spec, m, tmp) < 1.0: lo = m
        else: hi = m
    pk = 0.5 * (lo + hi)
    lines.append('RXPROF %d cone 29 xc 29 lpc 0.604096545 planf %.9f n %s | candle %d to %d hold %d min then cone 6 peak %.1f' % (pid, planf(os.path.join(G, 'L.txt'), spec, pk, tmp), seg(*spec, pk), spec[0], spec[1], spec[2], pk))
print('\n'.join(lines))
for f in glob.glob(os.path.join(G, '*.txt')):
    s = ''.join(l for l in open(f) if not re.match(r'RXPROF 25[0-9][0-9] ', l))
    open(f, 'w').write(s + '\n'.join(lines) + '\n')
