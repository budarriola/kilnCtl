"""Residuals of the old (round 6a) and the new plant against the log, per zone and temperature band, plus cold response, rates and hold checks. Run in refit2/ with PYTHONPATH = fit/ and refit2/ and the data30.npz of the log in the cwd."""
import json, os, sys, numpy as np
import fit2, model as oldmodel
from model2 import simulate
_kd = os.environ.pop('KILN_FIT_DATA', None)  # the first generation's fit.py wants its own data30.npz or none
from fit import to_plant as old_to_plant
if _kd: os.environ['KILN_FIT_DATA'] = _kd
import data2, os
t, P, T, ts = data2.load(os.environ.get('KILN_FIT_DATA', os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ownerkiln2_replay.csv')))
BANDS = [(0, 100), (100, 300), (300, 600), (600, 800), (800, 900), (900, 1000)]
def table(y, label):
    e = fit2.resid_arrays(y)  # top: 6 C dead band after 31500 s (artefact)
    heat = t < ts
    print('---', label)
    allr = []
    for z, nm in enumerate(('bottom', 'mid', 'top')):
        s = []
        for lo, hi in BANDS:
            m = np.isfinite(T[z]) & (T[z] >= lo) & (T[z] < hi) & heat
            s.append('%4.1f/%+5.1f' % (np.sqrt((e[z][m] ** 2).mean()), e[z][m].mean()) if m.any() else '   -   ')
        m = np.isfinite(T[z]) & heat
        r = np.sqrt((e[z][m] ** 2).mean()); allr.append(r)
        print('%-6s all %4.1f worst %5.1f | ' % (nm, r, np.abs(e[z][m]).max()) + ' | '.join(s))
    return allr
def first_resp(y):
    out = []
    for z in range(3):
        on = np.argmax(P[z] > 100); k = np.argmax(y[z] >= y[z][0] + 1.0)
        out.append(t[k] - t[on])
    return out
def checks(y, label):
    m1 = (t >= 20400) & (t < 21600); m2 = (t >= 38000) & (t < 52000); m3 = (t >= 3000) & (t < 7000)
    print(label, 'mean model-obs: checkpoint hold (20400-21600 s) %s | 118 C hold (5000-7200) %s | 948 C dwell (38000-52000) %s' % (
        np.round([np.nanmean((y - T)[z][m1]) for z in range(3)], 1), np.round([np.nanmean((y - T)[z][(t >= 5000) & (t < 7200)]) for z in range(3)], 1),
        np.round([np.nanmean((y - T)[z][m2]) for z in range(3)], 1)))
    # cold rate: time from 30 to 100 C, and 100 C to 300 C, 300 to 600, 600 to 800, 800 to 940, as C/min (min over zones' mean)
    def rate(Y, lo, hi):
        r = []
        for z in range(3):
            a = np.argmax(np.nan_to_num(Y[z], nan=-1) >= lo); b = np.argmax(np.nan_to_num(Y[z], nan=-1) >= hi)
            r.append((hi - lo) / ((t[b] - t[a]) / 60.0) if b > a else float('nan'))
        return np.round(r, 2)
    for lo, hi in ((30, 100), (200, 400), (400, 600), (600, 700), (750, 850), (850, 940)):
        print('   climb rate %d-%d C (C/min bot/mid/top): log %s model %s' % (lo, hi, rate(T, lo, hi), rate(y, lo, hi)))
    print('   first response (first heat to +1 C, s, 30 s bins) bot/mid/top: log', [round(x) for x in first_resp(T)], 'model', [round(x) for x in first_resp(y)])
if __name__ == '__main__':
    old = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'fit', 'final_params.json')))
    for lab, ta in (('old plant (round 6a), as it ships: ambient 8.5 C', 8.5), ('old plant, ambient and start 23.2 C as the log', 23.2)):
        pl = old_to_plant(old['names'], old['values'], old['fixed'])
        kw = dict(pl.p); kw.update(Ta=ta, T0=ta, xgrow=0.18)
        from model2 import Plant
        kw.pop('tc_off'); kw['tc_off'] = (0.0, 0.0, 2.45)
        pl2 = Plant(**kw); y, _ = simulate(pl2, t, P); table(y, lab); checks(y, lab)
    p = json.load(open(sys.argv[1] if len(sys.argv) > 1 else 'final_params2.json'))
    for nm in ('nom', 'low', 'high', 'asrun'):
        b = p['brackets'][nm]
        pl = fit2.to_plant(b.get('names', p['names']), b.get('values', p['values']), b.get('pins')); y, _ = simulate(pl, t, P); table(y, 'new plant, bracket ' + nm); checks(y, nm)
