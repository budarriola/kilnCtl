#!/usr/bin/env python3
"""LEADBACK round 3, third review (HIGH 1): can reading noise and the steps of a reading at the zone's own heater switching keep the wait after a pause alive for ever on a kiln
that no longer climbs? A flat kiln (true level constant under its old temperature); each hour window is judged once.
  single : climb = reading at the end minus reading at the start (the review's prototype)
  mean5  : climb = mean of the last 5 minutes minus mean of the first 5 minutes (built)
The relay cycles with a given duty (cycle 20 s, a reading is taken every second); a step of STEP C is added while the relay is on; noise is uniform, NOISE C peak to peak.
usage: lb4_wait_mc.py [windows per row]"""
import random, sys
N = int(sys.argv[1]) if len(sys.argv) > 1 else 4000
def reading(t, duty, noise, step, rnd):
    on = (t % 20.0) < 20.0 * duty
    return (step if on else 0.0) + (rnd.random() - 0.5) * noise
def window(mode, duty, noise, step, rnd):
    ph = rnd.random() * 20.0
    r = [reading(ph + s, duty, noise, step, rnd) for s in range(3600)]
    if mode == 'single': return r[-1] - r[0]
    return sum(r[-300:]) / 300.0 - sum(r[:300]) / 300.0
print('noise_p2p step duty   P(window keeps the wait alive)   single      mean5')
rnd = random.Random(1)
for noise, step in ((0.3, 0.0), (3.0, 0.0), (3.0, 8.0), (6.0, 8.0)):
    for duty in (0.25, 0.5, 0.75, 1.0):
        p = {}
        for mode in ('single', 'mean5'):
            p[mode] = sum(1 for _ in range(N) if window(mode, duty, noise, step, rnd) >= 10.0) / N
        print('%5.1f %5.1f %5.2f    %27s   %.4f    %.4f' % (noise, step, duty, '', p['single'], p['mean5']))
