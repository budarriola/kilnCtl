"""Full-power reach of a fitted plant: from cold, all relays on (I(T) = i0 - slope T per zone x 240 V), 60 s steps, until `hours`. Prints reading per zone every hour and the climb rate bands."""
import json, sys, numpy as np
import fit2
from model2 import simulate
I0 = (14.884, 14.634, 13.546); SL = (0.000302, 0.000494, 0.000238); V = 240.0
def full_power(names, v, pins=None, hours=30.0, dt=60.0, kw=None):
    pl = fit2.to_plant(names, v, pins)
    if kw: pl.p.update(kw)
    n = int(hours * 3600 / dt); t = (np.arange(n) + 0.5) * dt
    # power depends on face temperature: run stepwise
    from tube import Tube
    T = pl.init(); W = np.full(3, pl.p['T0']); B = W.copy(); tb = Tube(pl.p['wd'], rho=pl.p['tube_rho'])
    out = np.zeros((3, n))
    for k in range(n):
        P = np.array([max(I0[z] - SL[z] * min(T[z], 1400.0), 0.0) * V for z in range(3)])
        T = pl.step(T, P, dt)
        W, B = tb.step(T[[0, 1, 2]], W, B, dt)
        out[:, k] = B - np.array(pl.p['tc_off'])
    return t, out
def summarize(t, out):
    r = {}
    r['reach'] = out[:, -1].round(0).tolist()
    mn = out.min(axis=0)
    r['hours_to'] = {}
    for lv in (600, 800, 948, 1000, 1100, 1200, 1222, 1300):
        i = np.argmax(mn >= lv); r['hours_to'][lv] = round(float(t[i] / 3600), 2) if mn[i] >= lv else None
    cl = {}
    for lo, hi in ((600, 800), (800, 948), (948, 1000), (1000, 1100), (1100, 1200), (1200, 1300)):
        a = np.argmax(mn >= lo); b = np.argmax(mn >= hi)
        cl[(lo, hi)] = round(float((hi - lo) / ((t[b] - t[a]) / 60.0)), 2) if (mn[a] >= lo and mn[b] >= hi and b > a) else None
    r['rate_c_per_min'] = {'%d-%d' % k: v for k, v in cl.items()}
    return r
if __name__ == '__main__':
    o = json.load(open(sys.argv[1]))
    t, out = full_power(o['names'], o['values'], o.get('pins'), hours=float(sys.argv[2]) if len(sys.argv) > 2 else 30)
    print(json.dumps(summarize(t, out)))
