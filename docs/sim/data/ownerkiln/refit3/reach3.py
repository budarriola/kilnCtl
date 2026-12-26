"""Full-duty climb of the Python plant from cold (60 s steps, I(T) x 240 V): hours to 600..1200 C (hottest-zone minimum) and the rates, for final_params3.json (and refit2's final_params2.json for comparison).
    python reach3.py [final_params3.json]"""
import json, os, sys
import numpy as np
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'refit2'))
os.environ.setdefault('KILN_FIT_DATA', os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ownerkiln3_replay.csv'))
import fit3
from model3 import closed_hold
from tube import Tube
def run(pl, hours=30.0, dt=60.0):
    T = pl.init(); tb = Tube(pl.p['wd'], rho=pl.p['tube_rho']); W = np.full(3, pl.p['T0']); B = W.copy(); off = np.array(pl.p['tc_off'])
    I0 = np.array([14.884, 14.634, 13.546]); SL = np.array([.000302, .000494, .000238]); out = []
    for k in range(int(hours * 3600 / dt)):
        T = pl.step(T, (I0 - SL * np.minimum(T[:3], 1400)) * 240.0, dt); W, B = tb.step(T[:3], W, B, dt); out.append(B - off)
    return np.array(out).T
if __name__ == '__main__':
    J = json.load(open(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'final_params3.json')))
    pl = fit3.to_plant(J['names'], J['values'], dict(J.get('pins', {}), xg950=1.0)); y = run(pl)
    mn = y.min(0); t = (np.arange(y.shape[1]) + 1) * 60.0
    print('reach after 30 h bottom/mid/top %.0f %.0f %.0f' % tuple(y[:, -1]))
    for lv in (300, 600, 700, 800, 900, 948, 1000, 1100, 1150, 1200):
        i = np.argmax(mn >= lv); print('hours to %4d C (hottest-zone minimum): %s' % (lv, '%.2f' % (t[i] / 3600) if mn[i] >= lv else 'not reached'))
    for a, b in ((600, 700), (750, 850), (850, 940), (948, 1000), (1000, 1100), (1100, 1150)):
        ia, ib = np.argmax(mn >= a), np.argmax(mn >= b)
        if mn[ib] >= b: print('rate %d-%d C: %.2f C/min' % (a, b, (b - a) / ((t[ib] - t[ia]) / 60.0)))
