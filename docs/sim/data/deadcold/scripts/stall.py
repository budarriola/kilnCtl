import numpy as np
# DEADCOLD prototype: STALL notice replayed on the executor's own 10 s trace (RX_TRACE columns: t sp seg dwell lock state m0..2 d0..2 rt0..2).
# Rule (advice only, never changes control): over the last WIN_S seconds EVERY second was a ramp (not dwelling) held by the ramp lock, every driving zone's duty was at the
# rail (>= DUTY_MIN in the mean of each 10 s row), the best driving zone's reading rose less than RISE_MAX_C, and the shared setpoint is more than GAP_MIN_C above the mean reading.
P = dict(WIN_S=5400, DUTY_MIN=0.95, RISE_MAX_C=2.0, GAP_MIN_C=15.0)
def replay(fn, nz=3, **kw):
    p = dict(P, **kw)
    a = np.genfromtxt(fn, delimiter=',', names=True)
    t = a['t']; w = int(p['WIN_S'] / 10)
    m = np.vstack([a['m%d' % z] for z in range(nz)]); d = np.vstack([a['d%d' % z] for z in range(nz)]); rt = np.vstack([a['rt%d' % z] for z in range(nz)])
    ok = (a['dwell'] == 0) & (a['lock'] == 1) & (a['state'] == 1)
    rail = (d >= p['DUTY_MIN']).all(0) | ((d >= p['DUTY_MIN']) | (rt > 0)).all(0)
    cond = ok & rail
    cs = np.concatenate([[0], np.cumsum(cond)])
    for i in range(w, len(t)):
        if cs[i + 1] - cs[i + 1 - w] < w: continue
        rise = (m[:, i] - m[:, i - w]).max()
        gap = a['sp'][i] - m[:, i].mean()
        if rise < p['RISE_MAX_C'] and gap > p['GAP_MIN_C']:
            return round(float(t[i] / 3600.0), 2), round(float(rise), 2), round(float(gap), 1)
    return None
if __name__ == '__main__':
    import sys
    for f in sys.argv[1:]: print(f, replay(f))
