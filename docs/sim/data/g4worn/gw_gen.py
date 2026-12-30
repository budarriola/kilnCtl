#!/usr/bin/env python3
"""G4WORN: writes gains+profile files (cone 04/6/10 x hold 0/10/60, design peak) into <outdir>. usage: gw_gen.py <exe> <outdir>
Profile id = 100 + 10*cone_i + hold_i (cone_i 0=04 1=6 2=10; hold_i 0=0 min, 1=10 min, 2=60 min). Design peak found by bisection on RX_PLANF_CALC."""
import sys, os, re, subprocess, tempfile
exe, out = sys.argv[1:3]; os.makedirs(out, exist_ok=True)
D = os.path.dirname(os.path.abspath(__file__)); DATA = os.path.join(D, '..')
SRC = {'L': 'intband/g/L.txt', 'Ln': 'intband/g/Ln.txt', 'B': 'arrgate/g/B.txt', 'L_oz': 'intband/g/L_oz.txt', 'B_oz': 'arrgate/g/B_oz.txt',
       'preset_large': 'arrgate/g/preset_large.txt'}
CONES = [('04', 19, 1.82530647), ('6', 29, 0.604096545), ('10', 33, 0.516750028)]
HOLDS = [0, 10, 60]
def lines(peak, ci, hold_s):
    if ci == 0: return '3 | 60 90 3600 150 %.6f 0 60 %.6f %d' % (peak - 100, peak, hold_s)
    if ci == 1: return '2 | 150 %.6f 0 60 %.6f %d' % (peak - 100, peak, hold_s)
    return '3 | 80 120 3600 100 %.6f 0 60 %.6f %d' % (peak - 100, peak, hold_s)
def planf(peak, ci, hold_s, tmp):
    n, rest = lines(peak, ci, hold_s).split(' ', 1)
    cname, xc, lpc = CONES[ci]
    f = os.path.join(tmp, 'p.txt')
    open(f, 'w').write(open(os.path.join(DATA, SRC['L'])).read().split('RXPROF')[0] + 'RXPROF 1 cone %d xc %d lpc %.9f planf 1.0 n %s %s\n' % (xc, xc, lpc, n, rest))
    e = dict(os.environ, RX_FILE=f, RX_PROF='1', RX_PLANF_CALC='1', RX_VARIANT='5')
    t = subprocess.run([exe], env=e, cwd=tmp, capture_output=True, text=True, errors='replace').stdout
    return float(re.search(r'PLANF xc \d+ planf ([\d.eE+-]+)', t).group(1))
tmp = tempfile.mkdtemp(prefix='gw_'); prof = []
for ci, (cn, xc, lpc) in enumerate(CONES):
    for hi, hm in enumerate(HOLDS):
        lo, hi_ = 900.0, 1400.0
        for _ in range(30):
            m = 0.5 * (lo + hi_)
            if planf(m, ci, hm * 60, tmp) < 1.0: lo = m
            else: hi_ = m
        pk = 0.5 * (lo + hi_); pf = planf(pk, ci, hm * 60, tmp)
        prof.append('RXPROF %d cone %d xc %d lpc %.9f planf %.9f n %s | h%d cone %s peak %.1f' % (100 + 10 * ci + hi, xc, xc, lpc, pf, lines(pk, ci, hm * 60), hm, cn, pk))
open(os.path.join(out, 'profiles.txt'), 'w').write('\n'.join(prof) + '\n'); print('\n'.join(prof))
for k, s in SRC.items():
    g = ''.join(l for l in open(os.path.join(DATA, s)) if not l.startswith('RXPROF'))
    open(os.path.join(out, k + '.txt'), 'w').write(g + '\n'.join(prof) + '\n')
