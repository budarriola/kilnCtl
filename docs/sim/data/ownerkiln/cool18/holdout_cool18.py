"""Hold-out test of the committed ownerkiln values (final_params.json) on the extended cool-down. No refit.
    python holdout_cool18.py <work dir holding data30.npz> [--params <json>]
Reports per zone RMS / worst / mean error (model minus log) after 6 h 07 min of cool-down, and the error at 8..18 h after the heat stop, for several constant ambients."""
import argparse, json, os, sys
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); FIT = os.path.join(HERE, '..', 'fit'); sys.path.insert(0, FIT)
ap = argparse.ArgumentParser(); ap.add_argument('work'); ap.add_argument('--params', default=os.path.join(FIT, 'final_params.json')); ap.add_argument('--ta', default='6.5,8.5,10.5,12.0')
a = ap.parse_args()
os.environ['KILN_FIT_DATA'] = os.path.join(a.work, 'data30.npz')
import fit
from model import simulate
p = json.load(open(a.params)); N, V, F = p['names'], p['values'], p['fixed']
t, T, P = fit.T_BIN, fit.T_OBS, fit.P_OBS; ts = fit.T_STOP; tc = ts + 22020.0  # 6 h 07 min
for ta in [float(x) for x in a.ta.split(',')]:
    pl = fit.to_plant(N, V, F); pl.p['Ta'] = ta
    y, _ = simulate(pl, t, P)
    print('ambient %.1f C' % ta)
    for z, zn in enumerate(('bottom', 'mid', 'top')):
        e = y[z] - T[z]
        cols = []
        for m in ((t >= ts) & (t < tc), t >= tc):
            mm = m & np.isfinite(e); cols.append('rms %.2f worst %.2f mean %+.2f' % (np.sqrt(np.mean(e[mm] ** 2)), np.abs(e[mm]).max(), e[mm].mean()))
        at = ' '.join('%dh %+.1f' % (h, e[np.argmin(abs(t - (ts + h * 3600.0)))]) for h in (8, 10, 12, 14, 16, 18))
        print('  %-6s first6h07 %s | after6h07 %s | err at %s' % (zn, cols[0], cols[1], at))
