"""Candidate C offline on the real hold: u_hold = u - (dT/dt)/k' - c (T - Tsp), fitted from the hold itself: dT/dt = a*u + b*(T - Tsp) + c0 over the first t minutes
(a = k', u_inf = -c0/a at T = Tsp ... with the (T-Tsp) term the offset is the hold duty AT the setpoint). dT/dt = LS slope of 5 min of the logged reading.
usage: energy_balance.py real_hold_10s.csv"""
import csv, sys
import numpy as np
r = list(csv.DictReader(open(sys.argv[1])))
t = np.array([float(x['t_s']) for x in r])
for z, nm in enumerate(['bottom', 'mid', 'top']):
    u = np.array([float(x['u_' + nm]) for x in r]); T = np.array([float(x['temp_' + nm]) for x in r]); sp = np.array([float(x['sp_' + nm]) for x in r])
    # 5 min centred LS slope
    h = 15
    sl = np.full(len(t), np.nan)
    for i in range(h, len(t) - h):
        sl[i] = np.polyfit(t[i - h:i + h + 1], T[i - h:i + h + 1], 1)[0]
    um = np.convolve(u, np.ones(2 * h + 1) / (2 * h + 1), 'same')
    print(nm, 'final-fit reference u at end (mean last 5 min) %.4f' % u[-30:].mean())
    for tm in (15, 20, 25, 30, 40, 50):
        n = min(int(tm * 6) - h, len(t) - 2 * h)
        idx = np.arange(h, n)
        if len(idx) < 20: continue
        A = np.c_[um[idx], T[idx] - sp[idx], np.ones(len(idx))]
        coef, *_ = np.linalg.lstsq(A, sl[idx], rcond=None)
        a, b, c0 = coef
        uinf = -c0 / a if abs(a) > 1e-9 else float('nan')
        # point estimate from the last 5 minutes only, with k' = a: u_hold = u - slope/a - (b/a)(T-Tsp)
        j = idx[-1]
        up = um[j] - sl[j] / a - (b / a) * (T[j] - sp[j]) if abs(a) > 1e-9 else float('nan')
        print('  using first %2d min (k_prime %.4f C/s per duty, loss slope %.4f): u_inf from fit %.4f, from last point %.4f' % (tm, a, b, uinf, up))
