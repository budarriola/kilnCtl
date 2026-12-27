#!/usr/bin/env python3
"""LEADBACK round 3, third review fixes: the pause, power-loss, noise and plant rows. usage: lb4_gate.py <exe> <name> <gains dir g> <out dir> [parallel runs, default 5] [set ...]
sets: pause (ok3 cone 6 90 %, ok2_wt85 cone 10: 5 min, 10 min, 2 h, 4 h pauses at three temperatures), pwr (pause, then the supply falls x0.93 .. x0.5 two hours after the resume),
      noise (a pause, then 3 C noise and 8 C heater steps on the top zone), plus=<plant:cone:pwr:atC:slipC:slipzone> (any other plant, 10 min, 2 h and 4 h pauses). Every row is one lb_run.py call (one sim_realexec firing)."""
import sys, os, subprocess
from concurrent.futures import ThreadPoolExecutor
exe, name, G, out = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
par = int(sys.argv[5]) if len(sys.argv) > 5 and sys.argv[5].isdigit() else 5
sets = [a for a in sys.argv[5:] if not a.isdigit()] or ['pause', 'pwr', 'noise']
os.makedirs(out, exist_ok=True)
here = os.path.dirname(os.path.abspath(__file__))
jobs = []
def J(tag, plant, cone, pwr, env, slip='0', zone='2'):
    jobs.append((tag, ['--set', 'width', '--plants', plant, '--cones', cone, '--pwrs', pwr, '--slips', slip, '--slipzone', zone] + sum((['--env', e] for e in env), [])))
if 'pause' in sets:
    for d in (300, 600, 7200, 14400):
        for c in (1105, 1115, 1135): J('pause_ok3_c6_%d_%d' % (c, d), 'ok3', '6', '0.9', ['RX_PAUSE_AT_C=%d' % c, 'RX_PAUSE_S=%d' % d])
        for c in (1160, 1168, 1172): J('pause_ok2wt85_c10_%d_%d' % (c, d), 'ok2_wt85', '10', '1.0', ['RX_PAUSE_AT_C=%d' % c, 'RX_PAUSE_S=%d' % d])
if 'pwr' in sets:   # the review's rows: pause at 1115 C for 2 h, then the power falls 2 h after the resume
    for x in ('0.93', '0.85', '0.70', '0.60', '0.50'): J('pwr_ok3_c6_1115_7200_x%s' % x, 'ok3', '6', '0.9', ['RX_PAUSE_AT_C=1115', 'RX_PAUSE_S=7200', 'RX_PWRDROP_AFTER_RESUME_S=7200', 'RX_PWRDROP_X=' + x])
    for x in ('0.93', '0.70', '0.50'): J('pwr_ok2wt85_c10_1168_7200_x%s' % x, 'ok2_wt85', '10', '1.0', ['RX_PAUSE_AT_C=1168', 'RX_PAUSE_S=7200', 'RX_PWRDROP_AFTER_RESUME_S=7200', 'RX_PWRDROP_X=' + x])
if 'noise' in sets:  # noise 3 C peak to peak on every zone and the heater steps (8 C on the top zone, higher while its relay is on)
    for d in (600, 7200, 14400):
        J('noise_ok3_c6_1115_%d' % d, 'ok3', '6', '0.9', ['RX_PAUSE_AT_C=1115', 'RX_PAUSE_S=%d' % d, 'RX_NOISE_C=3', 'KILN_TCNOISE_LEVEL=2,8,8,60,500'])
        J('noise_ok3_c6_1115_%d_x50' % d, 'ok3', '6', '0.9', ['RX_PAUSE_AT_C=1115', 'RX_PAUSE_S=%d' % d, 'RX_NOISE_C=3', 'KILN_TCNOISE_LEVEL=2,8,8,60,500', 'RX_PWRDROP_AFTER_RESUME_S=600', 'RX_PWRDROP_X=0.5'])
if 'noisepwr' in sets:  # noise and heater steps, a 2 h pause, then the supply falls 2 h after the resume: the wait must end by itself, noise must not keep it alive
    for x in ('0.93', '0.85', '0.70'): J('noisepwr_ok3_c6_1115_7200_x%s' % x, 'ok3', '6', '0.9', ['RX_PAUSE_AT_C=1115', 'RX_PAUSE_S=7200', 'RX_NOISE_C=3', 'KILN_TCNOISE_LEVEL=2,8,8,60,500', 'RX_PWRDROP_AFTER_RESUME_S=7200', 'RX_PWRDROP_X=' + x])
for extra in [a for a in sys.argv[5:] if a.startswith('plus=')]:   # plus=plant:cone:pwr:atC  one large-plant deferral row with pauses
    pl, cone, pwr, at, slip, zone = extra[5:].split(':')
    for d in (600, 7200, 14400): J('plus_%s_c%s_%s_%d' % (pl, cone, at, d), pl, cone, pwr, ['RX_PAUSE_AT_C=' + at, 'RX_PAUSE_S=%d' % d], slip, zone)
def run(j):
    tag, args = j
    f = os.path.join(out, '%s_%s.csv' % (tag, name))
    cmd = [sys.executable, os.path.join(here, 'lb_run.py'), exe, G, f] + args + ['--tag', tag + '_', '--workers', '1']
    env = dict(os.environ, LB_SAVE_OUT=out); env['LB_TAG'] = tag
    subprocess.run(cmd, cwd=here, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
with ThreadPoolExecutor(par) as ex: list(ex.map(run, jobs))
open(os.path.join(out, 'done_%s_%s.txt' % (name, '_'.join(x.split('=')[0] for x in sets))), 'w').write('done\n')
