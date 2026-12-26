#!/usr/bin/env python3
"""Writes the gains/profile files the matrices use into <G3_ROOT>/g (from docs/sim/data/logtune2/gains and a table for the e3q presets)."""
import os, re, shutil, sys
ROOT = os.environ.get('G3_ROOT', 'C:/wt/g3nomodel_scratch')
REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', '..'))
SRC = os.path.join(REPO, 'docs', 'sim', 'data', 'logtune2', 'gains')
os.makedirs(ROOT + '/g', exist_ok=True)
# ramp profiles: rate C/h to 400 C, hold 1200 s (rate 0 = jump, "unlimited")
RAMPS = {901: 60, 902: 150, 903: 300, 904: 0}
def ramp_lines():
    return ''.join('RXPROF %d cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | %d 400 1200 | ramp %s\n' % (i, r, r or 'unlimited') for i, r in RAMPS.items())
for n in ('Ln', 'B', 'Ln_oz', 'B_oz', 'L', 'L_oz'):
    t = open(os.path.join(SRC, n + '.txt')).read()
    t = re.sub(r'^RXPROF 90\d .*\n', '', t, flags=re.M)
    open(ROOT + '/g/%s.txt' % n, 'w').write(t + ramp_lines())
# e3q presets: (preset, zones, K_dc C per duty, tau s, dead s, sensor_tau or None)
K0 = (1105.0 - 20.0) / 0.55
PRESETS = {
    'small':  ('size_90min_3z', 3, K0, 5400.0, 180.0, None),
    'large':  ('size_6h_3z', 3, K0, 21600.0, 180.0, None),
    'weak':   ('size_3h_3z_pwr0p7', 3, K0 * 0.7, 10800.0, 180.0, None),
    'tube':   ('size_3h_3z', 3, K0, 10800.0, 180.0, None),
    'notube': ('size_3h_3z', 3, K0, 10800.0, 120.0, 2),
    'oneze':  ('size_20min_1z', 1, K0, 1200.0, 180.0, None),
}
for k, (pre, nz, K, tau, L, st) in PRESETS.items():
    kp = 0.4 * tau / (K * L); ki = kp / (0.3 * tau)
    lines = ['RXPLANT variant 0 ctot 0 ct 1 maxramp 300\n']
    for z in range(nz):
        lines.append('RXZ %d kp %.8g ki %.8g kd 0 dtau 30 b 1 range 25 derive 1 ffon 0 k 0 tau 0 dead 0 fzon 0 fit_t 0 fit_a 0 lsrc 0 alpha 0 beta 0 tamb 0 tlo 0 thi 0\n' % (z, kp, ki))
    open(ROOT + '/g/preset_%s.txt' % k, 'w').write(''.join(lines) + ramp_lines())
print('written', os.listdir(ROOT + '/g'))
