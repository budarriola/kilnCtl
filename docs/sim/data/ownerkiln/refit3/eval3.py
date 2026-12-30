"""Judge a fit: RMS / mean / worst error per zone for climb, hold, cooldown (fitted part, held-out part), held-out climb piece, plus a closed-loop hold at 948.5 C
(PI per zone from the logged state at the hold start) giving the duty per zone and the middle zone's creep per 2 h.
    python eval3.py <data30.npz|csv> <params json: names, values, pins | final_params3.json bracket name> [label]"""
import json, os, sys
import numpy as np
if len(sys.argv) > 1: os.environ.setdefault('KILN_FIT_DATA', sys.argv[1])
import fit3
from model3 import simulate
from tube import Tube
T, t, P, TS = fit3.T_OBS, fit3.T_BIN, fit3.P_OBS, fit3.T_STOP
I0 = np.array([14.884, 14.634, 13.546]); SL = np.array([.000302, .000494, .000238])
def plant_from(path, bracket=None):
    J = json.load(open(path))
    if bracket:
        b = J['brackets'][bracket]; names = J['names']; vals = J['values']; pins = dict(J.get('pins', {})); pins.update(b.get('pins', {}))
    else:
        names, vals, pins = J['names'], J['values'], J.get('pins', {})
    return fit3.to_plant(names, vals, pins)
def seg_stats(y, label):
    e = fit3.resid_arrays(y) if False else (y - T)
    e2 = e.copy(); art = (t > fit3.T_ART) & (t < TS); e2[2] = np.where(art, np.sign(e[2]) * np.maximum(np.abs(e[2]) - fit3.DEAD, 0.0), e[2])
    mean = np.nanmean(T, axis=0)
    cool = t > TS
    segs = [('climb to hold (fit, 0-32400 s excl. held-out piece)', (t < 32400) & fit3.FITM), ('hold (32400 s to stop)', (t >= 32400) & (t <= TS)),
            ('cooldown fitted (>=500 C)', cool & fit3.FITM), ('HELD-OUT cooldown (<500 C)', cool & ~fit3.FITM), ('HELD-OUT climb piece 22000-28000 s', (t >= 22000) & (t < 28000)), ('all bins', np.ones(len(t), bool))]
    rows = []
    for nm, m in segs:
        r = [nm]
        for z in range(3):
            ee = e2[z][m & np.isfinite(e2[z])]; r += [np.sqrt((ee ** 2).mean()), ee.mean(), np.abs(ee).max()]
        rows.append(r)
    print(label); print('%-52s %s' % ('segment', ' | '.join('%s rms/mean/max' % z for z in ('bot', 'mid', 'top'))))
    for r in rows: print('%-52s %s' % (r[0], ' | '.join('%5.1f/%+5.1f/%5.1f' % tuple(r[1 + 3 * z:4 + 3 * z]) for z in range(3))))
    return rows
def closed_hold(pl, tstart=32400.0, tend=None, sp=948.5, dt=30.0):
    """replay to tstart with the logged power, then PI-control each zone's raw reading to sp; returns t, duty (3, n), reading (3, n)"""
    tend = TS if tend is None else tend
    T_ = pl.init(); tb = Tube(pl.p['wd'], rho=pl.p['tube_rho']); W = np.full(3, pl.p['T0']); B = W.copy(); off = np.array(pl.p['tc_off'])
    I = np.full(3, 0.5); out_t = []; out_d = []; out_r = []
    for k in range(len(t)):
        if t[k] > tend: break
        if t[k] < tstart: Pz = P[:, k]; closed = False
        else:
            tc = B - off
            e = sp - tc; Kp = 0.08; Ki = Kp / 900.0
            if not out_t: I = np.array([0.8, 0.37, 0.8])
            I = np.clip(I + Ki * e * dt, 0, 1); d = np.clip(I + Kp * e, 0, 1)
            Pz = d * (I0 - SL * T_[:3]) * 240.0; closed = True
        T_ = pl.step(T_, Pz, dt); W, B = tb.step(T_[:3], W, B, dt)
        if closed: out_t.append(t[k]); out_d.append(d.copy()); out_r.append(B - off)
    return np.array(out_t), np.array(out_d).T, np.array(out_r).T
def trend(tt, d, t1, w=3600.0):
    m = (tt >= t1 - w) & (tt < t1); c = np.polyfit(tt[m], d[m], 1); return c[0] * 7200.0 / d[m].mean() * 100.0
def hold_report(pl, label):
    tt, d, r = closed_hold(pl)
    print(label, 'closed-loop hold at 948.5 C, duty per zone (bottom / mid / top) in 1 h blocks from hold start, and mid last-60-min trend %/2h')
    for a in np.arange(32400, TS, 3600.0):
        m = (tt >= a) & (tt < a + 3600); 
        if m.any(): print('  %5.0f s duty %s  trend mid %+5.1f' % (a, np.round(d[:, m].mean(1), 3), trend(tt, d[1], a + 3600.0) if a + 3600 <= TS else float('nan')))
    return tt, d, r
if __name__ == '__main__':
    pl = plant_from(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 and sys.argv[3] not in ('-',) else None)
    # plants of the older generation (final_params2.json, bracket nom) have no 'rms_all'; plant_from handles both
    y, _ = simulate(pl, t, P)
    seg_stats(y, sys.argv[4] if len(sys.argv) > 4 else 'plant')
    hold_report(pl, 'plant')
